# Kennesaw Motorsports DBC generator repo

this repository contains all of the the files which define the CAN bus traffic on both the IC and EV platform.

contact @mathbrook with any issues

```dbc-files``` contains the vendors' DBC files (the Cascadia inverter, the Orion BMS, DTI's HV500). A car takes the ones `gen_tool/vehicles.json` names (`common_dbcs`, and its inverters'), so a new one goes in there too.

```can_descriptor.json``` currently defines all of the custom messages on the EV platform. "custom" messages are any that we own the definition of.

### Adding messages

If you want to add a CAN message, open ```can_descriptor.json``` with your text editor of choice. VSCode has nice support for .json files with highlighting and error catching.

```can_descriptor.json``` consists of two sections, the "messages" section and the "signals" section.

![Alt text](.readmepics/json_example.png)

to add your message, you can start by adding its defintion to "messages".

your message should be formmated like so:

![Alt text](.readmepics/message_example.png)

then add each signal defintion following the others as an example

![Alt text](.readmepics/image.png)

once you've made your changes, it's time to run the dbc generator

*I would not recommend trying to add messages if you do not have a good understand of CAN messages and their structure. If you do want to try adding messages, make sure you are making changes on a branch and make a pull request before merging your changes into main*

## Running the DBC generator

```sh
nix build ./protocols/can                # from the repo root: every car's DBC in ./result
nix develop ./protocols/can              # or a shell with Python and cantools, then:
python3 gen_tool/vehicles.py --out dbc-output
```

Nothing else in the repo needs you to run it: everything that uses the DBC builds it from
here. The VCU's PlatformIO build generates its C library (`nix build .#can_lib`, through
`firmware/vcu/scripts/can_lib.py`), and software/daq builds its logger's schema
(`ksu-can-<vehicle>`) and analysis its simulated logs the same way. Change
`can_descriptor.json` and the next build of each picks it up; no DBC is committed anywhere.

## Vehicles: one DBC per car configuration

`gen_tool/vehicles.json` describes the cars the DBCs are built for:

- `buses`: the physical CAN buses (name, bitrate);
- `networks`: which bus each logical network a message names (`bus_name`: `daq`,
  `inverter`, `accumulator`) is on. `daq` is on `DAQ`, the VCU's CAN3 at 1 Mbps
  (`DAQ_CAN_BAUD_RATE`): the car computer (software/os sets its CAN bitrate from this), OTA
  updates and the Pi's commands; the VCU mirrors the inverter and accumulator traffic it
  uses onto it. `inverter` and `accumulator` are on `KSX` at 500 kbps (the VCU's CAN2 and
  CAN1). A DBC doesn't record which bus a message is on, so this changes no DBC;
- `inverter_kinds`: how a kind's messages come in: a vendor DBC as is (Cascadia
  PM100DX with the EMRAX), DTI's HV500 DBC instantiated per node (extended IDs,
  `packet << 8 | node`), or the AMK KW26 racing kit's telegrams
  (`gen_tool/inverters/amk_kw26.json`, from AMK's manual PDK_205481, base address +
  node);
- `vehicles`: each car's inverters by position (`rear`, `fl`, `fr`, `rl`, `rr`), kind and
  node. Names match the drivetrain variants simulated in analysis
  (`kmslap/car/drivetrain.py`): `rwd_emrax` (the car as it is, the default),
  `awd_emrax_dti`, `awd_emrax_amk`, `4wd_dti`, `4wd_amk`.

`python3 gen_tool/vehicles.py --out dbc-output` (or `nix build`) writes `car.dbc`, the
default vehicle's (what the firmware pins), and `vehicles/car_<name>.dbc` for each.
Inverter messages are named after their position, `inv_<position>_<message>`
(`inv_fl_setpoints_1`, `inv_rr_erpm_duty_voltage`), sent by `inv_<position>`.

`nix build .#can_lib` generates the C library (dbcc) for every vehicle, in
`<vehicle>/`: the same `car.h` API whichever car, so firmware chooses one by directory
(the VCU's `custom_vehicle` in `platformio.ini`). There are no releases any more.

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
