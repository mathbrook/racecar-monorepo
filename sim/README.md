# The big sim

The whole car on a laptop: the VCU's real firmware driving the virtual car, with the car
computer's logger and controller on the DAQ bus, as on the car. No Teensy or car needed.

    sudo firmware/vcu/tools/sil/setup_vcan.sh     # once per boot: vcan_acc, _inv, _daq, _sim
    nix run .#big-sim                             # autodrive laps ac18
    nix run .#big-sim -- --gamepad                # the first gamepad plugged in, or --gamepad DEV

    nix run .#big-sim -- --laps 1 --lap-window 56:59   # one lap, then PASS or FAIL
    nix run .#big-sim -- --private --for 70       # no sudo, no Foxglove: a headless run
    nix run .#big-sim -- --private --fast --laps 1     # the same lap on the sim's clock: 8 s, not 70

The car is the next-gen 4WD, `ng_4wd_dti` (four DTI F-MOT hubs; kmslap's
`car/nextgen.py`), `spec/cars.toml`'s `sim_default`. `nix run .#big-sim-rwd_emrax` is today's
car (EMRAX, chain and LSD), with every flag the same. On the hub car the VCU splits the
stack's or the pedal's torque by axle load (its `LOAD` mode, no yaw control), and the car
computer's controller doesn't ask for control (its slip controller is the EMRAX's).

`--fast` runs on the sim's clock instead of the wall clock: the plant owns it and the VCU's SIL,
the BMS sim, the controller, the logger and the stack each step only when it ticks, so a run
goes as fast as they can step (5-7 times real time on a laptop) and the same run gives the same
result every time. It takes every other flag but `--gamepad`. `sim/determinism.sh ARGS` runs a
`--fast` run twice and checks the two agree. How it works: [AUTONOMY.md](AUTONOMY.md), "The clock".

`--laps N` is the lap check: N autodrive laps, then the exit status says whether they were
clean (the VCU ready to drive within 15 s and never dropping out, no cones, every lap inside
`--lap-window`). Foxglove works during it as during any run, so you can watch the laps. CI
runs one lap on every change to the firmware, daq, the DBC or `sim/`.

With a gamepad: left stick steers, R2 throttle, L2 brake, button 1 (circle on a
PlayStation pad) back to the start. A DualSense (PS5) works as it is: its axes are the
plant's defaults. The VCU's rules apply, so throttle over 25% with the brake on cuts the
torque until the throttle is back under 5% (EV.4.7).

### Driverless

    nix run .#big-sim -- --mission acceleration               # nobody driving: Go, 75 m, stop
    nix run .#big-sim -- --mission skidpad                    # two laps right, two left
    nix run .#big-sim -- --mission autocross                  # a generated course
    nix run .#big-sim -- --mission autocross --track dv_autocross_2   # another, or ac18
    nix run .#big-sim -- --mission ebs-test                   # 40 km/h, then the remote stop
    nix run .#big-sim -- --mission inspection                 # steering swept, drivetrain slow, about 26 s
    nix run .#big-sim -- --mission autocross --gamepad        # Go and Stop from the pad
    nix run .#big-sim -- --private --mission skidpad --check  # scored: pass or fail
    nix run .#big-sim -- --private --mission acceleration --smoke  # Ready, then Driving (CI)
    nix run .#big-sim -- --private --mission acceleration --fault dsb-fault  # Emergency, with its reason

`--mission NAME` is a driverless run with nobody in the car. The plant plays the
Driverless System's hardware as stubs (`software/daq` `ksu_daq/sim/dv_hardware.hpp`):
- **The DSO:** switches the DSMS on and selects NAME.
- **The hardware:** the DSB holds pressure and the EBS arms, then the VCU closes the DV
  relay.
- **The remote stop:** Go is pressed once the light's been steady yellow (Ready) for
  `--go-after` seconds (default 6). Stop is pressed at `--stop-at`. On a gamepad, button 0
  is Go and button 2 is Stop.
- **The car:** the steering is the actuator's, the brakes the DSB's or the EBS's.

With `--check` (every mission, on its DV track; trackdrive on ac18), the plant scores the run as the
officials would (`ksu_daq/sim/dv_score.hpp`): Ready within a minute of staging, the time
between the lines (skidpad's laps 2 and 4), cones down or out, off course, the stop inside
the zone and Finished within 30 s of it. A car standing in Driving short of the finish (stopped
by the stack's supervisor, below) ends the run once Finished would have been due, and fails. It
stops when the run's over and exits 0 if it passed, the way `--laps` does. Three missions are
scored on their own terms:
- **trackdrive (#537):** ten laps (`--laps N` for fewer: CI runs two) of ac18 from where the car
  is staged on the line, timed from moving off; each lap, cones, off course, and the stop within
  30 m past the line after the last lap (DD.4.5's, as ac18 has no zone), then Finished. The stack
  drives `plans/ac18_trackdrive_VEHICLE` (`kmslap export-trackdrive`: ac18's centreline, smoothed, as a loop
  at the conservative DV plans' limits), not autodrive's minimum-time racing line, and stops
  itself 15 m past the line after its laps. DD.4.6: no trackdrive event in 2027.
- **endurance (#538):** trackdrive on the mission switch for about 22 km (D.12.2.1: 19 laps of ac18,
  22.4 km; `--laps N` for fewer, CI runs two), the pack starting full (D.13.2.2), scored as trackdrive
  and with the energy and the pack too (`ksu_daq/sim/endurance_score.hpp`): the pack's V x I as the
  Energy Meter integrates it and each lap's share, its 80 kW (EV.3.3.1, EV.3.4.1's violations, 60 s
  each), and the BMS sim's SOC, every cell's temperature and the lowest cell voltage from its CAN
  frames. It fails if a cell reaches the lower of the datasheet's continuous discharge maximum and
  60 C (EV.8.5.2: 45 C on the COSMX cells) or falls under its minimum voltage (EV.8.4.2), or the pack
  runs flat, as well as for what fails trackdrive (a car stopped short of its laps). No driver change:
  there is no driver (sim/AUTONOMY.md, "Endurance"). `kmslap endurance-trackdrive -d VEHICLE` predicts it.
- **ebs-test (DI.2.2):** the plant presses Stop once the car is past 20 m at 40 km/h. It
  passes if the car reached 40 km/h within 20 m of where it was staged, stopped within 8.5 m
  of where Stop was pressed, and the VCU ended in Emergency: the remote stop opening the
  shutdown circuit is Emergency by DO.1.1, never Finished. `--stop-at` presses Stop at a set
  time instead.
- **inspection (DO.1.3):** the car is on stands: the plant holds the body where it was staged
  and lets the wheels spin free of the ground. The stack sweeps the steering and holds the
  rear wheels at about 30 rpm. It passes if the VCU is Finished 25-30 s after Go, the
  steering swept at least 15 deg either way in at least 4 crossings, the wheels turned
  between 0.1 and 2 m/s (the rules say "slowly" with no figure), and the car stayed put.

With `--fault NAME[@SEC]` the plant injects one fault SEC into Driving (`brake-released`: into
Ready) and checks the VCU ends in Emergency with that fault's `vcu_dv_reason`, quickly, and
the EBS brakes within 200 ms of the shutdown circuit opening (DT.3.2): exit 0 if so
(`ksu_daq/sim/dv_fault.hpp`). NAME is `remote-stop`, `stack-silent` (the stack is killed),
`dsb-fault`, `steering-fault`, `dsms-off`, `mission-changed`, `brake-released`,
`ebs-triggered` or `off-course` (#539: the stub steering runs to full lock and says nothing, the
stack's supervisor sees the car leave its line and ends the run with `dv_abort`, and the VCU must be
in Emergency within 6 s (3 s, after up to the 3 s hold) with `vcu_dv_reason` stack abort and `vcu_dv_abort_reason` off course; on a
mission with a line, e.g. `--mission autocross`, default 5 s in). Each run takes about 10 s of sim
time; CI runs `remote-stop`, `stack-silent` and `off-course` with `--fast`, and every mission with `--fast --check` (`.github/workflows/_sim.yml`).

Two more faults are not Emergencies, for the stack that maps (`--mission autocross --map`): the
perception goes away and the driver's supervisor (sim/AUTONOMY.md "Supervision") must slow the car,
not trip it. `perception-lost[@SEC]` silences the cone sensors for 2.5 s (their liveliness tokens
stay, as a node that hangs): the car must slow to a creep, report it on `supervisor/status`, and
resume when the cones are back. `perception-lost-long[@SEC]` kills the sensor nodes for 10 s
(their tokens go too): the car must slow, then stop, with a reason, and resume. Neither may end in
Emergency (the stack is alive on CAN); exit 0 if the car did as described
(`PerceptionLossCheck` in `ksu_daq/sim/dv_fault.hpp`). SEC is into Driving, default 8.

    nix run .#big-sim -- --private --fast --mission autocross --map --fault perception-lost
    nix run .#big-sim -- --private --fast --mission autocross --map --fault perception-lost-long

How they talk to the VCU: `firmware/vcu/docs/driverless.md`.

## The course sweep

`nix run .#sweep -- --count 50 --seed-from 100 [--sensor-noise] [--jobs N]` generates a course
per seed (kmslap's `export-dv --seed`, a loop within DD.4.4.1: 200-500 m, no turn under a 9 m
diameter), drives each with `big-sim --fast --private --mission autocross --map --check`, and
prints a table (seed, length, time, cones, stop past the finish, pass or fail, why) and a
summary (pass rate, time spread, each failure with its seeds). The same seeds give the same
table (`determinism.sh`'s guarantee, run by run). `sim/sweep.py` does it; it calls kmslap
through `nix develop ./analysis`.

- Everything it makes goes in `--out` (default a new `/tmp/ksu-sweep-*`): `courses/` (the tracks
  and plans, which big-sim reads with `--courses DIR`, never the repo's `tracks/` and `plans/`),
  `logs/dv_autocross_SEED.log` (the whole run), `sweep.csv` and `sweep.json`. The runs' recordings
  are deleted after each run. A failing seed is reproduced with
  `big-sim --fast --private --mission autocross --map --check --track dv_autocross_SEED --courses OUT/courses`.
- `--jobs N` runs N at once: each `--private` run has its own namespace and run name, so they
  don't meet, but a run slows with the others and the build must be done first (default 1).
- `--seed S` (repeatable) takes seeds by hand; a seed with no course within the rules is listed,
  not run. The exit status is 0 if every course passed.

Each mission runs on its event's track, built to the rules by kmslap (`kmslap export-dv`,
`analysis/kmslap/events/dv_tracks.py`):

| Mission | Track | What happens (run by hand) |
|---|---|---|
| acceleration | `dv_acceleration`: 75 m, 4.9 m wide, a 75 m exit lane | 22 m/s through the finish, stopped 37 m past it |
| ebs-test | `dv_ebs_test`: a straight laid as acceleration, 50 m, cones to 8.5 m past | 40 km/h at 17 m, Stop at 20 m, stopped 4.5 m after it, Emergency |
| inspection | `dv_inspection`: a place to stand, no cones | the stack's sweep for 26 s of Driving, then its Finished, 26.0 s after Go (DO.1.3.2: 25-30 s), steering swept 25 deg either way, wheels at 0.7 m/s, the car where it was |
| skidpad | `dv_skidpad`: the figure of eight, 17 cones inside each inner circle | two laps right and two left at about 10 m/s, out the way it came in, stopped 12 m past the line |
| autocross | `dv_autocross_1` (and `_2`, `_3`): generated, 200-500 m, no turn under a 9 m diameter | a lap in about 35 s within 0.35 m of the line, stopped on the track |
| trackdrive | `ac18`: the Assetto Corsa Michigan coned course, 1177 m a lap on the smoothed line | 10 laps of 80-86 s, 0 cones, stopped 14.5 m past the line |
| endurance | `ac18`, 19 laps (22.4 km) | the pack flat at 5 % SOC after 15 laps (ng_4wd_dti) or 16 (rwd_emrax), about 0.4 kWh a lap, the hottest cell 39 C: a DNF (sim/AUTONOMY.md) |

```mermaid
flowchart LR
    rules["the rules:<br/>D.9, D.10, DD.4"] --> kmslap["kmslap export-dv<br/>(dv_tracks.py)"]
    kmslap -- "tracks/dv_*.json<br/>cones by colour, timing lines, stop" --> plant["ksu_daq_plant<br/>(starts the car where<br/>it's staged)"]
    kmslap -- "plans/dv_*_VEHICLE.*<br/>the line, speeds to a stop" --> stack["ksu_autonomy_driver<br/>(its supervisor: the line<br/>lost stops the car)"]
    td["kmslap export-trackdrive"] -- "plans/ac18_trackdrive_VEHICLE.*<br/>ac18's centreline as a loop" --> stack
    params["vehicle_params/VEHICLE.toml<br/>(ng_4wd_dti, or rwd_emrax)"] --> stack
    plant -- "VectorNav, wheel speeds<br/>(CAN, exact or with noise)" --> stack
    stack -- "state/estimate<br/>(its own pose and speed)" --> rec["stack_TIME.mcap"]
    plant -- "cones in view, as a sensor<br/>would report them (Zenoh,<br/>perception/NAME/cones)" --> stack
    plant -- "--sensors rendered-lidar:<br/>sim/truth/pose" --> gz["Gazebo's OS1<br/>(ksu_autonomy_gz_lidar)"]
    gz -- "perception/os1/points" --> lidar["ksu_autonomy_lidar_cones"]
    lidar -- "perception/os1/cones" --> stack
    stack -- "--map: map/cones, planner/path<br/>(the line it laid itself)" --> rec
    stack -- dv_drive_command --> vcu[VCU]
    vcu -- vcu_dv_status --> stack
    vcu -- vcu_dv_status --> plant
    vcu -- "LOAD split: DTI SetAcCurrent x4<br/>(rwd: Cascadia M192)" --> plant
    plant -- "--check: scored<br/>(dv_score.hpp)" --> verdict["pass or fail"]
    bms["ksu_daq_bms_sim<br/>(every cell: SOC, heat, spread)"] -- "Orion 0x6B1-0x6B3,<br/>bms_cell_temps (CAN)" --> plant
    plant -- "endurance: V x I, laps,<br/>cells (endurance_score.hpp)" --> verdict
```

With `--mission` the plant also runs two cone sensors (the ZED 2i and the OS1), a filter
over the track's cones, not a renderer: the cones in each one's field of view and range, in
the car's frame, with position noise growing with range, missed cones, colour mistakes and
strays. Their numbers are all in `software/daq/sensors/cone_sensors.toml`. They publish
`ksu.autonomy.v1.ConeArray` on `perception/NAME/cones` (Zenoh, key `ksu/<run>/...`) at each
sensor's rate. With `--map` (autocross only) the stack reads them and is not given the track
(below); otherwise it still knows the track. With `--map --fast --sensors rendered-lidar` (a laptop,
never CI) the cones come from the OS1 rendered instead: the plant runs no cone sensor and sends its
true pose (`sim/truth/pose`) to Gazebo, which renders each scan on the track's world from there
(sim/gazebo, "The OS1 in the loop"), and the stack's LiDAR detector finds the cones in it
(`ksu_autonomy_lidar_cones`), all on the sim's clock (sim/AUTONOMY.md "Rendered sensors on the
clock"). It needs Gazebo built: `KSU_GZ_OS1=$(nix build ./sim/gazebo#os1 --print-out-paths)`.
`software/autonomy/tools/cone_recall.py stack_<time>.mcap TRACK.json` then scores the detections
against the track's cones by range. Each big-sim run has its own run name and loopback port (`--run`, `--listen`/`--connect`) for these and for the
state estimate, so two runs at once never meet.

The autonomy stack's driver (`software/autonomy`'s `ksu_autonomy_driver`) runs on the DAQ
bus. It knows the track and its plan, but not where the car is: it estimates that itself
(an extended Kalman filter) from the VectorNav and the wheel speeds on the bus, and drives on
the estimate. The estimate goes out as `ksu.autonomy.v1.StateEstimate` on `state/estimate`
(key `ksu/big-sim-.../state/estimate`, this run's name printed at the start) and into `stack_<time>.mcap` in the recordings.
`--raw-pose` drives on the VectorNav's pose as it is instead. The plant sends the VectorNav
and the wheel speeds exact; `--sensor-noise` adds the noise and bias of
`software/daq/sensors/state_sensors.toml` to them, so the estimator has something to do.
With `big-sim --mission autocross --map` the stack drives a track it has not been given: it
maps the cones the sensors report (`ConeMapper`), plans the line down the middle of them as it
goes (`Planner`) and follows it, stopping past the start line it mapped; `map/cones` and
`planner/path` go into `stack_<time>.mcap` beside the estimate. See `software/autonomy/README.md`.
`software/autonomy/tools/estimate_error.py plant_<time>.mcap stack_<time>.mcap` scores the
estimate against the plant's truth. At Go it drives the line.
The plan brakes it to a stop in the event's stop zone, then it says the mission's done and
the VCU goes to Finished (blue). With `--stop-at`, the remote stop ends it in Emergency
instead (flashing blue). The plant's `/plant/state` has the hardware's state under `dv`.

To watch it, open Foxglove and connect to `ws://localhost:8770` (Open connection, Foxglove
WebSocket), then Layout, Import from file: `sim/big-sim.layout.json`. You get a chase camera
on the car, the whole track from above, the car on a satellite map (the track sits at its
real place on the earth), speed, the pedals, the VCU's torque command against the motor's,
the DC bus, and the VCU's state. `ws://localhost:8765` is the logger instead: everything on
the DAQ bus, as on the car.

Every run records to `~/.local/state/ksu-big-sim/recordings`: the logger's MCAP (the DAQ
bus) and the plant's (`plant_<time>.mcap`: the 3D scene, the map, its state). Open the
plant's in Foxglove with the same layout to watch a run again. CI uploads both from its
lap as an artifact (`big-sim-lap-<commit>`, on the run's Summary page), so a CI lap can
be watched the same way.

## What runs

| Process | From | Plays |
|---|---|---|
| `vcu-sil --driver vcan_sim` | `firmware/vcu` (`.#sil`) | the VCU: its firmware as a Linux program |
| `ksu_daq_plant --to-vcu vcan_sim` | `software/daq` | the car's physics (kmslap's double-track model), the inverter's feedback, the driver (autodrive or a gamepad), and the dash's RTD button; with `--mission`, the Driverless System's stub hardware instead of a driver |
| `ksu_daq_bms_sim --acu` | `software/daq` | the pack and its Orion BMS, and the ACU (always healthy) |
| `ksu_daq_control --controller slip` | `software/daq` | the Pi's controller: a torque ceiling for the VCU's supervisor, from the wheels' slip; on the hub motor cars `--controller qp` or `yaw`, each motor's torque (torque vectoring) |
| `ksu_daq` | `software/daq` | the logger |

With `--fast` each takes `--clock NAME` (the VCU's SIL `--clock-fds 3 4`, under
`ksu_autonomy_clock_pipe --clock vcu`, which is its side of the clock on Zenoh), and the plant
`--clock vcu,bms,control,logger[,stack]`.

The pedals go plant -> VCU on `vcan_sim` (`firmware/vcu/lib/vcu_sim/sim_inputs.hpp`'s
0x700). The VCU's torque command (M192) comes back to the plant on `vcan_inv`. Until the VCU
is ready to drive, the driver holds the brake and presses RTD, and the car waits where it
starts.

`nix run ./software/daq#virtual-car` is still the car without a VCU (the gamepad's throttle
through a pedal map, or autodrive's pedal straight to the motor).

## The plan

**Autodrive is the driver.** The gamepad works but the car is undriveable by hand with
one (tried 2026-11-29), so it stays a novelty. Everything below is judged by autodrive laps.

1. **Close the loop with the driver.** Done.
2. **A check that laps the car**, in CI: a headless autodrive lap through the whole loop,
   failing on a VCU fault, a dropout, cones, or a lap time too far from kmslap's. Done.
3. **Real device emulation instead of "always healthy"**: a Cascadia CM model (state machine,
   enable lockout, command timeout, rolling counter, faults: M170/M171) and an ACU model
   (precharge, the shutdown circuit), written once in `sim/devices` (`protocols/DESIGN.md`'s
   "one emulation per device"). The plant and the BMS sim use them, and so does the VCU's
   `sim_car.cpp` (opt in per test); `firmware/vcu/renode/fakecar.py` is still its own copy.
   Done except that, and the Orion's frames and the DTI's drive enable, which have no model yet.

   ```mermaid
   flowchart LR
       dev["sim/devices<br/>CascadiaCm, Acu, pack<br/>(C++ and Python)"]
       dev -- "add_subdirectory<br/>(flake input devices_src)" --> plant["ksu_daq_plant<br/>M192 in, M170/M171 out"]
       dev -- "same" --> bms["ksu_daq_bms_sim --acu<br/>0x69, 0x6A"]
       dev -- "lib/ksu_devices symlink,<br/>library.json: PlatformIO native,<br/>the SIL's gcc" --> sim_car["vcu_sim sim_car.cpp<br/>(pio test, vcu-sil)"]
       dev -- "driver: vehicle parameters" --> drv["ksu_autonomy_driver"]
       dev -. "not yet" .-> fake["renode/fakecar.py"]
   ```
4. **A real controller**: slip-based traction control on the ceiling instead of a fixed
   240 N m, and the VCU's supervisor enforcing it. Done: `ksu_daq_control --controller slip`,
   the big sim's default (`--controller fixed` is the old behaviour).

   ```mermaid
   flowchart LR
       plant["ksu_daq_plant"] -- "AN1 wheel speeds,<br/>VectorNav velocity and accel<br/>(DAQ bus)" --> pi["ksu_daq_control<br/>SlipController"]
       plant -- "motor speed M165, torque M172<br/>(inverter bus)" --> vcu[VCU]
       vcu -- "inverter frames, forwarded<br/>to the DAQ bus" --> pi
       vcu -- "vcu_pi_status:<br/>the driver's request" --> pi
       pi -- "pi_torque_command:<br/>the ceiling" --> vcu
       vcu -- "M192: min(driver, ceiling)" --> plant
       lib["firmware/vcu/lib/vcu_control<br/>(one source)"] -. "built into" .-> pi
       lib -. "built into" .-> vcu
   ```
5. **Generate the plant's data instead of committing it**: `software/daq`'s `plant/`,
   `vehicle_params/` and `plans/` are kmslap exports committed by hand (`e2296c2`, plans
   `-dirty`). Build them from `analysis/` in Nix, as the DBC is built from `protocols/can`.
6. **4WD**: the plant only speaks Cascadia; DTI hub motors need their frames.

Past these, autonomy: FSAE Driverless missions on virtual sensors, with nobody driving. Its plan is
in [AUTONOMY.md](AUTONOMY.md).

## Progress

### 2026-11-29: step 1 done

- `ksu_daq_plant --to-vcu IF`: the driver's pedals to the VCU, the dash's RTD button, the
  torque from the VCU, the car held until the VCU first goes ready to drive. Works with
  `--autodrive` and `--gamepad`.
- `ksu_daq_bms_sim --acu`: the ACU's shutdown status (relays closed) and precharge done,
  every 96 ms, so the VCU runs without `--healthy-ts`. That flag fakes 450 V and 0 A every
  100 ms inside the VCU, which would fight the plant's and the BMS's real values.
- `nix run .#big-sim` (`sim/big-sim.nix`): the buses (or a private namespace), the five
  processes, their output marked by who said it.
- First lap, headless (`--private --for 72`): the controller in control (ceiling 240 N m),
  the VCU ready to drive 2.2 s after power-up, **ac18 in 59.47 s, 0 cones**. For comparison
  the plan is 57.64 s and autodrive without the VCU 59.10 s. The logger wrote a 6.5 MB MCAP.

- A DualSense through the VCU: read and ready to drive (headless). `--gamepad` without a
  device finds it, skipping its motion sensors' joystick (js1).

Not tried yet: the non-private run with Foxglove watching (needs the buses from
`setup_vcan.sh`), and someone actually driving with the gamepad.

### 2026-11-29: a view

- The plant draws the road (asphalt between the track's edges, on grass) and the start line,
  besides the cones and racing line it had. It publishes where the car is on the earth
  (`/plant/fix`) for a Map panel, and the pedals and the VCU's state in `/plant/state`.
- `sim/big-sim.layout.json`: the Foxglove layout above. The road was checked by drawing the
  same triangles top-down; the layout hasn't been opened in Foxglove yet.

### 2026-11-29: a bug the sim's neighbour found

The daq VM test (the controller against the SIL's supervisor) failed once in CI: a bad
frame from the Pi, with the controller's next good frame behind it before the VCU's next
tick, left the Pi in control. `PiSupervisor::reject()` cleared the healthy run, but the good
frame started it again before `step()` looked. A rejection now latches until the next
step (`firmware/vcu/src/pi_supervisor.cpp`), with a unit test for it.

### 2026-11-29: step 2 done

- `ksu_daq_plant --laps N [--lap-window MIN:MAX]`: stops after N autodrive laps and exits 1
  with the reasons if any wasn't clean. `--record FILE` writes its Foxglove channels to an
  MCAP.
- `big-sim --laps N`: the same through the whole loop, and every run records the plant.
- CI: `.github/workflows/_sim.yml`, one lap of ac18 in 58-61 s, the recordings uploaded.
- Locally: 59.50 s, PASS; with the window 50-55 s, FAIL and exit 1. Runs agree within
  0.03 s (59.47, 59.48, 59.50).
- First CI lap: 59.46 s, PASS, but the job died: the launcher's cleanup was `kill 0`, which
  took the runner's step shell (same process group) with it. It kills its own children now.

### 2026-12-23: step 4 done

- `ksu_daq_control --controller slip`: kmslap's launch/traction controller, `firmware/vcu/lib/vcu_control`
  itself (the VCU's source, built into software/daq through a flake input, not copied), in its
  slip mode: a PI holding the rear slip at 10% by scaling the driver's torque. It works from
  frames on the DAQ bus: the VectorNav's velocity and acceleration, the AN1 wheel speeds, the
  motor's speed and torque (M165, M172: the inverter's frames, which the VCU forwards to the
  DAQ bus), and the driver's request (`vcu_pi_driver_torque` in `vcu_pi_status`, the VCU's
  pedal map). The car's model comes from `vehicle_params/<vehicle>.toml`; the tuning is the
  VCU's.
- The ceiling is the controller's torque (its scale times the driver's request) while it is
  taking torque away, else 240 N m. With no fresh VectorNav, motor speed or `vcu_pi_status`, or
  its gear-ratio check failing, it is 240 N m too, so the worst it can do is the VCU's own
  behaviour. Started while moving (inputs coming back) it first hears them 40 times in a few
  microseconds, so its ground speed isn't 0 when it first looks at the slip.
- The default grip (the plant's tyre scale 0.6) never gets the rear wheels past the 10% target,
  so the ceiling stays at 240 and a run is the same as with `--controller fixed`: acceleration
  4.45 s, rear slip peak 0.058 under power, ac18 lap 59.59 s (59.47 s before). To see it work
  the plant takes `--tire-scale X` (big-sim `--tire-scale`), a test knob. Acceleration at 0.3:

  | | time | rear slip under power (torque > 20 N m), peak / mean |
  |---|---|---|
  | `--controller fixed` | 6.00 s | 10.14 / 3.42 (the wheels spin up and stay there) |
  | `--controller slip` | 5.61 s | 0.68 / 0.12 (peak at the start, then 0.10 at a 67-70 N m ceiling) |

- The VCU's own traction control is untouched (off by default); the Pi's is the first one the
  car has. `services.ksu_daq_control.controller` picks it on the car, `fixed` by default: it
  hasn't run on the car.
- Regression (default `--controller slip`): acceleration (`--smoke` and `--check`), skidpad,
  autocross, ebs-test and inspection pass, and one ac18 lap in 58-61 s (59.59 s, 0 cones).

### 2026-12-23: step 3, one emulation per device

- The models moved out of `software/daq/ksu_daq_models` to `sim/devices`: its own CMake project,
  Nix flake (`nix flake check ./sim/devices`: the library, its tests, the Python module) and tests.
  The C++ API and the Python module keep their names (`ksu_daq::models`, `ksu_daq_models`).
  daq, the autonomy driver and the root flake take it as a path input (`devices_src` / `devices`);
  daq's build runs the models' kmslap parity tests against its own `vehicle_params/` and
  `tests/vectors/`, which stay with daq.
- The plant: the VCU's M192 goes through `CascadiaCm` (VSM walk to Ready 0.25 s after the bus is
  up, the enable lockout, the 999 ms command timeout), and the plant says M170/M171 with it.
  The torque the plant gets is the model's, so a VCU that falls silent now loses its torque
  after a second instead of holding the last command.
- The BMS sim's `--acu` is the `Acu` model: precharge now takes about a second after start
  (`precharge_state` 1, then 2) where it was online at once.
- The VCU's `sim_car.cpp` builds the same sources: PlatformIO reaches them through
  `firmware/vcu/lib/ksu_devices`, a symlink to `sim/devices` (as `ksu-fw-common` is one to
  `firmware/common`), whose `library.json` takes only `cascadia_cm.cpp` and `acu.cpp`, and the
  SIL's Nix build compiles those two files. `Car::inverter_model = true` makes a test's inverter
  the model (two new tests in `test_powertrain`). Existing tests still send the inverter's
  frames by hand; none had to change.
- Left: `renode/fakecar.py` (its Python needs `.#python` built into the Renode tests'
  environment), the Orion's frames and the DTI's drive enable, which have no model yet, and
  `sim_car`'s ACU and BMS helpers.
- Regression: `pio test -e native` 439 passed; acceleration `--smoke`, `--check` on acceleration,
  skidpad, autocross, ebs-test and inspection, `--fault remote-stop`, and one ac18 lap in
  59.59 s (as before), 0 cones.

### 2026-12-23: the EMRAX past 230 N m (tq #222)

The VCU commands up to 240 N m (`MAX_TORQUE_LIMIT_NM`); the EMRAX datasheet's peak is 240 "for a
few seconds" (the 230 was an older figure). The plant now takes 240 end to end:

- kmslap: `PEAK_TORQUE["228HV"]` 240, the plant's motor map re-exported (`rwd_emrax.json` etc.,
  `car_step_*.c`). Those exports carry the stamp of the commit they were made on; re-export from
  a clean commit.
- CM model (`sim/devices` `CascadiaCm`): default torque limit 240, and an Iq cap
  (`iq_limit_a` 339 A, kmslap's `I_qmax` for the 228HV; 259.5 N m at psi_fw, so it binds only if
  the limit is raised). Iq stays linear in torque.
- The VCU: `motors::EMRAX_228_HV` peak 240 (`firmware/vcu/include/motors.hpp`). Its readers:
  `Drivetrain::wheel_cap` (the per-motor cap from the torque curve, was 230 below 4150 rpm, now
  240 below 3980 rpm), and nothing else on the EMRAX: the torque limit sent to the Cascadia and
  the pedal scale were already `MAX_TORQUE_LIMIT_NM` 240, the DTI frames use the hub motor's own
  spec. So it removes a 230 clip the Drivetrain put on what the car already commanded. On the
  car that is a margin given up: the time cap below is the sim's, the VCU has none, so a held
  pedal holds 240 for as long as it's held, as the KS6e did (user, 2026-12-25).
- **ESTIMATE, not data.** "A few seconds" above the datasheet peak is a time cap in the CM model
  (`peak_budget_s` 5 s over `peak_hold_nm` 230, then held to 230 until the budget has refilled to
  half, at 0.2 s per s). There is no motor thermal data. Calibrated only against the KS6e dyno log
  (`cardata/dyno/ks6e_2023-04-26_inverter.csv`): commands to 239.9 N m in three stretches over
  230 of 2.0, 2.8 and 3.5 s (8.3 s in 179 s), torque feedback to 244 N m (the inverter's own
  estimate; the dyno's shaft torque stays near 210), Iq to 454 A (the 228MV's cap, 453). The cap
  must let those through, and a test (`test_overpeak.py`) holds it to that. `kmslap overpeak`
  prints the model against the log.
- The log's commands are sparse (0.65-0.84 s apart inside the stretches), so the stretches are
  lower bounds: the longest could be up to about 4.8 s, inside the 5 s budget but not by much.
  Replayed through the cap (sample and hold), the log derates nowhere.
- The budget only drains and refills while the inverter is running: a derate outlasts a disable,
  clear faults or HV loss (no cooling while off). Conservative, and only matters within one sim.

### Found along the way

- **One pack (was two).** The plant had its own pack model (605 V, SOC 1.000 at the start)
  beside the BMS sim's (SOC 0.90). The BMS sim owns it now: the plant reads the pack voltage
  (0x6B1), temperature (0x6B2) and SOC (0x6B3) from the DAQ bus as the Orion reports them
  (ksu_daq/sim/pack_feed.hpp) and writes them over its own `bus_v`, `pack_temp` and `soc`
  each millisecond; its bus current still comes from its motor power over that voltage.
  Without a BMS sim the plant keeps its own pack. SOC is the Orion's 0.5 % steps.
- **Torque tops out near 113 N m** on the straights: the VCU's power loop, 80 kW x 0.9 / the
  motor's speed (`power_loop.hpp`), binding above about 5000 rpm (114 N m at 6029 rpm, 33.2
  m/s, 77.9 kW electrical; tq #26). Below that the torque is what the pedal asks. kmslap's
  lap solver holds the same 72 kW at the shaft, but its ac18 plan reaches 35.9 m/s where the
  sim tops out at 33.2: the gap is the follower or the plant, not the plan (not traced yet).
  The plans' pedal scale is the VCU's 240 N m, now also the plant's (2026-12-23, above).
- **Steering** goes to the VCU at the middle (2048 counts): the VCU only reports it, and it
  isn't calibrated.
- **Same car.** big-sim builds the SIL and daq from one vehicle (`big-sim-<vehicle>`), and
  asserts both were built for it.
