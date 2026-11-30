# Autonomy in the sim

The goal: `nix run .#big-sim -- --autonomous` runs a driverless mission with nobody
driving. An autonomy stack sees the track only through virtual sensors (a stereo camera,
a LiDAR, the VectorNav, the wheel speeds), decides where to go, and drives the virtual
car through the VCU's real firmware over CAN. CI checks the missions the way it checks
autodrive's lap today.

Nothing here exists yet. This is the plan, started 2026-11-30.

## The rules: FSAE Driverless 2026

The Formula SAE Driverless Supplement 2026 (V1.0, 29 Sept 2025) and SAE's Driverless
Roadmap (30 Sept 2025). The class is optional and scored separately from Electric for
2026-2029. In 2030, DV acceleration and skidpad count toward the 1000 points, and a
Driverless Cup adds trackdrive. It runs on the team's current car (DA.2.1.2), so the same
car carries a driver and the Driverless System. What the sim has to cover:

- **Missions (DO.1.2.1):** inspection, manual driving, the EBS test, acceleration, skidpad
  and autocross. Trackdrive is optional for 2026 and not run as an event (DD.4.6). The
  mission is picked on the car, never from an external device (DO.1.2.2), and the car
  shows it (DO.1.4).
  - Inspection: wheels off, spin the drivetrain slowly and sine-sweep the steering, then
    Finished after 25-30 s (DO.1.3).
  - EBS test: 40 km/h within 20 m, then the remote stop; stop within 8.5 m (DI.2.2).
  - Acceleration: staged 0.30 m behind the line; after the finish, stop within 75 m in
    the exit lane and go to Finished (DD.4.2).
  - Skidpad: staged 15 m behind the line, the laps in the right order; stop within 25 m
    (DD.4.3).
  - Autocross: one lap of a track nobody has mapped (no map data, DD.1.2.4). 200-500 m,
    straights of at most 80 m, at least 3 m wide, turns down to a 9 m diameter, staged
    6 m behind the line; stop within 30 m (DD.4.4, DD.4.5).
  - Every mission must reach Finished within 30 s of stopping, or it's an unsafe stop and
    DQ for that run (DD.2.1.3).
- **The track (DD.1):** small blue cones on the left, small yellow on the right, small
  orange for entry and exit lanes, large orange around the start, finish and timing
  lines. Small cones are 228 x 228 x 325 mm, large 285 x 285 x 505 mm. There may be stray
  markings and spare cones nearby (DD.1.2.1).
- **The Driverless System Status (DO.1.1, its flowchart):**
  - If the EBS isn't activated (released, or the startup check not passed):
    - Ready to drive: Driving.
    - Not ready to drive, but a mission selected, the DSMS on, the DSB checks good, the
      tractive system active and the brake engaged: Ready.
    - Otherwise: Off.
  - If the EBS is activated:
    - Mission finished, car at a standstill, shutdown circuit not opened by the remote
      stop: Finished.
    - Otherwise: Emergency.
  - The status lights show it: off, yellow steady (Ready), yellow flashing (Driving), blue
    steady (Finished), blue flashing (Emergency). An alert sound plays for 8-10 s in
    Emergency (DT.1.4).
- **Starting:**
  - The DSMS cuts the Driverless System from steering, braking and propulsion. Sensors
    and processing may keep running (DT.1.1.3).
  - Ready to drive comes only from the remote stop's Go, after at least 5 s in Ready
    (DD.3.2.2).
  - The car has 1 min from staging to reach Ready (DD.3.1.5).
  - Steering may actuate only when ready to drive (DT.2.1.2).
- **Braking:**
  - The DSB must pass a startup check (it builds pressure) before Ready, and is
    monitored after that (DT.3.1.3).
  - The EBS triggers on a DSB fault or a loss of power. From the shutdown circuit
    opening, deceleration starts within 200 ms and averages over 10 m/s² (DT.3.2).
- **The remote stop (DT.3.3):** the standard Remote Stop System. Stop opens the shutdown
  circuit; Go starts the selected mission. During a run it is the only thing that may
  send to the car; one-way telemetry off the car is allowed (DO.2.2).
- **The shutdown circuit (DT.4, DO.2.3):** a Driverless System relay (normally open; the
  system closes it in Driverless Mode only once the brakes hold pressure), the remote
  stop relay (bypassed in Manual Mode), and the EBS relay (opens with the isolation
  relays).

The relays, the DSMS and the remote stop are hardware. The sim models their logic and
their signals so the VCU's state machine can be tested against them.

## Principles

- **The plant stays the physics.** kmslap's double-track model is checked against kmslap
  and lapped in CI. The sensor sim draws the world from the plant's pose; it never runs
  physics of its own. Gazebo's physics would be a second car that disagrees with the first.
- **The stack sees only what the car would.** Sensor streams, and CAN: the VectorNav, the
  wheel speeds, the VCU's status. Ground truth (the car's true pose, where the cones really
  are) goes to the scorer and Foxglove, never to the stack. Each step below removes a piece
  of ground truth the stack starts out with.
- **The VCU stays in charge.** The stack asks; the VCU decides, as the Pi supervisor does
  today (`firmware/vcu/docs/pi-supervisor.md`): bounded requests, a rolling counter and a
  CRC, a timeout. The VCU runs the Driverless System Status, and only it commands the
  actuators. If the stack goes quiet while driving, the VCU opens the shutdown circuit
  and the EBS stops the car.
- **Same binaries, sim or car.** The stack doesn't know it's in a sim. What changes is where
  its sensor streams come from.

## Sensors

No published survey counts what FS driverless teams fit, but the published setups follow
one pattern: a ZED 2/2i stereo camera and a spinning LiDAR.

- AGH Racing: ZED 2i and an Ouster OS1-128.
- IIT Bombay: two ZED 2i and a Velodyne VLP-16, on a Jetson Orin AGX.
- ASU: a ZED and a VLP-32.
- UMD Racing: stereo only, adding a Hesai Pandar 64.
- AMZ: three cameras and a LiDAR.

Velodyne is part of Ouster now, so new spinning LiDARs mostly come from Ouster or Hesai.
What we simulate:

- **Camera: Stereolabs ZED 2i.**
  - Two 1920x1080 sensors, 30 Hz at 1080p or 60 Hz at 720p, a 12 cm baseline, about
    110° x 70° field of view, and an IMU.
  - Its depth needs the ZED SDK, which needs CUDA (the Orin). Without CUDA it's a UVC
    camera giving the raw stereo pair.
  - Detectors trained on FSOCO, the shared FS cone dataset, are the usual way to find
    cones in its images.
- **LiDAR: Ouster OS1, 64 or 128 channels.**
  - 360° horizontal, 45° vertical, 10 or 20 Hz, 1024 or 2048 columns, Ethernet.
  - Hesai's Pandar XT32 is the cheaper alternative. Hesai is on the US Defense
    Department's 1260H list, which may matter to the university.
- **Already on the car:** the VectorNav (GNSS/INS) and the wheel speeds, on CAN, which the
  plant already sends.

The models use these sensors' numbers, kept in one configuration file, so a different
choice later changes the numbers and not the code.

Sources: [AGH, IEEE](https://ieeexplore.ieee.org/document/10604539/),
[IIT Bombay, arXiv 2408.06113](https://arxiv.org/html/2408.06113),
[ASU, FS-AI 2024](https://www.researchgate.net/publication/382694852_Autonomous_Driving_Software_for_FS-AI_2024_-_ASU_Racing_Team),
[UMD Racing and Hesai](https://www.mybotshop.de/Autonomous-Racing-Formula-Student-Driverless-Hesai-Pandar-64-Sensor-Fusion-with-FPGA-Acceleration-UMD-Racing-Magdeburg-Sponsored-by-MyBotShop),
[Lund on AMZ](https://lup.lub.lu.se/student-papers/record/9069372/file/9069373.pdf),
[Arrabona Racing, MDPI](https://www.mdpi.com/2673-4591/113/1/27),
[ZED 2i with YOLOv11 on FSOCO, arXiv 2512.03886](https://arxiv.org/html/2512.03886v2).

## The computer

The stack builds and runs on both car computers, from the same NixOS module:

- **The Orin NX** (CUDA): the ZED SDK's depth, TensorRT cone detection.
- **The Pi 5:** the CPU paths only. LiDAR cones (ground removal, clustering), coloured
  by a small classifier on the camera's crops around each cluster, through ONNX Runtime.
  The x86 sim and the QEMU VM use these same CPU paths.

Each stage picks its implementation from the configuration (`cuda` or `cpu`), and the
interfaces between stages don't change. The Orin is the likely car computer: whether the
Pi keeps up gets measured in step 4.

## Transport: ZeroMQ and protobuf, after drivebrain

HyTech's drivebrain (`hytech-racing/drivebrain`, `drivebrain_comms/src/SimComms.cpp`) sends
every message as a two-part ZeroMQ frame: the protobuf type's full name, then its bytes.
The receiver looks the type up in the descriptor pool, logs it to MCAP and hands it on. Its
`tests/replay/mcap_replay.py` pushes a recorded MCAP back through the same socket at the
recorded pace. So a log from the car replays into the stack exactly as the sim feeds it.
We take that shape:

- `[type name, bytes]` frames; `ipc://` on one machine, `tcp://` between machines (the
  sensor sim on a laptop's GPU, the stack in a VM or on the Jetson).
- The protos live in `protocols/`, beside the CAN spec, built in Nix with their hashes
  pinned like `proto.sha256`. Images and point clouds use Foxglove's schemas
  (`foxglove.CompressedImage`, `foxglove.PointCloud`), so Foxglove shows them as they are.
- Every message goes into the MCAP with its schema, as the logger does for CAN today.
  Replay is one tool for the sim's recordings and the car's.

Where we differ from drivebrain:

- PUB/SUB with `ZMQ_CONFLATE` for sensor streams instead of PUSH/PULL with a 10000-deep
  queue: a late camera frame is worth less than the next one.
- No singletons; endpoints come from configuration.
- drivebrain has no license file, so we read it for ideas and copy no code.

Gazebo's own messages (gz-msgs) are protobuf too, so its bridge only repackages them.

## Driving the car: the interface

Today the Pi can only take torque away (a ceiling on the driver's request). Driverless
needs it to drive, steer and brake. Everything below goes into `protocols/can`'s spec, on
the buses the car has today, until the CAN FD car changes them:

- **The stack -> the VCU (DAQ bus):** `dv_drive_command` at 100 Hz: a torque request, a
  steering angle, a brake pressure, a rolling counter and a CRC, as `pi_torque_command`
  has.
- **The VCU -> the stack:** `dv_status`: the Driverless System Status, the selected
  mission, why it last went to Emergency, and the actuators' state.
- **The VCU -> the actuators (INV bus, the VCU's own):** commands only while the status
  allows it.
- **The dash -> the VCU:** the mission selection, and the DSMS's position.

The VCU runs the Driverless System Status, the missions' start and finish, the startup
check and the watchdogs. In Driving, the stack's torque request stands in for the pedal,
inside the VCU's own limits. It's tested natively like everything else in
`firmware/vcu`.

### Stub actuators

No hardware is designed yet. Each stub is deliberately simple: a command, a first-order
response with a rate limit, its state reported back. They live in the plant, since they
act on its physics, and any real design replaces the numbers, not the interface.

| Stub | Takes | Does | Reports |
|---|---|---|---|
| Steering actuator | an angle target and enable, from the VCU | slews the steering at a rate limit; idle when not enabled, so the driver steers | the angle, enabled, a fault |
| Brake actuator (the DSB) | a pressure target, from the VCU | builds pressure with a first-order lag; adds to the driver's brake | the pressure, a fault |
| EBS | the shutdown circuit's state | when it opens: full pressure after a delay (under 200 ms), whatever the DSB says; off when released | armed, triggered, the pressure |
| Remote stop | Go and Stop from a key, the gamepad or a Foxglove service | Stop opens the shutdown circuit; Go is sent to the VCU | a heartbeat, the last button |
| DSMS and mission switch | the sim's command line, or a Foxglove service | the switch position and the selected mission | their state |

The sim's faults (an actuator that sticks, a lost heartbeat, a stack that stops sending)
are flags on these stubs, so the tests can check that each one ends in Emergency.

## The clock

Everything runs on the wall clock: the plant (`realtime_ns`), the SIL (`hal::millis`), the
controller. Analytic sensors keep up with that easily. Rendered ones won't on CI's
GPU-less runners. Before rendered sensors go into CI, the plant owns a sim clock and the
SIL, the stack and the sensor sim step on it (lockstep), so a run that renders slowly is
the same run, only slower.

## Steps

0. **A spike.** Check that Gazebo (gz Harmonic) runs from Nix. It isn't in nixpkgs;
   `nix-ros-overlay` packages it with the ROS vendor packages, but that's unverified. It
   needs to render a camera image and a LiDAR scan of a track's cones headless, with
   EGL, on a laptop and with software rendering on a CI runner. If that's too painful,
   step 5 renders cones with our own small renderer instead.
1. **The stack's skeleton** (`software/autonomy`, C++ like `software/daq`): the ZeroMQ
   transport, the protos, MCAP logging and replay, building for x86, the Pi and the Orin.
   Check: unit tests, and a replay that round-trips.
2. **The Driverless System, with perfect knowledge.**
   - The CAN messages above; the VCU's Driverless System Status and missions; the stub
     actuators and the remote stop in the plant.
   - The DV tracks, generated: acceleration and skidpad from the rules' layouts, and
     autocross courses in blue and yellow (ac18's edges, and generated 200-500 m courses
     within DD.4.4.1).
   - Autodrive's path follower moves out of the plant into the stack, fed the true pose
     and the known track, commanding over CAN.
   - Checks in CI: each mission start to Finished (the EBS test, acceleration, skidpad,
     autocross), and each injected fault to Emergency.
3. **A cone sensor, and the stack's own state.**
   - The plant reports the cones in view, the way perception would: the field of view,
     range, colour, noise, missed cones, stray ones.
   - The stack estimates its own state from the VectorNav and the wheel speeds, maps the
     cones, and plans as it goes. No true pose and no known track.
   - Check: autocross on generated tracks, scored as the event: the time, cones, off
     course, the stop. Plus the other missions.
4. **An analytic LiDAR.**
   - The plant casts the OS1's beam pattern against the cones and the ground: a real
     point cloud, exact and cheap enough for CI.
   - The stack finds cones in it.
   - Check: the step 3 missions on LiDAR, cone recall against ground truth, and how long
     each stage takes on the Pi.
5. **Rendered sensors.**
   - The lockstep clock comes first.
   - Gazebo, posed from the plant every step, with the world generated from the track,
     renders the ZED 2i pair and a GPU LiDAR, bridged to ZeroMQ.
   - Camera cones: an FSOCO-trained detector, ONNX on the CPU in the sim, TensorRT on
     the Orin.
   - Check: locally on a GPU; in CI under lockstep, nightly if it's slow.
6. **The virtualized stack.** The stack runs in the `virtual` NixOS host (QEMU), from the
   same module as `orin-nx` and `pi5`, so the sim runs what the car deploys. The sensors
   reach it over TCP. CAN into the VM needs a way through (cannelloni, or the vm-test's
   in-VM vcan).
7. **The car.** The actuators, the remote stop, the DSMS, the status lights and the
   sensors and their mounts, on the bench, then the car. Steps 2-6 fix the interfaces the
   hardware has to meet.

The big sim's own steps (`README.md`) carry on alongside. Its step 3 (device models) is
where the stub actuators live with the Cascadia and ACU models.

## Prior art

- HyTech's drivebrain: the transport and replay above, and its cone inference (PR #53,
  `cuda_modules/`).
- FSOCO: the FS teams' shared, labelled cone image dataset.
- EUFS sim (Edinburgh) and AMZ's FSSIM: Formula Student Driverless simulators on Gazebo.
  Worth reading for the sensor models and the mission checks; check each one's license
  before taking anything.
