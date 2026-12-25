# VCU
The control logic for our electric car's vehicle control unit, the thing that commands the inverter to spin the motor

## Developing and testing without the car
Everything below runs on a laptop. None of it has run on a real Teensy yet.

```sh
nix develop                  # the toolchain; the build needs Nix (it generates the CAN codec from protocols/can)
pio test -e native           # the VCU logic against a simulated car (ASan/UBSan)
pio run -e teensy41 -t upload  # over USB, as before: now bootloader + firmware (slot A)
uv run pytest                # host tool tests (e2e ones skip without vcan)
tools/run_e2e.sh tools/sil   # VCU as a Linux program on virtual CAN, updated over CAN
tools/run_e2e.sh renode      # the real ARM firmware on an emulated Teensy, updated over CAN
```

- **Tests**: `test/` drives `VCU::tick()` through a fake car (`lib/vcu_sim`): pedals, state machine, torque/power limits, OTA. Tests named `KNOWN ISSUE` print a warning instead of failing; they mark behaviour that looks wrong but needs a decision.
- **SIL** (`sil/sil_main.cpp`, `nix build .#sil`): the VCU as a Linux program on SocketCAN, on the wall clock. With `--clock-fds IN OUT` it steps on the big sim's clock in lockstep instead, a millisecond per tick line on IN, answering on OUT: only the harness steps differently, the firmware's logic is the same (the racecar repo's `sim/AUTONOMY.md`, "The clock").
- **Requirements**: the FSAE 2027 rules the firmware must meet are in [docs/requirements.md](docs/requirements.md); tests cite them in their names (`[EV.4.7.2] ...`) and CI fails if one has no test. `uv run tools/requirements/reqtrace.py` shows which tests cover what.
- **Traction control** (launches too), kmslap's controller between the pedals and the inverter; off by default, dash button 6 or CAN turns it on: [docs/traction-control.md](docs/traction-control.md).
- **Firmware update over CAN** (UDS on the DAQ bus, only while parked): signed images, A/B slots with a bootloader that rolls back an update nobody confirmed. [docs/ota.md](docs/ota.md), [bootloader/](bootloader/README.md), [keys/](keys/README.md).
- **Renode** (emulated Teensy 4.1, flash with the W25Q64's datasheet timing): [renode/README.md](renode/README.md).
- **CI** runs on every PR: the tests, the firmware build, and both OTA end-to-end tests (SIL and Renode).
- **Schematic vs firmware** (pump pins, brake sensor input): [docs/hardware.md](docs/hardware.md).
- **Raspberry Pi as the controller, VCU as the safety authority**: the VCU side is done (the Pi's torque ceiling, checked, with fallback and handover); the Pi side is software/daq's `ksu_daq_control`, driven in the big sim (`sim/`). [docs/pi-supervisor.md](docs/pi-supervisor.md).

## States
The state machine is `VCU::tick()` in `src/vcu_tick.cpp`; the gates are `ts_safe()` and
`try_ts_enabled()` in `src/vcu.cpp`. "Safe" (`ts_safe()`) means: no fault (the ACU's
shutdown status and precharge heard within `SAFETY_DATA_TIMEOUT_MS`, 500 ms; every
inverter's DC bus voltage heard as recently; the IMD and BMS relays closed), precharge
done (`PRECHARGE_OK_STATE`), and every inverter's DC bus over
`TRACTIVE_SYSTEM_MINIMUM_VOLTAGE` (400 V).

### ``STARTUP = 0`` <- Transient
  - Powering up. `Next state -> TRACTIVE_SYSTEM_DISABLED` after `setup()`.

### ``TRACTIVE_SYSTEM_DISABLED = 1`` <- Gate
  - GLV is on, the tractive system isn't. `Next state -> TRACTIVE_SYSTEM_ENERGIZED` once
    it's safe.

### ``TRACTIVE_SYSTEM_ENERGIZED = 2`` <- Gate
  - The tractive system is live; waiting for the driver. `Next state ->
    TRACTIVE_SYSTEM_ENABLED` when the dash's RTD button (button 5) is pressed with the
    brake past `MINIMUM_BRAKE_FOR_RTD` (30% of the hydraulic travel, EV.10.6.2). Leaves
    through `drop_out()` if it stops being safe.

### ``TRACTIVE_SYSTEM_ENABLED = 3`` <- Transient
  - The inverter is enabled and the buzzer plays for `RTD_BUZZER_DURATION_MS` (2.15 s).
    `Next state -> READY_TO_DRIVE` after it, if still safe; `drop_out()` otherwise.

### ``READY_TO_DRIVE = 4`` <- Gate
  - Torque follows the pedal (through traction control and the Pi's ceiling, if on).
    Leaves through `drop_out()` when it stops being safe.

### ``TRACTIVE_SYSTEM_FAULT = 7`` <- Gate
  - Something's wrong while there may still be high voltage: the IMD or BMS tripped, or the ACU or inverter stopped talking for `SAFETY_DATA_TIMEOUT_MS`. Not TRACTIVE_SYSTEM_DISABLED, which would say the car isn't live.
  - Inverter disabled, no torque, no way to READY_TO_DRIVE. Pumps stay on. `fault_code()` says why (`FAULT_*` in vcu.hpp), and `error_code` adds why a transition was refused (`ERR_*`).
  - An ordinary shutdown (precharge undone, voltage falling, no fault) still goes straight to TRACTIVE_SYSTEM_DISABLED.

  `Next state -> TRACTIVE_SYSTEM_DISABLED` once the fault clears, or the inverter reads under 60 V (`HIGH_VOLTAGE_PRESENT`) so it's not live any more. READY_TO_DRIVE then needs the driver all over again.

## Where things are
- `src/main.cpp`: the Teensy's `setup()`/`loop()`, the objects (CAN buses, ADC, pedals,
  inverters, VCU), the ADC and BSPD readings each loop, then `vcu.tick()`.
- `src/vcu.cpp`, `src/vcu_tick.cpp`: the state machine, CAN in and out.
- `src/cascadia_pm100.cpp`, `src/dti_hv500.cpp`, `src/drivetrain.cpp`: the inverters
  behind one `Inverter` interface, and the drivetrain that splits torque between them.
- `src/pi_supervisor.cpp`: the Pi's torque ceiling, checked ([docs/pi-supervisor.md](docs/pi-supervisor.md)).
- `include/pedal_handeler.hpp`: the pedals and their FSAE plausibility rules;
  `include/parameters.hpp`: pins, calibration and limits; `include/vehicle.hpp`: which car.
- `lib/vcu_control`: the traction controller, shared with analysis/; `lib/vcu_sim`: the
  simulated car the tests and the SIL run on.

The CAN messages are `protocols/can`'s; `src/vcu.cpp`'s `update_*` and `send_*` are which
ones the VCU reads and sends.

## Things to do
- [ ] Overhall the dash->vcu message system to seperate the two more
- [ ] Get distance tracking back with EEPROM memory (maybe add to the logger implementation)
- [ ] Make the BSPD fella more real
- [ ] Finish wheel speed implementation
- [x] Drop in the launch control algo (traction control, [docs/traction-control.md](docs/traction-control.md))
- [ ] Get power effeciency math back in there
- [ ] Add support for digitalWrite to ADC.hpp or find some way to wrap it that isn't aids, same thing with the one delay
- [ ] Make pretty flow charts for everything
- [ ] Finish settings lib
