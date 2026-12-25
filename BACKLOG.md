# Backlog

What's still open across the repo, gathered on 2026-11-29 from the import's handoffs (in git
history: `HANDOFF.md`, `PLAN.md`, `handoffs/`) and a review of the code. The big sim's own
plan and progress are in [sim/README.md](sim/README.md).

## Needs the car or the bench

Nothing has run on a real Teensy or the car since the rewrite. Check, in this order:

- **Pump outputs:** `LOWSIDE1`/`LOWSIDE2` are Teensy pins 5 and 6 in `parameters.hpp`; the
  rev5 schematic says 6 and 7 (`firmware/vcu/docs/hardware.md`).
- **APPS:** the names APPS1 and APPS2 look swapped against the schematic.
- **Brake sensor (BSE):** its wiring to J1.21 and its calibration. `parameters.hpp` still
  has APPS1's voltages. The pedal box's free travel too.
- **Gear ratio:** `GEAR_RATIO` 4.18, which kmslap's `final_drive` also takes, has never been
  measured. Traction control's slip and its gear ratio check depend on it.
- **DTI:** the regen sign and the unit of packet 0x0B.
- **The car's parameters:** almost every value in `analysis/kmslap/car/params.py` is an
  estimate (mass, CG, inertias, brakes, tire scale, the pack's OCV). Corner scales and a
  tape measure before trusting lap time differences under a few tenths.

## Firmware (firmware/vcu)

- Regen from the Pi's per-motor torques (`pi_motor_torque_command`, 0x011).
- Regen on rwd_emrax; per-wheel traction control on the hub cars; keeping TC's learned
  values across power cycles.
- The AMK KW26 inverter, then the `4wd_amk` and `awd_*` cars.
- OTA: an anti-rollback counter, and a real signing key (`keys/ota-dev.key` is the dev one,
  committed on purpose).
- `Periodic` drifts: it reschedules from when it fired, not when it was due.
- `update_acc_can()`/`update_inv_can()` forward every frame onto the DAQ bus without
  checking whether its transmit queue has room.
- PlatformIO pulls FlexCAN_T4 and pio-git-hash-gen from branches, not pinned commits
  (`platformio.ini`).
- The dev container is out of date (`.devcontainer/README.md`).
- The old "Things to do" list in `firmware/vcu/README.md`.

## Car computer (software/daq, software/os)

- **Hub cars in the plant:** per DTI node, read the VCU's 0x01 (set AC current) and its
  limits (0x08/0x09, 0x0A/0x0B), turn current into torque (kmslap's `HubMotor`,
  `datasheets/dti_fmot.toml`), and send 0x20 (ERPM, input voltage) and 0x21 (AC/DC current).
  AMK isn't written on the VCU side yet. Also for autodrive: a torque allocator (kmslap's
  `TorqueController`, "load" mode first, then its QP) and the hub-car pedal and regen law.
- `ksu_daq_control`: the per-motor frame (0x011). Slip control (sim step 4, done) is for the central-drive
  car (M165/M172, one rear axle): the 4wd cars need per-wheel slip and their own motor frames. Not yet
  run on the car (`controller` is `fixed` in the module).
- `ksu_daq_plant --track <name>` as well as a path.
- The plant's data (`plant/`, `vehicle_params/`, `plans/`, `tests/vectors/`, ~17 MB) is
  kmslap output committed by hand, at `e2296c2` (plans `-dirty`). Generate it from
  `analysis/` instead (sim step 5). kmslap `d73a73f` had newer plans (`export-plan`, the
  per-track `--lateral` default), never exported; until then the plant needs
  `--lateral pid` on Michigan.
- `software/os/deploy.sh` maps `pi5` to one laptop's hostname for the board.
- The plant's DTIs (`ksu_daq_plant`, the hub cars) hold the VCU's last AC current command
  forever: the HV500's own command timeout isn't modelled, so a VCU that stops sending isn't
  caught by the plant (#444).

## Analysis (analysis/)

- **4wd plans with regen don't converge at grip >= 0.9** (4wd_dti at 0.90 and 0.95, 80/90
  kW stall at the iteration cap). Regen off converges. The formulation looks ill-conditioned
  near the optimum; next suspects in `mintime_dt._model`: `sqrt(t^2 + 1e-4)` in the hub
  efficiency lookup, the pack charge-power limit, the generating-torque bounds. A practical
  fix: if a regen plan fails, `laptime.plan()` solves without regen and marks it. The
  diagnostics, and what's been ruled out, are in `analysis/diag/regen-convergence/`.
- `kmslap power-sweep`: run each (drivetrain, grip) base as its own task, silence the
  envelope builder's CasADi "Inf detected" warnings (a 1 GB log), add the regen fallback.
- Michigan rwd at 100 kW, grip 0.80: Ipopt calls it infeasible after 937 iterations.
- The LQR driver slides at Michigan.
- The ac18 4wd_dti plan doesn't solve; michigan2026_4wd_dti does (54.81 s) but isn't driven
  cleanly.
- `kmslap mcap --torque-mode load`: a replay log in the VCU's own torque split.
- CI deselects the CasADi plant parity test in the uv job (PyPI's CasADi doesn't match Nix's
  bit for bit).
- The plan cache (`build/mintime/`) isn't in git: copy it along to avoid re-solving (5-15 min
  a plan).

## The repo

- Five or more nixpkgs pins across the projects' flakes: one root flake and one nixpkgs.
- Python spread across `analysis/` and `firmware/vcu` (`pyproject.toml`, `uv.lock` each) and
  `protocols/can/requirements.txt`.
- The car is described in several places (`protocols/can/spec/cars.toml`, kmslap's variants, the VCU's
  `vehicle.hpp`/`motors.hpp`, daq's `vehicle_params/`); the CRC-8 and the Cascadia and Orion
  emulations are each written more than once. Sim step 3 starts on the emulations.
- CI only evaluates the aarch64 boards (they build on the laptop's remote builder).
