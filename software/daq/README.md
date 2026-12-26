# Watching the car
1. Install the Foxglove app (foxglove.dev/download). It has to be a current one: the
   archived Foxglove Studio can't talk to the logger.
2. Join the car's network.
3. Open connection, Foxglove WebSocket: `ws://192.168.1.8:8765`.
4. Look at the data.

# The C++ logger (`ksu_daq`)

The car's logger (the Python one it replaced is gone). One build per vehicle in
`protocols/can`'s `spec/cars.toml`, with that vehicle's DBC and schema compiled in:

    nix build .#ksu_daq-4wd_dti        # .#ksu_daq is the default vehicle
    ./result/bin/ksu_daq -c can0 -r ./recordings

- Topics, schemas and file names are the old Python logger's, so layouts and scripts carry over.
- Live view on port 8765. It speaks the Foxglove SDK's protocol (`foxglove.sdk.v1`): use a
  current Foxglove app. The archived Foxglove Studio can't connect.
- Recording is on from start. Foxglove's Service Call panel can call
  `/ksu_daq/stop_recording`, `/ksu_daq/start_recording` and `/ksu_daq/rotate`; the
  `/ksu_daq/status` topic shows the state and counters. A new file starts past 1 GiB
  (`--rotate-mib`) and when the clock is set.
- `--chrony-sock` passes the VectorNav's time to chrony; `services.ksu_daq` (cpp-module.nix)
  sets that up with `clockFromVectornav.enable`.

# The controller (`ksu_daq_control`)

The Pi's side of the VCU's supervisor (`firmware/vcu/docs/pi-supervisor.md`): sends the VCU a
torque ceiling, `pi_torque_command`, on the DAQ bus at 100 Hz with the rolling counter and
CRC it checks, and logs what the VCU makes of it (`vcu_pi_status`). The VCU commands the
lesser of the driver's request and the ceiling, and takes control back within 30 ms if the
frames stop or go wrong, so the Pi can only ever take torque away.

    ./result/bin/ksu_daq_control -c vcan_daq --ceiling 100     # beside the SIL VCU (firmware/vcu)

- A process of its own, so a stuck logger can't starve it; `--rt-priority` makes its control
  loop (only) SCHED_FIFO. `services.ksu_daq_control` in cpp-module.nix runs it, off by default.
- `--controller` picks the ceiling. `fixed` (the default) sends `--ceiling` throughout; the default,
  240 Nm, is the VCU's own maximum, so it takes nothing away. `slip` is traction control: kmslap's
  controller, `firmware/vcu/lib/vcu_control` (the VCU's source, built here from a flake input,
  `-DKSU_VCU_CONTROL_DIR`), holding the rear slip at 10% by scaling the driver's torque
  (`ksu_daq_control/slip_controller.hpp`). It works from what the DAQ bus carries: the VectorNav
  velocity and acceleration, the AN1 wheel speeds, the motor's speed and torque (M165, M172: the
  inverter's frames, which the VCU forwards to the DAQ bus; a car without them never controls)
  and the driver's request (`vcu_pi_status`). The ceiling is its torque while it takes some away, and
  240 Nm otherwise, also while an input is older than 200 ms (100 ms for the status). The car's
  model is `--params` (default the build's `vehicle_params/<vehicle>.toml`); the tuning is the
  VCU's (`firmware/vcu/src/traction_control.cpp`), kept in step by hand. Its CAN thread and the
  control loop share it under a lock held for microseconds. `services.ksu_daq_control.controller`
  chooses it on the car; `fixed` until it has run there.
- `qp` and `yaw` are torque vectoring for the hub motor cars (4wd_*): instead of a ceiling,
  each hub motor's torque on `pi_motor_torque_command` (0x011), which the VCU holds to each
  motor's limits and their sum to the driver's request. A port of kmslap's `TorqueController`
  (`analysis/kmslap/vcu/torque_control.py`): `qp` its allocation (driver torque, the yaw rate
  PI's moment, each wheel's slip off its peak, smooth changes, the split by grip; within each
  wheel's grip, the motors' limits and 80 kW, a 4-variable QP solved by
  `ksu_daq/control/small_qp.hpp`, a bounded active-set method), `yaw` its load split plus a
  yaw moment and per-wheel slip limiting (`torque_vectoring.hpp`). The bus side
  (`hub_torque_controller.hpp`) works from the AN1 wheel speeds, the VectorNav (velocity onto
  its heading, yaw rate, accelerations), the driver's request (`vcu_pi_status`) and a steer:
  the stack's (`dv_drive_command`) in driverless, else the steering pot if calibrated
  (`--steer-center`, `--steer-rad-per-count`); with none there's no yaw rate target, only the
  split and the slip. `HubTorqueController::set_yaw_request` takes a planned (steer, yaw rate)
  for the stack's request (#445, not wired yet). Drive only: a negative torque goes out as 0
  (the VCU's regen brakes), and what it sends is already within the VCU's limits. The hub motor
  and tyre come from `vehicle_params/torque_control/<vehicle>.toml`; it and the parity vectors
  (`tests/vectors/torque_control_{yaw,qp}_<vehicle>.csv`, matched to 1e-14 / 3e-7 N m) are
  made by `codegen/gen_torque_control.py` from kmslap. Without fresh inputs it doesn't ask for
  control: the VCU's own split.
- Stopping it says so for 100 ms before going quiet, so the VCU's status shows why it took
  over.

# The virtual car

Everything but the hardware, on virtual CAN, driven with a gamepad and watched in Foxglove.
With the VCU's firmware driving it, and the logger and controller, it's the big sim:
`nix run .#big-sim` from the repo root (`sim/README.md`). Without a VCU:

    sudo firmware/vcu/tools/sil/setup_vcan.sh   # from the repo root: vcan_acc, _inv, _daq, _sim
    nix run .#virtual-car             # -- --gamepad /dev/input/js1, --vcu, or --autodrive

- `ksu_daq_plant`: the physics, kmslap's double-track model as it exports it (CasADi C in
  `plant/`, checked against kmslap's own runs). It takes the VCU's torque command to the
  inverter and sends what the inverter, wheel-speed sensors and VectorNav would. Its
  Foxglove server (port 8770) shows the car on the track's cones in 3D (`/plant/car`,
  `/plant/track`, `/tf`) and its state (`/plant/state`). With `--to-vcu vcan_sim` it
  drives the SIL VCU (the big sim); without a VCU, the gamepad's throttle goes through the
  VCU's pedal map.
- `ksu_daq_bms_sim`: the accumulator and its BMS, every cell from kmslap's pack model with
  some spread, following the plant's DC current; the Orion's frames and every cell voltage
  and temperature, on the accumulator and DAQ buses. With `--acu` it also plays the ACU
  (relays closed, precharge done).
- `--autodrive`: kmslap's driver (its PathFollower with the LQR, ported) laps a lap plan
  kmslap exports (`plans/`, from `kmslap export-plan`): ac18 in 59.6 s without a cone, as
  kmslap's own run (the plan is 57.6 s). The racing line shows in the 3D view; lap times and
  cones go to the log and `/plant/state`. Measured as kmslap does (standing start, the flying
  second lap), it matches kmslap exactly: ac18 59.10 s (59.11), Michigan 2026 59.85 s with
  `--track .../michigan2026.json --lateral pid` (kmslap's LQR slides there).
- The logger records the DAQ bus as on the car (Foxglove on 8765).
- `--clock`: the big sim's `--fast` runs the plant, the BMS sim, the controller and the logger on
  the sim's clock in lockstep (`sim/AUTONOMY.md`, "The clock"): the plant `--clock MEMBERS` owns
  it, the others step as `--clock NAME`, each with the stack's transport flags (`--run`,
  `--connect`, `--listen`, `--no-scout`). `SocketCanReader::open()` and `drain(n)` are the
  readers' lockstep mode: no thread, exactly the frames sent before the step, sorted by ID. On the
  car (no `--clock`) nothing changes.

The models and their data come from kmslap (`analysis/`): `kmslap export-params`
and `kmslap export-plant --out .` write `vehicle_params/`, `plant/`, `tracks/` and
`tests/vectors/`, and the tests check this code against them.

The device models (the Cascadia inverter, the ACU, the pack; vehicle parameters and wheel loads)
are not here any more: they are `sim/devices`, one library for every simulation, with its own
CMake project, Nix flake, tests and Python module (`nix build ./sim/devices#python`). This build
takes them as the flake input `devices_src` (`-DKSU_DEVICES_DIR`) and runs their kmslap parity
tests against `vehicle_params/` and `tests/vectors/` here. The plant steps the inverter model
with the VCU's M192 and says M170/M171 with it; the BMS sim's `--acu` is the ACU model.
Things to know when running them apart:
- The BMS sim's `--acu` precharges at start: `precharge_state` is 1 for about 1.3 s, then 2
  (it was online at once). Start the VCU after it, or give it the time.
- The inverter model is true to the CM: its enable lockout needs a disable (enable=0) before an
  enable is taken. Restarting the plant while the VCU sits in Ready to Drive leaves the torque at
  0 until the VCU sends a disabled command once (leaving Ready to Drive does).
- A VCU silent for over 999 ms makes the model fault (Command Lost, 0x800, no torque); the
  VCU's Clear Faults (M193, parameter 0x14 written 0, sent on entering TS enabled) clears it.

Layout: `ksu_daq_core` (arguments, signals), `ksu_daq_comms` (SocketCAN, chrony),
`ksu_daq_logging` (queue, MCAP recorder, Foxglove server), `ksu_daq_control` (the
supervisor's frames), `ksu_daq_sim` (the plant,
tracks, gamepad), the `*_app` programs, and `codegen`, which
generates each vehicle's decoders from its DBC (`nix/vehicle-can.nix`).

Tests: `nix flake check` builds every vehicle with its unit tests, among them every frame
of the generated test vectors against the decode vectors, and runs
`checks.x86_64-linux.vm-test`: the SocketCAN reader, `tests/e2e_cpp.py`, the VectorNav
clock and the controller against the SIL VCU (`tests/control_sil.py`, and as a service), in a VM with vcan interfaces.

# Developing

    nix develop                          # the toolchain (needs Nix with flakes)
    nix flake check                      # every vehicle's build and tests, and the VM test
    sudo ../../firmware/vcu/tools/sil/setup_vcan.sh   # virtual CAN for the sims
    sudo tools/up.sh                     # a real CAN adapter as can0 (tools/: other bitrates, vcan)

The DBC comes from `protocols/can` in this repo: change it there and the next build here
uses it. There's nothing to update or pin.
