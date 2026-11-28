# ksu_daq handoff (frozen 2026-11-28)

The repo is KSU-MS/ksu_daq, branch `cpp-logger`, at **db20c29**. Everything is committed
and pushed, and the working tree is clean. `master` is the old Python logger; all of this
work is on `cpp-logger`, which has never been merged.

## What's on `cpp-logger`

- **C++ logger** (`ksu_daq`, `ksu_daq_app/`, `ksu_daq_logging/`, `ksu_daq_comms/`):
  - SocketCAN to MCAP and a Foxglove live view (SDK v0.31, the `foxglove.sdk.v1`
    protocol);
  - one build per vehicle from ksu-ms-dbc;
  - recording start/stop/rotate services, plus setting the clock from the VectorNav
    through chrony.

  It matches the Python logger's output byte for byte (`tests/parity.py`).
- **The controller** (`ksu_daq_control`): the Pi's torque *ceiling* for the VCU's
  supervisor (`pi_torque_command` 0x010, with counter and CRC; kms-vcu
  `docs/pi-supervisor.md`). It runs as `services.ksu_daq_control`, off by default, with
  its loop on SCHED_FIFO. It's checked against kms-vcu's SIL VCU in the VM test.
- **`ksu_daq_models`:** vehicle parameters from kmslap (`vehicle_params/*.toml`, every
  value with its source), the wheel-load estimator and the pack model. All of it matches
  kmslap's exported vectors bit for bit, and there's a Python module (`.#ksu_daq_models_py`).
- **The virtual car:**
  - **BMS** (`ksu_daq_bms_sim`): 144 cells from kmslap's pack model; Orion frames plus the
    per-cell frames 0x6B5/0x6B6.
  - **Plant** (`ksu_daq_plant`): kmslap's double-track model as CasADi C in `plant/`. It
    matches kmslap to 3e-13 relative; the remaining difference is libm. It talks CAN like
    the car's boards and has a Foxglove 3D view.
  - **Autodrive:** kmslap's `PathFollower` on its lap plans (`plans/`). It matches
    kmslap's lap times exactly: ac18 59.10 s (kmslap 59.11), Michigan 2026 59.85 s.
  - **Launcher:** `nix run .#virtual-car [-- --autodrive | --gamepad DEV | --vcu]`.
- **Checks:** `nix flake check`. Every vehicle's build runs the unit tests (decode
  vectors, the models, plant parity, two autodrive laps). The x86 VM test covers the
  logger, parity, chrony, the controller vs the SIL, the BMS sim and the plant loop.
- **Data from kmslap** (python-data-analysis), committed here by hand from `kmslap
  export-params`, `export-plant` and `export-plan`:
  - `vehicle_params/`, `plant/`, `tracks/`, `plans/`, `tests/vectors/`;
  - `generated_by` is `e2296c2` for params and plant, and **`e2296c2-dirty` for
    `plans/`**, because kmslap's export-plan wasn't committed yet.

## Known broken

- **`checks.x86_64-linux.ksu_daq-4wd_amk` and `ksu_daq-4wd_dti` don't build** (found by
  the monorepo baseline; I confirmed the 4wd_dti DBC lacks the frames). `ksu_daq_bms_sim_app/main.cpp`
  (~line 437, `--current-from`) and `ksu_daq_plant_app/main.cpp` (~line 249 and the M192
  reader) use Cascadia frames (`M166_Current_Info`, `M165`, `M167`, `M172`, `M192`), which
  only cars with the EMRAX/Cascadia have. rwd_emrax and both awd_emrax builds, and
  `vm-test`, pass.
  - **Cause:** after adding these apps I built only the default vehicle and the VM test,
    not all five.
  - **Fix:** compile the Cascadia paths only where the DBC has them (`#ifdef
    CAN_FRAMES_M166_CURRENT_INFO_FRAME_ID`), and give the hub cars their own inverter
    feedback (see the hub cars below). Then run every `checks.*` again.
- The plant sends only Cascadia inverter feedback, so it only drives with a VCU or
  autodrive on rwd_emrax and the awd_emrax cars. The hubs on the awd cars get no commands
  yet (the inputs `hub_cmd_*` stay 0).

## What I was about to do (not started)

1. **`--track <name>` in `ksu_daq_plant`:** take `michigan2026` as well as a path,
   resolving to `<package>/share/tracks/<name>.json`. Today you need the full path:
   `$(nix build --print-out-paths .#ksu_daq)/share/tracks/michigan2026.json`. Not started.
2. **Hub cars** (the user said go, then froze it):
   - **Plant CAN for DTI and AMK per motor:** per sim_car's `hub_feedback`, DTI node n is
     `0x200n` Actual_ERPM and Actual_InputVoltage, and `0x210n` Actual_DCCurrent. Plus
     reading the VCU's per-hub commands. I asked kms-vcu which frames, and its answer
     hadn't arrived when the freeze came.
   - **A torque allocator for autodrive** (the driver's pedal is a fraction of all motors'
     torque): kmslap `vcu/torque_control.TorqueController`, "load" mode first (the split
     by axle load from the ported wheel-load estimator), then its QP (qpOASES, 5 torques,
     7 rows).
   - **kmslap's hub-car pedal and regen law:** `regen_travel`, `regen_wheel_torque` and
     `regen_power` in the plan JSON's gains; `follower.law` describes it.
   - **Plans:** michigan2026_4wd_dti exists in kmslap (plan 54.81 s, PID, not driven
     cleanly by kmslap either). ac18_4wd_dti was still not solving.
   - **`ksu_daq_control`:** should learn kms-vcu's per-motor frame
     `pi_motor_torque_command` (0x011, 12-bit signed at 0.02 N·m, its own counter and CRC;
     the reference is `pi_frame::encode_motors` in kms-vcu `src/pi_supervisor.cpp`).
3. **Re-export from kmslap at python-data-analysis `d73a73f`.** That commit (pushed)
   includes `export-plan` and the per-track `--lateral` default, `BEST_LATERAL`. Not done:
   the freeze came first. Its open issues (the ac18 4wd_dti plan, regen not converging) are
   in `handoffs/python-data-analysis.md`. That makes `generated_by` clean, and
   `plans/michigan2026_rwd_emrax.json` says `"pid"`. Until then the plant needs
   `--lateral pid` on Michigan.

## Promises and open threads with other sessions

- **kms-vcu ("VCU OTA upgrades over CAN" session):** it's building an external-car SIL
  mode, `vcu-sil --driver vcan_sim` with sim_inputs.hpp frames for pedals, steering and
  BSPD. It was uncommitted in kms-vcu when this froze. I told it exactly what the plant
  sends, so the SIL must not fake those frames:
  - **vcan_inv:** M165, M166, M167, M172;
  - **vcan_daq:** wheel speeds 0x38E-0x391 and VectorNav velocity, acceleration, gyro,
    attitude and position;
  - **vcan_acc:** the BMS sim's Orion frames.

  I promised to send the gamepad's pedals to its frame once it exists, and to have the
  plant take steering and brake from the same frame. In the launcher, `--vcu` is ready
  for that.

  **Its answer, at the freeze** (its handoff is `handoffs/vcu-ota.md`). Unfinished and
  uncommitted in kms-vcu: `vcu-sil --driver vcan_sim` reads `lib/vcu_sim/sim_inputs.hpp`'s
  frames:
  - **0x700 SIM_DRIVER_INPUTS:**
    - bytes 0-1 throttle and 2-3 brake, each 0-10000 of their travel;
    - bytes 4-5 raw steering counts;
    - byte 6 bit 0: BSPD tripped.
  - **0x701 SIM_RAW_INPUTS:** raw APPS1, APPS2, brake and steering counts, u16 LE.
  - **Timeout:** 500 ms of silence releases the pedals.

  Without `--healthy-ts` the SIL sends nothing of its own on CAN, so nothing gets
  doubled. Still to do on its side:
  - the `--external` alias;
  - the dash buttons in the frame;
  - an ACU/precharge-only fake;
  - one hanging test.

  So the gamepad and autodrive should send 0x700 on vcan_sim (pedals to the VCU) and
  keep steering and brake in the plant.
- **Hub cars, from kms-vcu (`src/dti_hv500.cpp`):** per DTI node, the VCU **reads** 0x20
  (ERPM, input voltage) and 0x21 (AC/DC current). It **sends** 0x01 Set AC current (A
  peak) plus the limits in 0x08/0x09 and 0x0A/0x0B; these are DTI packet IDs, with the
  node in the CAN ID per vehicles.json's `dti_extended`. The plant has to turn the AC
  current command into motor torque (the motor's torque constant: see kmslap's
  `HubMotor` and `datasheets/dti_fmot.toml`) and send 0x20/0x21 per node. AMK isn't
  written on the VCU side.
- **kmslap (python-data-analysis session):** I'll re-export when the user commits its
  exports. I'll come back for the 4wd plans when the hub cars start.
- **kms-vcu `137fcdf`:** its counter-after-silence fix is locked in `flake.lock`, and
  `tests/control_sil.py` checks it.

## Cross-repo locks (`flake.lock`)

- `can_pkg_flake`: ksu-ms-dbc `277d164` (vcu-traction-pi: the 1 Mbps DAQ bus, the
  supervisor messages, the per-cell BMS frames).
- `kms-vcu`: VCU `137fcdf` (ota-sil), for `packages.x86_64-linux.sil` in the VM test.
- ksu_nixos `926cddc` (multi-board) locks this repo at **0e66b9d**, so the boards don't
  have the BMS sim, the plant or the models yet. That's harmless, since the car computer
  only needs the logger and the controller.

## Gotchas

- Generated code: the plant C must be compiled `-O2 -ffp-contract=off` (no FMA) to match
  kmslap; see `CMakeLists.txt`. cantools' `*_encode` doesn't clamp, so everything clamps
  to the signal's range before encoding.
- CasADi's generated step needs `n_arg`/`n_res` pointer slots (4 and 3), more than its
  argument count. The wrapper sizes them from `*_work()`.
- When reading high-rate CAN in Python tests, drain the socket right before reading:
  its queue fills with the first frames (`tests/plant_check.py`).
- The Foxglove server only accepts `foxglove.sdk.v1`, not the legacy subprotocol.
