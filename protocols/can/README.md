# The car's CAN protocol

Every CAN message on the car, ours and the vendors', and the DBCs and code generated from
them. The plan for where this is going is [../DESIGN.md](../DESIGN.md).

```
spec/
  messages.yaml        our messages: what we define the bits of
  cars.toml            the buses, the networks on them, and each car's devices
  devices/<name>/      a vendor's device: device.yaml, and its DBC as the vendor gives it
    cascadia_pm100/  orion_bms/  elcon_charger/  dti_hv500/  amk_kw26/
  schema/              JSON Schema for messages.yaml (editors pick it up)
gen_tool/              the generator (spec.py, vehicles.py) and its tests
```

### Adding a message

Add it to the end of `spec/messages.yaml`, next to ones like it:

```yaml
  vcu_status:
    id: 0xC3
    length: 7
    bus: inverter            # the logical network: cars.toml says which bus it's on
    senders: [vcu]
    doc: Vehicle Control Unit Status message
    signals:
      vcu_statemachine_state: {bits: 0+3, range: [0, 7]}
      vcu_power_limit_kw: {bits: 32+8, range: [0, 255], unit: kW}
```

Today every message says its own ID and bits (`bits: start+length`, little-endian unless
`byte_order: big`); deriving them from the message's meaning is the design's next steps.
Then `nix develop -c pytest -q gen_tool`: the tests catch overlapping signals, signals
past the frame, ID collisions on a bus and anything the schema doesn't know. A change
that alters a car's DBC also fails `test_dbcs_are_byte_for_byte_as_recorded` until its
hash in `gen_tool/tests/dbc.sha256` is updated in the same commit, so a DBC never changes
by accident.

A vendor's device goes in `spec/devices/<name>/` with its DBC untouched, and in the cars
in `cars.toml` that have it.

## Running the DBC generator

```sh
nix build ./protocols/can                # from the repo root: every car's DBC in ./result
nix develop ./protocols/can              # or a shell with Python and cantools, then:
python3 gen_tool/vehicles.py --out dbc-output
```

Nothing else in the repo needs you to run it: everything that uses the DBC builds it from
here. The VCU's PlatformIO build takes its C++ codec (`nix build .#codec`, through
`firmware/vcu/scripts/can_lib.py`), and software/daq builds its logger's schema
(`ksu-can-<vehicle>`) and analysis its simulated logs the same way. Change
the spec and the next build of each picks it up; no DBC is committed anywhere.

## Cars: one DBC per car configuration

`spec/cars.toml` describes the cars the DBCs are built for. It's TOML so Nix can read it:
software/daq and software/os take the cars, the default car and the bitrates from it.

- `buses`: the physical CAN buses, the VCU's three controllers: `ACC` (CAN1, 500 kbps:
  ACU, precharge, BMS, charger), `INV` (CAN2, 500 kbps: the inverters, the dash) and
  `DAQ` (CAN3, 1 Mbps: the car computer, which software/os sets its bitrate from, the
  sensors, OTA and the Pi);
- `networks`: which bus each logical network a message names is on (`bus`: `daq`,
  `inverter`, `accumulator`, or a list of them for a message sent on several, like
  `vcu_status`). A DBC doesn't record which bus a message is on;
- `[[forward]]`: what the VCU forwards between them: everything from the accumulator and
  the inverters onto DAQ, the BMS's pack data to the dash, the Cascadia's DC bus voltage to
  the ACU. The tests check each bus's traffic, sent and forwarded, for IDs that collide, so
  DAQ, which carries everything, makes every ID one message's across the car;
- `cars`: each car's devices, in the DBC's order, each on its `network`. A device is a vendor DBC as it is
  (Cascadia PM100DX with the EMRAX, Orion, Elcon), or instanced per node: DTI's HV500 DBC
  (extended IDs, `packet << 8 | node`) or the AMK KW26 racing kit's telegrams (from AMK's
  manual PDK_205481, base address + node). Names match the drivetrain variants simulated
  in analysis (`kmslap/car/drivetrain.py`): `rwd_emrax` (the car as it is, the default),
  `awd_emrax_dti`, `awd_emrax_amk`, `4wd_dti`, `4wd_amk`, and the next-gen car's `ng_4wd_dti`,
  `ng_4wd_amk` (the same CAN as the 4wd ones: their DBCs are byte for byte the same).

`python3 gen_tool/vehicles.py --out dbc-output` (or `nix build`) writes `car.dbc`, the
default car's (what the firmware takes), and `vehicles/car_<name>.dbc` for each.
Inverter messages are named after their position, `inv_<position>_<message>`
(`inv_fl_setpoints_1`, `inv_rr_erpm_duty_voltage`), sent by `inv_<position>`.

## The codec

`nix build .#codec` generates the C++ codec for every car, in `<car>/ksu_can.hpp`, with
the hand-written core `include/ksu_can_core.hpp` (`codec/`): a struct per message with a
typed field per signal, `encode()` and `decode()`. It's the same API whichever car, so
code chooses one by directory (the VCU's `custom_vehicle` in `platformio.ini`), and
`#ifdef KSU_CAN_HAS_<message>` for what only some cars have.

```cpp
ksu::can::vcu_status m;
m.vcu_power_limit_kw = 80;
uint8_t data[8];
send(ksu::can::vcu_status::kId, data, m.encode(data));
```

Each car's `vectors.txt` (`gen_tool/vectors.py`) is values and the bytes cantools makes
of them. The codec replays them here (`nix build .#codec-test`), and so do the VCU's and
software/daq's builds of it, so every implementation is checked against the same thing.
There are no releases any more.

The spec's runtime (a message's `every`, `stale_after` and `protect`) is on each struct
too, for the core's `Tx` (send schedule, counter and CRC) and `Rx` (CRC, counter, settling,
latched faults: `valid()` apart from `fresh()`).

## From Python

`python/ksu_can` is the same codec and runtime for the tools, tests and fakes. A car is
a codec output's folder, which has `car.dbc` and `runtime.json`:

```python
import ksu_can
car = ksu_can.load(codec / "rwd_emrax")
tx = ksu_can.Tx(car["pi_torque_command"], {"pi_torque_ceiling": 120, "pi_engage": 1})
bus.send(tx.frame())                  # sealed: counter and CRC
car["vcu_pi_status"].decode(data, choices=True)
```

`nix build .#python` builds it and replays every car's vectors against it. The VCU's
uv project depends on it by path.

## Tests

```sh
nix develop -c pytest -q gen_tool
```

`gen_tool/tests/` builds every vehicle and checks:
- that the default vehicle is the single-DBC build;
- that no two messages share an ID on a bus;
- that every DBC reloads with cantools' strict checks (overlapping signals, signals past the frame);
- that each signal's declared range fits its field;
- that every message round-trips;
- the AMK messages against the manual's tables;
- the DTI instances against DTI's DBC.

CI runs them before building.
