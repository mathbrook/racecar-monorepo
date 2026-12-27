# Autonomy in the sim

The goal: `nix run .#big-sim -- --autonomous` runs a driverless mission with nobody
driving. An autonomy stack sees the track only through virtual sensors (a stereo camera,
a LiDAR, the VectorNav, the wheel speeds), decides where to go, and drives the virtual
car through the VCU's real firmware over CAN. The missions are checked on a laptop with
one command each; CI builds, lints and runs every mission on the sim's clock (below).

This is the plan, started 2026-11-30. Progress is at the end.

## What CI runs, and what it doesn't

CI never runs anything rendered: that runs on a laptop. `nix run .#big-sim -- --mission NAME`
exits with pass or fail, the same way `--laps` does. Since #435 CI runs whole missions too, on
the sim's clock (`--fast`, The clock below): each scored, in seconds. CI runs:

- builds for x86 and aarch64 (the Pi and the Orin), with warnings as errors;
- unit tests: the transport, the protos, the VCU's Driverless System Status and its
  missions' logic (natively, as `firmware/vcu` is tested now), the stack's stages on
  canned inputs;
- linting: clang-format, and `buf lint` on the protos;
- smoke tests that take seconds: the stack starts, a message round-trips through Zenoh
  into an MCAP and back out through replay, and the sim reaches Ready, then Driving;
- the missions, `big-sim --fast --mission NAME --check` (acceleration, skidpad, autocross, the
  EBS test, inspection, autocross on the stack's own map, two laps of trackdrive, two of endurance) and three faults to Emergency
  (`remote-stop`, `stack-silent`, and `off-course` on autocross: the stack's own abort), and one of them run twice to show it's the same run
  (`sim/determinism.sh`). In `_sim.yml`; real time stays on the laptop.

## Use tools that exist

We don't write a 3D renderer, a physics engine or a sensor simulator. If a tool doesn't
work, we find a way to run it (a container, another machine over Zenoh's `tcp/`, another
packaging) or we pick another existing tool. We don't replace it with our own. The glue
that's ours: the plant's pose going into the renderer, the Zenoh bridge, the scorer.

## The rules: FSAE Driverless 2027

The Formula SAE Driverless Supplement 2027 (V1.0, 7 Oct 2026, which supersedes the 2026 one) and SAE's Driverless
Roadmap (30 Sept 2025). The class is optional and scored separately from Electric for
2026-2029. In 2030, DV acceleration and skidpad count toward the 1000 points, and a
Driverless Cup adds trackdrive. It runs on the team's current car (DA.2.1.2), so the same
car carries a driver and the Driverless System. What the sim has to cover:

- **Missions (DO.1.2.1):** inspection, manual driving, the EBS test, acceleration, skidpad
  and autocross. Trackdrive is optional (DO.1.2.1) and not run as an event (DD.4.6). The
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
- **Mounting (DT.2.4):** every Driverless System Component (sensors, cameras and the like,
  not antennas, DT.2.4.1) sits inside the volume of the chassis and tires' outside
  surfaces, or where aero devices may go (DT.2.4.2, T.7.5-T.7.7). Checked in
  `analysis/kmslap/chassis/rules.py`.
- **Inspection (DI):** to run in Driverless Mode the car passes technical inspection,
  Driverless inspection and the EBS test (DI.1.1). After approval only sensor
  adjustment, actuator (de)coupling and approved sensor covers may change (DI.3.1);
  removing or installing Driverless parts voids it (DI.3.2). Post inspection (DI.4): a
  car that scored points in any Driverless Dynamic event must still complete the
  inspection mission afterwards, or it is a DQ (DI.3.1 changes are allowed).
- **Component summary (DS.1.2):** the team lists the components that are part of the
  Driverless System and serve no other function on the car. They aren't judged at Cost
  and may guide Design. Submission details are on the Event Website.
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
  - Steering may actuate only when ready to drive (DT.2.2.2).
  - DSMS on means nobody in the car; the DSO may activate the tractive system, but no
    other manual step is done at the vehicle (DT.1.1.4). Nothing in the start may need a
    person aboard or a switch flipped by hand.
  - Sensor/actuator power: with the DSMS or the low-voltage master switch off, power to
    every steering and brake actuator is removed (DT.2.1). The DSMS itself is direct
    acting, not through a relay or logic (DT.1.1.1.b). A hardware requirement; the VCU
    can't meet it in software alone.
  - The car must not start moving until it has been in Driving for 3 s (DD.3.2.3), and a
    run that hasn't started within 30 s of Go is a DNF (DD.3.2.4). Both are new in 2027. The
    VCU holds the car for the 3 s (`stack_drives` stays off, the brakes held; the inspection
    is exempt), and `dv_score` fails a run that moves early or starts over 30 s after Go.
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
  and lapped. The sensor sim draws the world from the plant's pose; it never runs
  physics of its own. Gazebo's physics would be a second car that disagrees with the first.
- **The stack sees only what the car would.** Sensor streams, and CAN: the VectorNav, the
  wheel speeds, the VCU's status. Ground truth (the car's true pose, where the cones really
  are) goes to the scorer and Foxglove, never to the stack. Each step below removes a piece
  of ground truth the stack starts out with.
- **The stack decides, the VCU executes** (decided 2026-12-26, #543). Every driving
  decision is the stack's: the mission (the line, the laps, the stop, the inspection's
  sweep and its length), the torque, steering and brakes, stopping the car at the end and
  asking for Finished (`dv_mission_finished`), and ending a run it can't go on with
  (`dv_abort`, #539). The VCU is a thin safety executor. It checks what the stack asks for,
  as with the Pi supervisor (`firmware/vcu/docs/pi-supervisor.md`): bounded requests, a
  rolling counter and a CRC, a timeout. It accepts Finished only on DO.1.1.1's conditions (in
  Driving, at a standstill). It keeps the safety reactions that act whatever the stack says
  (the remote stop, the DSMS, the mission switch, the EBS and DSB checks, the TS lost), the
  rules' timings (5 s before Go, DD.3.2.2; the 3 s hold, DD.3.2.3) and the hard bounds, and
  only it commands the actuators and the shutdown circuit. If the stack goes quiet while
  driving, or asks to end the run, the VCU opens the shutdown circuit and the EBS stops the
  car. Who decides what, with the rules: `firmware/vcu/docs/driverless.md`, "Who decides
  what".

```mermaid
flowchart LR
    subgraph stack["the stack decides (car computer)"]
        mission["the mission: line, laps, stop,<br/>the inspection's 26 s"] --> drive["torque, steering, brakes"]
        mission --> fin["Finished asked for<br/>(stopped by its own brakes)"]
        sup["supervisor"] --> abort["dv_abort + reason"]
    end
    subgraph vcu["the VCU executes (MCU)"]
        bounds["hard bounds: torque, ±30 deg,<br/>20 bar held before Driving;<br/>regen: fade, BMS, each motor, bias"]
        accept["Finished accepted: Driving, past the 3 s hold,<br/>at a standstill (DO.1.1.1); the brake floor till then;<br/>the inspection's 29.5 s backstop (DO.1.3.2)"]
        react["safety reactions, whatever the stack says:<br/>remote stop, DSMS, mission switch, EBS/DSB,<br/>TS lost, the stack silent; 5 s Go, 3 s hold"]
        relay["DV relay / shutdown circuit"]
    end
    drive -- "dv_drive_command<br/>dv_regen_command (#557)<br/>the Orin's UART first, DAQ CAN the backup (#582)" --> bounds --> act["steering, DSB, inverters"]
    bounds -- "vcu_motor_torque_commands:<br/>the regen given" --> drive
    fin -- "dv_mission_finished" --> accept -- "open" --> relay
    abort -- "dv_abort" --> react -- "open" --> relay
    relay --> ebs["EBS: Finished or Emergency"]
```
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

## Transport: Zenoh and protobuf, after drivebrain

HyTech's drivebrain (`hytech-racing/drivebrain`, `drivebrain_comms/src/SimComms.cpp`) sends
every message as a two-part ZeroMQ frame: the protobuf type's full name, then its bytes.
The receiver looks the type up in the descriptor pool, logs it to MCAP and hands it on. Its
`tests/replay/mcap_replay.py` pushes a recorded MCAP back through the same socket at the
recorded pace. So a log from the car replays into the stack exactly as the sim feeds it.
We keep that frame shape, on Zenoh (`zenoh-cpp` over `zenoh-c`, 1.10.1) instead of ZeroMQ:

- The frame is a sample: the **topic** is the key expression `ksu/<run>/<topic>` (the default
  run is named `default`, so prefixes never nest), the **type** is the sample's encoding
  (`application/protobuf;ksu.autonomy.v1.ConeArray`) and the **bytes** are the payload.
  The topic still picks the stream, so two streams of one type (the left and right cameras)
  stay apart, and the type still lets the recorder, replay and Foxglove read the bytes.
  `Envelope`, `decode()` and the MCAP files are as they were.
- The protos live in `protocols/autonomy`, beside the CAN spec, compiled by the stack's
  build and checked by `buf lint`. Images and point clouds use Foxglove's schemas
  (`foxglove.CompressedImage`, `foxglove.PointCloud`), so Foxglove shows them as they are.
- Every message goes into the MCAP with its schema, as the logger does for CAN today.
  Replay is one tool for the sim's recordings and the car's.

Why Zenoh over ZeroMQ:

- **Shared memory** for the big payloads (camera images, point clouds, step 4) between
  programs on one machine: Zenoh has it built in, ZeroMQ copies through a socket. Not wired
  yet: today's messages are small, and `Envelope` owns a `std::string`. zenoh-c is built
  with SHM, so it is a follow-up for step 4.
- **Discovery.** Peers on a machine find each other by multicast scouting, with no
  endpoint to agree on, no bind/connect roles and no socket files to clean up.
- **Cross machine to the Orin** is the same API: `--connect tcp/ORIN:7447` on the laptop
  (the sensor sim on its GPU) and `--listen tcp/0.0.0.0:7447` on the Orin. Locators are
  explicit, so nothing relies on multicast across a network.

Runs are kept apart by the key prefix: `--run NAME` (or `$KSU_RUN`) gives `ksu/NAME/...`,
and peers that do see each other exchange nothing outside their prefix. Where multicast
doesn't work (the Nix sandbox, the VM test) tests and big-sim pass `--no-scout` and explicit
loopback locators: big-sim gives every run a unique run name and a free port the stack
listens on, which the plant and the recorder connect to. Run names and topics are validated
at startup (no empty or doubled `/`, none of `* $ ? #`). A session listens on loopback only
(`tcp/127.0.0.1:0`) unless `--listen` says otherwise, so nothing is open to the network by
default; across machines give `--listen tcp/0.0.0.0:7447` on one side and `--connect` on the
other. big-sim's recorder takes everything under the run's prefix, so its `stack_*.mcap` now
holds the plant's `perception/*` cones as well as `state/estimate`. A replay waits for a
matching subscriber before its first message (`--wait`, default 5 s) so none are lost.

Where we differ from drivebrain:

- Pub/sub with short queues instead of PUSH/PULL with a 10000-deep queue: `receive()` is a
  bounded, 100-deep drop-oldest queue (as ZeroMQ's high-water mark was), and a receive that keeps only the newest message per topic
  (`Subscriber::receive_latest`): a late camera frame is worth less than the next one.
- No singletons; one `Session` per program, from its command line.
- drivebrain has no license file, so we read it for ideas and copy no code.

Gazebo's own messages (gz-msgs) are protobuf too, so its bridge only repackages them.

## Beyond pub/sub (planned 2026-12-25)

Zenoh has more than pub/sub: queries with replies, stored keys, liveliness tokens and an
admin space. Streams (sensors, the estimate) stay pub/sub; the rest moves to what fits it.
In this order, each on tq:

1. **The sim's clock drives the stack (#435 and #441, done 2026-12-25: The clock,
   below).** The plant owns the clock
   (`ksu/<run>/clock`); every node advances only when the clock does, and a node waiting
   on its inputs holds the clock back. On the car the clock is the wall clock and node code
   doesn't change. The VCU SIL gets a stepped mode (its harness only; the firmware logic is
   ticked by the clock instead of a timer). This makes runs faster than real time, the same
   seed gives the same run, CI runs whole missions, and one command scores many generated
   autocross courses. Gazebo needs lockstep anyway (The clock, below).
2. **Supervision (#436, done 2026-12-25: Supervision, below).** Each node declares a liveliness
   token; the stack's supervisor
   sees a node die at once and degrades (perception gone: slow down and creep). The admin
   space gives a live graph of the nodes and who publishes what. **The safety path stays
   on CAN:** the VCU's stack-alive check (DD.3.2.2) never depends on Zenoh.
3. **The cone map as keys (#437).** `ksu/<run>/map/cones/<id>`, one per cone: the mapper
   writes changes, and a late joiner (Foxglove, the Orin back from a dropped link) reads
   the current map instead of waiting. The recorder becomes a storage on `ksu/<run>/**` and
   still writes MCAP. Parameters as queryable keys only when live tuning is wanted.
4. **The stack as a declared graph (#438).** One file of nodes, their topics and where
   each runs (laptop, Orin, Pi), and one launcher. dora-rs's idea, not the framework; after
   step 4's perception nodes exist.

## Supervision

Each node of the stack holds a Zenoh liveliness token while it runs (`liveliness.hpp`): the key
`ksu/<run>/@alive/<node>/<zid>` (the zid is the Zenoh session's own id, which ties the admin space's entries to the node), where node is `driver`, `recorder`, `stack` (the heartbeat program),
`replay`, `plant`, and one `perception/<sensor>` per cone sensor (`perception/zed2i`,
`perception/os1`: the plant's cone publisher, until the real nodes exist). A program that exits or
dies closes its session, and every watcher sees its tokens go at once, with no timeout. `@alive`
is a verbatim chunk, so `ksu/<run>/**` (the recorder's) never matches it, and a token is not a
sample, so nothing is recorded. The sim's clock members (`clock/member/<name>`, The clock) use the
same watcher code (`LivelinessWatcher`), with their own keys.

```mermaid
flowchart LR
    plant["plant<br/>(@alive/plant,<br/>@alive/perception/zed2i,<br/>@alive/perception/os1)"] -- "perception/*/cones" --> driver
    subgraph driver["driver (@alive/driver)"]
        watch["NodeWatch<br/>perception tokens"] --> sup
        msgs["cone messages<br/>(age)"] --> sup["Supervisor<br/>nominal / creep / stopped"]
        line["given line: PlanFollower's<br/>errors, its place jumping"] -- "3 m or 60 deg for 0.1 s,<br/>or a jump: aborted, off course" --> sup
        corr["--map: the mapped cones'<br/>corridor (not the line)"] -- "1.5 m past the cones or<br/>60 deg for 0.1 s: aborted, off course" --> sup
        pose["no pose for 1 s while<br/>the VCU lets it drive"] -- "fault(): aborted,<br/>stack fault" --> sup
        sup -- "limit(): torque cut,<br/>brakes above the creep speed;<br/>aborted: dv_abort + reason, 50 bar" --> cmd["dv_drive_command<br/>100 Hz, always"]
    end
    sup -- "supervisor/status<br/>SupervisorStatus (mode, abort)" --> rec["recorder, plant, Foxglove"]
    cmd -- "CAN: DAQ bus" --> vcu["VCU: stack-alive check<br/>(DD.3.2.2), on CAN only;<br/>dv_abort: relay open, Emergency"]
    admin["Zenoh admin space<br/>(publishers, subscribers, tokens)"] --> graph["ksu_autonomy_graph"]
```

**The supervisor** (`supervisor.hpp`, the driver's; its perception inputs `--map` only: the driver
that drives on a known plan doesn't need perception, but it has the line check below) is a state
machine on two perception inputs: the perception nodes'
tokens (`NodeWatch`, `perception` and what is under it) and the cone messages' age. Perception is
lost when a token that was there has gone while none is left (at once, though the last message is
fresh), or no cone message has come for `--lost-after` (0.5 s: five scans of the OS1's 10 Hz).
Before the first message there is nothing to supervise (no map, no line, the car doesn't drive).

| Mode | When | The driver |
|---|---|---|
| nominal | perception there | drives as the line asks |
| creep | perception lost | the speed held to `--creep-mps` (2 m/s): torque cut above it and faded under it, brakes above it (8 bar per m/s over, at most 40); steering as the line asks |
| stopped | in creep for `--creep-budget-s` (4 s) or `--creep-budget-m` (30 m, braking from speed counts), whichever first | brakes held at 50 bar (a finished mission's), no torque |
| stopped, aborted | the line lost; perception lost 20 s without a break while Driving; the stack's own fault (below) | as stopped, for good, and `dv_abort` with its reason in every frame: the VCU goes to Emergency |

```mermaid
stateDiagram-v2
    [*] --> nominal
    nominal --> creep: perception lost
    creep --> nominal: a token, 3 messages in a row
    creep --> stopped: the budget spent (4 s, 30 m)
    nominal --> stopped: 3 losses in 10 s
    stopped --> nominal: a token, 3 messages in a row
    stopped --> aborted: perception lost 20 s unbroken, in Driving
    nominal --> aborted: the line lost (off course),<br/>no pose 1 s (stack fault)
    creep --> aborted: the line lost, no pose
    stopped --> aborted: the line lost, no pose
    aborted --> [*]: dv_abort to the VCU: Emergency.<br/>Nothing brings it back
```

**The line lost (#537)**, on every run that drives a line, for 0.1 s, is stopped, for good: no
torque, 50 bar, the steering from where it was to straight at 20 deg/s (not the follower's full lock,
which while braking sweeps a full-lock circle), and nothing brings it back to nominal. On a given line
(trackdrive, autocross; `Supervisor::on_line`): the follower's lateral error past 3 m (the car's
centre past the edge of any course: DD.4.4.1's narrowest is 3 m), its heading error past 60 deg (a
spin; ac18's sliding lap peaks at 14 deg of body slip), or its nearest point jumping along the line
further than the car could have gone (`PlanFollower::continuity_lost`: the forward search snapped to
a section that comes back near). With `--map` (`Supervisor::on_corridor`) the line can't judge: it
is laid again every 0.1 s from the car's pose, so a drift moves it with the car and a replan can
jump it. There the car is judged by the corridor its mapped cones make: the nearest blue and yellow
within 10 m as a gate, the way through along their cone lines (each cone to the next of its colour),
off it 1.5 m past either cone line or 60 deg from the way through. Where the map has no gate (its
start, one side's cones missing, a pair whose lines don't run together within 30 deg or that isn't
square to them within 30 deg: cones from different parts of the course) there is no verdict and the
state holds; once
a corridor has been seen, no mapped blue or yellow cone within 10 m is off. A step the line isn't
checked (not driving, the mission over) forgets an excursion being timed; a pose that isn't a
number gives no verdict. Without it both cars spun on trackdrive and circled off the course
at full lock, the hub car at 27.6 m/s until its pack was empty: the follower's LQR, 8-170 m off the
line, saturates the steering, and its speed PI holds the plan's speed. The VCU can't see this (it has
no track), so the stack ends the run (below).

**Ending the run (#539).** A run the stack can't go on with ends: the line lost (off course),
perception lost for `perception_abort_after_s` (20 s of one unbroken loss while the VCU lets the
stack drive, and stopped: under DD.2.1.3 b's 30 s from stopping to Finished, well past the 10 s
`perception-lost-long` gap; short losses don't add up to it, and a perception restart while staging
never counts), or the driver's own fault (`Supervisor::fault`: no pose for 1 s while the VCU lets it
drive). The line check runs only while the VCU lets the stack drive, so off course is gated the same
way. Inspection runs no supervisor (the car is on stands), so the stack never aborts it. The
supervisor latches the abort for the program's life, and every `dv_drive_command` from then on
carries `dv_abort` and `dv_abort_reason` (1 off course, 2 perception lost, 3 stack fault), inside its
counter and CRC. The VCU takes it as a fault: relay open, the EBS, Emergency, `vcu_dv_reason` stack
abort with the stack's reason (`firmware/vcu/docs/driverless.md`, "The stack's abort"). The brakes
stay asked for (50 bar, no torque) whether the VCU still lets the stack drive or not: belt and
braces until the EBS holds the car. The driver logs `the run ends: dv_abort (off course) ...` and
`the VCU confirms Emergency`; `SupervisorStatus.abort` carries the reason.

Back to nominal when a token is there and three messages have come in a row, from creep or from
stopped alike: from stopped the car goes straight to nominal and launches from standstill, the
follower's own limits (6 m/s^2) governing the launch. A budget a loss has spent stays spent after
the resume, and refills only once perception has been healthy for 2 s (a burst-and-gap perception
can't cycle between creep and nominal for ever); 3 losses within 10 s go straight to stopped. The reason (`perception lost: no
cones for 0.52 s`, `... its liveliness token is gone`, `... the creep budget (4 s, 30 m) is spent,
stopping`) is logged (`[stack] ... supervisor: creep: ...`) and published with the mode, the
perception's age and the budgets used on `supervisor/status` (`SupervisorStatus`, on a change and
every second), where the recorder and Foxglove have it.

**It never touches the safety path.** The supervisor lowers what the driver asks for and never
raises it. `dv_drive_command` goes out at 100 Hz with its counter and CRC in every mode, as the
driver always sent it, so the VCU hears the same live stack; it is the VCU's check on that frame
(DD.3.2.2, `firmware/vcu/docs/driverless.md`) that trips on a dead stack, not this, and the VCU
has no Zenoh. The supervisor has the car slow and stop in good order for a perception that is
gone, before anything else would, and asks for Emergency in that same frame when the run is over;
the VCU's own checks stand either way.

**The graph** (`ksu_autonomy_graph`, text or `--json`, `--watch SEC`): every session of ours enables
Zenoh's admin space (`adminspace/enabled`), which lists, per session, the publishers and subscribers
its neighbours declared to it, with the sessions that declared them (`@/<zid>/<whatami>/<kind>/<key>`). The tool
reads the `@alive` tokens through a liveliness subscriber (the admin space lists no token a session learned that way, so the zid is in the key) and asks the admin space for everything else under `ksu/<run>/`, joins them by session, and prints
each program (named by its token) with its topics, then each topic's writers and readers (a
subscription's pattern, the recorder's `**` too, matched). So `Publisher` declares a Zenoh
publisher per topic (`transport.cpp`): a bare `put` isn't in the admin space. A program with
several tokens (the plant) is one program: the graph is by session, not by token. The sim's clock
keys are left out without `--clock`. Pure parts and their tests: `graph.hpp`.

    $ ksu_autonomy_graph --run default
    run default: 3 programs
    driver  (session 5f0d2a4e)
      publishes:  map/cones, planner/path, state/estimate, supervisor/status
      subscribes: perception/os1/cones, perception/zed2i/cones
    ...

**The faults** (`big-sim --mission autocross --map --fault perception-lost[-long]`, sim/README.md):
the plant stops publishing cones 8 s into Driving; for the long one it also withdraws its sensors'
tokens. The plant, as the scorer, watches the car (its own truth) and `supervisor/status`:
the car must slow for the loss (at least 1.5 m/s below its speed then), the supervisor must report
creep with a reason; a short loss (2.5 s) must not stop the car, a long one (10 s) must stop it;
then the cones come back and the car must be nominal and speeding up again within 8 s, and the VCU
must not go to Emergency at any point. `PerceptionLossCheck`'s state machine has its own unit
tests (`software/daq/tests/perception_fault_test.cpp`), and the supervisor's
(`software/autonomy/tests/supervisor_test.cpp`).

## Driving the car: the interface

Today the Pi can only take torque away (a ceiling on the driver's request). Driverless
needs it to drive, steer and brake. Everything below goes into `protocols/can`'s spec, on
the buses the car has today, until the CAN FD car changes them:

- **The stack -> the VCU (DAQ bus):** `dv_drive_command` at 100 Hz: a torque request, a
  steering angle, a brake pressure, a rolling counter and a CRC, as `pi_torque_command`
  has. On the hub cars `dv_regen_command` beside it (#557): each hub motor's regen, its
  braking regen first; the VCU bounds it and reports what it gives on
  `vcu_motor_torque_commands`, and the brake pressure is the rest
  (`firmware/vcu/docs/regen.md`, "Driverless").
- **The VCU -> the stack:** `dv_status`: the Driverless System Status, the selected
  mission, why it last went to Emergency, and the actuators' state.
- **The VCU -> the actuators (INV bus, the VCU's own):** commands only while the status
  allows it.
- **The dash -> the VCU:** the mission selection, and the DSMS's position.

The VCU runs the Driverless System Status, the start's rules (Go after 5 s, the 3 s hold),
accepting the stack's Finished at a standstill, the startup check and the watchdogs; the
missions themselves, and when they're done, are the stack's (#543). In Driving, the stack's
torque request stands in for the pedal, inside the VCU's own limits. It's tested natively like everything else in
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

On the car, and in the big sim by default, everything runs on the wall clock: the plant
(`realtime_ns`), the SIL (`hal::millis`), the controller, the stack. `big-sim --fast` runs on
the sim's clock instead (#435): the plant owns it and every other program steps only when it
ticks, so a run goes as fast as the programs can step (5 to 7 times real time on a laptop,
Progress below) and the same run is the same run each time. Gazebo's rendering (step 4) steps
on the same clock, so a run that renders slowly is the same run, only slower.

```mermaid
sequenceDiagram
    participant P as plant (the clock)
    participant M as each member (vcu, bms, control, logger, stack)
    Note over P,M: before step 0 each member opens its CAN sockets, then declares<br/>its liveliness token ksu/RUN/clock/member/NAME. The plant waits for all
    loop every 1 ms of sim time, step k
        P->>P: wait for the acks of step k-1 from the members due then (or their leaving)
        P->>P: drain its CAN sockets to the counts, then step k (5 x 0.2 ms), send its frames
        P->>M: ksu/RUN/clock "k T_k bus=N ..." (every frame on each bus so far)
        M->>M: drain each CAN socket to N less its own, sorted by ID, at time T_k
        M->>M: its step at T_k (the VCU's tick, the 100 Hz loop when due ...), send its frames
        M->>P: ksu/RUN/clock/ack/NAME "k NEXT_NS bus=SENT ..."
    end
```

- **One clock, the plant's.** Each tick is a millisecond of sim time, the plant's own loop (its
  5 steps of 0.2 ms). The tick goes out on `ksu/<run>/clock` (Zenoh, the stack's transport, the
  run's prefix): the step, its time T (ns since the Unix epoch: the wall clock at the plant's
  start plus the steps, so the stamps read as dates) and, for each CAN interface, every frame
  sent on it so far by anyone. Text, one line: `STEP T_NS vcan_daq=N vcan_inv=N ...`.
- **The barrier is the acks.** After its step each member puts `STEP NEXT_NS IF=SENT ...` on
  `ksu/<run>/clock/ack/<name>`: the frames it has sent so far on each interface, and when it
  next wants to step. The plant starts the next tick once every member due at this one has
  acked it; a member that isn't due (the BMS sim steps every 8 ms) isn't waited for. A member
  still working holds the clock back. Ticks and acks are put lossless (congestion control
  Block) and express, and with `--fast` every publish on the transport is lossless
  (`SessionOptions::lossless`), so nothing a run depends on is dropped.
- **The CAN frames still go over vcan, deterministically.** vcan delivers to every other socket
  on the bus at once, but when it does relative to a reader is the kernel's affair. So the counts:
  before its step a member reads each socket until it has the tick's count for that bus less the
  frames that socket sent itself, waiting if the kernel hasn't delivered them yet. Those are
  exactly the frames sent before the step: the plant's of this tick, the others' of the last.
  Their order across senders is then made canonical: sorted by ID (standard before extended),
  each ID's frames in their order (one sender's). The plant drains its sockets the same way at
  the start of each tick. Frames from the members' step k reach the plant at its step k+1 and
  each other at k+1, as about a millisecond's latency does in real time. A frame that never comes
  (the socket's queue overflowed, `SO_RXQ_OVFL`, or nothing within 10 s) would leave every later
  step short of it, so it ends that program at once (exit 3, the bus and how many of how many
  frames), and the plant fails the run (below). The queues are big enough without privileges:
  readers ask `SO_RCVBUF` 1 MiB (8 MiB with `SO_RCVBUFFORCE` where allowed, the private
  namespace), which `net.core.rmem_max` caps at about 400 kB on a stock kernel (212992, doubled),
  room for about 440 frames; the DAQ bus carries about 3.4 frames per ms and every member but the
  BMS sim (8 ms, on the inverter bus) drains each ms.
- **Zenoh's own messages** (the cones the plant's sensors report, to the stack) are published
  before the tick that follows them, on the same link, so the stack has them when the tick comes.
- **The on-board links count like a bus** (#582): the SIL's two Unix sockets (the CM5's SPI blocks, the
  Orin's UART packets) are `link_cm5` and `link_orin` in the ticks and acks, each end draining to the
  count less its own, so a step sees exactly the packets sent before it.
- **Each member steps on the clock** (each with `--clock NAME` and the transport's flags):
  - the VCU's SIL (`firmware/vcu` `sil/sil_main.cpp --clock-fds IN OUT`): only its harness
    changes, the firmware's logic doesn't. It reads a tick line, drains its four buses to the
    counts, sets `hal::millis` to the tick's time and ticks the VCU once, and answers. It doesn't
    link Zenoh (a PlatformIO project, built for the Teensy too): `ksu_autonomy_clock_pipe` is its
    Zenoh side and runs it with the ticks on fd 3 and the acks on fd 4;
  - the BMS sim and the ACU (`ksu_daq_bms_sim --clock bms`): its 8 ms step;
  - the Pi's controller (`ksu_daq_control --clock control`): its reader drained each tick, its
    100 Hz loop on the sim's time;
  - the logger (`ksu_daq --clock logger`): each tick's frames stamped with its time;
  - the stack's driver (`ksu_autonomy_driver --clock stack`): its reader drained each tick, its
    100 Hz loop and its estimator on the sim's time (`set_sim_now`: `now_ns()` is the tick's);
  - the stack's recorder (`ksu_autonomy_record --sim-clock`) follows the clock without holding it
    back, stamping with its latest tick. It doesn't subscribe the clock's own keys into its queue
    (`Subscriber`'s `exclude`): a few of them a millisecond would crowd out the stack's messages.
- **A dead member doesn't hang the clock.** Each member holds a liveliness token
  (`ksu/<run>/clock/member/<name>`) while it runs; when its process dies its session closes and
  the plant drops it from the barrier at once (`--fault stack-silent`: the stack is killed, the
  plant goes on, the VCU sees the silence and goes to Emergency 70 ms later, 60 ms in real time). A
  member that is alive but hasn't acked in `--clock-timeout` (10 s) is dropped too. Either way the
  run isn't the one it would have been, so the plant stops and fails it (exit 1, `FAIL: the sim's
  clock: vcu exited at 12.345 s`), except for the stack killed on purpose by `--fault stack-silent`.
- On the car nothing changes: without `--clock` every program reads the wall clock as before, and
  the code paths are the old ones. The topology changes only with `--fast`: the plant listens
  and every other program connects to it.
- `sim/determinism.sh ARGS` runs `big-sim --fast ARGS` twice and diffs every line the plant logs
  (each event at its sim time, the score). CI runs it on the mapped autocross.
- The course sweep (#441, done 2026-12-25): `nix run .#sweep` (sim/README.md, "The course sweep").

### Rendered sensors on the clock (#555)

`big-sim --fast --mission autocross --map --sensors rendered-lidar`: Gazebo renders the OS1 and
the stack's detector finds the cones in its scans. Gazebo and the detector are members of the
clock (`gz`, `lidar`), and Zenoh messages between members are counted on the clock as CAN frames
are: a member's ack says how many it has published on a topic (`perception/os1/points=N`), the
tick carries the sums, and a member waits until it has received that many on the topic before it
steps (`Subscriber::wait_received`). Whatever link a message takes, each step sees exactly the
messages sent before it. A scan reaches the driver two ticks after its time.

```mermaid
sequenceDiagram
    participant P as plant (the clock)
    participant G as gz (ksu_autonomy_gz_lidar + Gazebo)
    participant L as lidar (ksu_autonomy_lidar_cones)
    participant S as stack (ksu_autonomy_driver)
    Note over G: due every 100 ms of sim time; L and S every tick
    P->>G: sim/truth/pose (every 10 ms), then tick k "... sim/truth/pose=n"
    G->>G: wait for pose n, send it down fd 3: ksu::PosePipe sets the car,<br/>steps the world, the gpu_lidar renders, the scan comes back on fd 4
    G->>L: perception/os1/points (foxglove.PointCloud, stamped T_k)
    G->>P: ack k "... perception/os1/points=m"
    P->>L: tick k+1 "... perception/os1/points=m"
    L->>L: wait for scan m: ground, clusters, cones, colours
    L->>S: perception/os1/cones (ConeArray, stamped T_k)
    L->>P: ack k+1 "... perception/os1/cones=c"
    P->>S: tick k+2 "... perception/os1/cones=c"
    S->>S: wait for cones c, map them at the pose of T_k, plan, drive
```

Gazebo steps only when asked: with no pose to render, `ksu::PosePipe` holds its world's loop, so a
scan that takes 100 ms of wall time to render costs the run 100 ms and changes nothing else. The
render is instantaneous at the tick's pose (a real OS1 sweeps its columns over the 100 ms), and
the detector's own time isn't modelled (its cones reach the driver 2 ms after the scan's stamp).

## The yaw rate request (#445)

On the hub motor car the stack's path follower can ask the Pi's torque vectoring
(`ksu_daq_control --controller qp|yaw`) for a yaw rate: its plan's, where the car is. The
follower still steers; the hub motors' yaw moment helps the car turn as the line does. It is a
request over the stack's transport, not a command on CAN: the controller lives on the Pi, the
VCU only supervises, and the VCU's `pi_supervisor` bounds every motor's torque and their sum
whatever the request (`firmware/vcu/docs/pi-supervisor.md`).

```mermaid
sequenceDiagram
    participant S as ksu_autonomy_driver (PlanFollower)
    participant C as ksu_daq_control (qp or yaw)
    participant V as VCU (pi_supervisor)
    loop every 10 ms while it drives a plan
        S->>V: CAN dv_drive_command (torque, steer, brake; counter, CRC)
        S->>C: Zenoh control/yaw_request: YawRequest {seq, stamp, active,<br/>the plan's road wheel angle and yaw rate here}
        C->>C: YawRequestGate: stamp at most 100 ms old and 20 ms ahead, seq newer, values in range?<br/>yes: set_yaw_request; active false: clear_yaw_request
        C->>C: target = request's yaw rate + (steer - request's steer) v / L<br/>until 100 ms after its stamp; then the steer's own, v / L x steer
        C->>V: CAN pi_motor_torque_command (each hub motor's torque)
        V->>V: each motor within its limit, the sum within the stack's torque
    end
```

- **The message** (`protocols/autonomy` `control.proto`, `YawRequest`): the header's stamp (the
  stack's clock: the sim's with `--fast`, CLOCK_REALTIME on the car) and seq, `active`, the plan's
  road wheel angle (its steer feedforward with its preview) and its yaw rate scaled to the car's
  speed (the follower's own `yaw_ref`). On `control/yaw_request`, every period the driver drives a
  plan, and once with `active` false when it stops (done, or the VCU no longer lets it drive).
- **The checks** (`ksu_daq/control/yaw_request.hpp`, `YawRequestGate`), standing in for CAN's
  counter and CRC: stale if its stamp is more than 100 ms before the controller's clock; clock skew
  if it is more than 20 ms ahead of it (counted apart, `yaw_requests_clock_skew` in the summary, and
  a warning at most every 5 s); out of order if its seq isn't newer than the last taken (unless its
  stamp is well past it: a stack that restarted); out of range if not a number, a road wheel angle
  past 0.6 rad or a yaw rate past 3 rad/s. A rejected request leaves the last one taken, which
  `HubTorqueController` holds until 100 ms after its stamp, so no request older than 100 ms is ever
  aimed for. **The fallback:** with no fresh request the target is the controller's own,
  from the steer (`dv_drive_command`'s) and speed, as without `--yaw-request`.
- **The clocks must be synced** where the stack and the controller run on different computers (the
  stack on the Orin, the controller on the Pi): the freshness check compares the stack's stamp with
  the Pi's CLOCK_REALTIME, so the two need PTP (planned for the board), well inside the 20 ms
  allowed ahead. Unsynced, requests are rejected as clock skew (or as stale, if the Orin is behind)
  and torque vectoring stays on its own target: safe, but the request does nothing. In the sim both
  read the sim's clock.
- **Off by default:** `ksu_daq_control --yaw-request`, `big-sim --controller qp --yaw-request`.
  The controller joins the stack's transport for it (with `--fast` it is on it already).
- **Not deterministic in lockstep:** the request is a Zenoh sample, not ordered with the clock's
  ticks, so which tick a request arrives on can differ run to run (as the perception faults). The
  runs with it are not in `sim/determinism.sh`.

## Endurance (#538)

`big-sim --fast --mission endurance --check`: the stack drives the endurance plan (trackdrive's line,
ac18's smoothed centreline, at the speeds the pack's energy allows: `kmslap export-endurance`, #575)
for about 22 km, pacing itself from the BMS, and the run is scored for the energy and the pack as well
as the laps. The rules have no driverless endurance (the DV
supplement's dynamic events are acceleration, skidpad, autocross and, later, trackdrive), so this is
FSAE 2027's D.12 and D.13 on the driverless car:

- **The distance (D.12.2.1):** about 22 km: 19 laps of ac18 (1177 m), 22.4 km. ac18 is an endurance
  course, not a DV one (its tightest turn, smoothed, is 4.2 m, short of DD.4.4.1's 4.5). The plan's
  average, about 53 km/h, is inside D.12.2.2's 48-57.
- **The mission switch:** trackdrive. The VCU knows nothing of endurance: same mission, more laps, its
  own plan and pace, the stack stopping itself 15 m past the line after the last.
- **The driver change (D.12.1.3, D.12.8): ignored.** There is no driver to change, and nothing a team
  could do in it (D.12.7.2) applies. The run is one stint with no 3 minute stop. That is the harder
  case for the pack (no rest to cool in; kmslap's driver-change stop cools it) and changes no time:
  the driver change lap is deleted from the time anyway (D.12.8.3).
- **The pack:** the BMS sim's (every cell's SOC and temperature, I^2 R heating against a lumped
  cooling to 25 C ambient, with cell-to-cell spread in capacity, resistance and cooling), starting
  full (D.13.2.2) at 25 C. The plant reads what the BMS says on CAN, as the car would: the SOC (0x6B3,
  0.5 %), every cell sensor (`bms_cell_temps`, 0.5 C) and the lowest cell (0x6B2).
- **Scored** (`software/daq` `ksu_daq/sim/endurance_score.hpp`, beside `dv_score.hpp`'s laps, time,
  cones and stop): the energy as the Energy Meter integrates it (EV.3.2.6: the pack's voltage times its
  current), net and each lap's; peak power and the Energy Meter's violations (EV.3.4.1: over 80 kW for
  100 ms, or in the 500 ms average; 60 s each, EV.3.5.2); the corrected time (D.12.13.1: 2 s a cone);
  energy per 100 km against efficiency's ceiling (D.13.4.5, 30.8 kWh / 100 km: over it, no efficiency
  points; reported, not failed). It **fails** if a cell reaches the lower of its datasheet's continuous
  discharge maximum and 60 C (EV.8.5.2; 45 C on the COSMX 95B0D0HD, whose intermittent figure is 70 C:
  the conservative reading), a cell falls under its datasheet minimum (EV.8.4.2, 3.0 V), the pack
  runs flat, or the car doesn't finish its laps (trackdrive's rules: a car standing short of them
  ends the run).
- **Regen (#557):** the stack brakes regen first on the hub motors (`dv_regen_command`), the VCU
  bounds it, the hydraulics take the rest (`firmware/vcu/docs/regen.md`, "Driverless"). The plant's
  hub motors generate through the F-MOT's loss map (kmslap `HubMotor.efficiency`, from DTI's iron and
  copper losses) and the inverter; the BMS sim's cells charge (coulombic 0.99, the voltage up by I R,
  I^2 R heat) and its CCL (0x1806E5F4) is the cells' continuous charge rating held to keep the
  highest cell under its maximum voltage. 0x6B1's Pack_Current is the Orion's sign, + discharging.
  The scorer's energy is the Energy Meter's signed integral, so net: D.13.4.2 gives regen full
  credit; each lap's regen is reported apart. rwd_emrax (#580): the EMRAX regenerates at the rear
  alone, the stack asking it for (s - (1 - b)) / b of the brake (b the hydraulic bias 0.65, s the
  rear's ideal share at the deceleration less 0.05: 0.15 of the brake at 0, none from 0.587 g) in
  `dv_regen_command`'s two rear slots, the VCU bounding it as the hub cars' and against the
  hydraulics it has and VectorNav's deceleration (`firmware/vcu/docs/regen.md`, "rwd_emrax"),
  the hydraulics the rest; the plant's
  EMRAX generates through its datasheet efficiency map and the 0.97 inverter estimate.
- **Not modelled:** the motors' and inverters' temperatures and derating (neither the plant nor the
  VCU has them).
- **The pacing (#575): the stack's, the VCU's bounds unchanged.** The pack is big enough if the car
  paces itself; driven at trackdrive's speeds both cars run it flat (15 and 16 laps of 19, #538). The
  plan: `kmslap export-endurance -d VEHICLE` (`plans/ac18_endurance_VEHICLE`) keeps trackdrive's line
  and solves its speeds for the least lap time within a per-lap energy budget
  (`models/mintime.solve_on_line`: mintime's energy budget on a fixed line, convex in v^2, Ipopt). The
  budget is the pack's usable energy over the laps: from full down to 15 % SOC (10 % over where the
  cells' 3.0 V floor, EV.8.4.2, leaves the pack nothing: the OCV curve's 5.0 %), 144 x 13 Ah over the
  COSMX OCV curve the BMS sim's cells have, 5.97 kWh at open circuit, less the cells' I^2 R (2.0 % on
  kmslap's car), 5.85 kWh at the terminals, 0.308 kWh a lap. 15 % and not 10 %: down to it the plan
  costs kmslap's car no lap time, so the scores (below) take the energy. The optimizer spends it where it
  buys time: it lifts and coasts into the braking zones, where the brakes would throw the energy away
  (with regen, #557, the hub car's OCP counts what braking gives back). kmslap drives two laps of the
  plan (regen first on the hub car, as the stack brakes) to scale the OCP's simple energy model to its
  car, and solves again. On the car (and the big sim) the stack's pacer (`software/autonomy`
  `pacer.hpp`) closes the rest: from the BMS's pack voltage x current (0x6B1, + discharging: regen's
  charge counts back) and its SOC (0x6B3), each quarter of a lap's planned energy it compares what is
  left with the laps left and trims a pace factor on the plan's speeds (never past trackdrive's,
  `v_max`): energy a lap ~ pace^2, half the way to what the budget asks each time, at most 0.04 a step,
  within 0.85-1.15. The integral is drawn a tenth of the way to the SOC's figure each update and set to
  it after a gap in the current, so the target is the SOC at the finish; what the laps don't need is
  spent on the way, the last lap included. Its state goes on `control/pacer` (`PacerStatus`) and the
  stack's log. The VCU knows nothing of it: it bounds the torque and the regen as for any plan (#543).
- **The prediction:** `kmslap endurance-trackdrive -d VEHICLE` drives trackdrive's plan in kmslap's
  double-track model (`trackdrive_endurance`: the same line and speeds, one stint, the load split,
  regen first on the hub motors as the stack and VCU do, `RegenPolicy(blend="first")`, #557; `--no-regen`
  for #538's hydraulics only; the lumped pack with no cell spread); `kmslap export-endurance -d VEHICLE
  --predict` drives the endurance plan the same way, open loop (no pacer).

```mermaid
flowchart LR
    plan["kmslap export-endurance<br/>trackdrive's line, speeds within<br/>the pack's energy / 19 laps"] --> stack
    pacer["the pacer (pacer.hpp)<br/>energy spent vs left, each quarter lap:<br/>pace 0.85-1.15 on the plan's speeds"] -- "pace" --> stack
    stack["ksu_autonomy_driver<br/>the endurance plan, 19 laps"] -- "dv_drive_command<br/>(torque >= 0, brake bar)<br/>dv_regen_command (regen first)" --> vcu[VCU]
    vcu -- "vcu_motor_torque_commands<br/>(the regen given)" --> stack
    bms -- "0x1806E5F4<br/>CCL, max pack V" --> vcu
    bms -. "0x6B1 V x I, 0x6B3 SOC" .-> pacer
    pacer -- "control/pacer<br/>(PacerStatus)" --> rec[recording, Foxglove]
    vcu -- "inverter commands" --> plant["ksu_daq_plant<br/>(the car)"]
    plant -- "the inverters' DC current" --> bms["ksu_daq_bms_sim<br/>(every cell: SOC, heat)"]
    bms -- "0x6B1 pack V, I<br/>0x6B2 lowest cell<br/>0x6B3 SOC<br/>bms_cell_temps" --> plant
    plant --> dv["dv_score.hpp<br/>laps, time, cones, stop"]
    plant -- "V x I each ms,<br/>each lap's end,<br/>the BMS's cells" --> en["endurance_score.hpp<br/>kWh net and regen, 80 kW, SOC,<br/>hottest cell, lowest cell"]
    dv --> verdict["PASS: endurance,<br/>or FAIL and why"]
    en --> verdict
```

## Steps

0. **A spike.** Check that Gazebo (gz Harmonic) runs from Nix. It isn't in nixpkgs;
   `nix-ros-overlay` packages it as the ROS jazzy vendor packages (`gz-sim-vendor` and
   the rest). It needs to render a camera image and a LiDAR scan of a track's cones
   headless, with EGL, on a laptop. If Nix can't run it, Gazebo runs from OSRF's own
   packages in a container and reaches the sim over Zenoh's `tcp/`; the stack never knows which.
1. **The stack's skeleton** (`software/autonomy`, C++ like `software/daq`): the Zenoh
   transport, the protos, MCAP logging and replay, building for x86, the Pi and the Orin.
   Check: unit tests, and a smoke test where a replay round-trips.
2. **The Driverless System, with perfect knowledge.**
   - The CAN messages above; the VCU's Driverless System Status and missions; the stub
     actuators and the remote stop in the plant.
   - The DV tracks, generated: acceleration and skidpad from the rules' layouts, and
     autocross courses in blue and yellow (ac18's edges, and generated 200-500 m courses
     within DD.4.4.1).
   - Autodrive's path follower moves out of the plant into the stack, fed the true pose
     and the known track, commanding over CAN.
   - Checks: `big-sim --mission NAME` takes each mission (the EBS test, acceleration,
     skidpad, autocross) from start to Finished, and each injected fault to Emergency, on
     a laptop. In CI: the status machine's unit tests, and a smoke test that the sim
     reaches Ready, then Driving.
3. **A cone sensor, and the stack's own state.**
   - The plant reports the cones in view, the way perception would: the field of view,
     range, colour, noise, missed cones, stray ones. It's a filter over the track's cone
     list, not a renderer.
   - The stack estimates its own state from the VectorNav and the wheel speeds, maps the
     cones, and plans as it goes. No true pose and no known track. Existing libraries
     do the estimation and mapping (an EKF, a factor graph like GTSAM) before any of ours.
   - Check, on a laptop: autocross on generated tracks, scored as the event: the time,
     cones, off course, the stop. Plus the other missions.
4. **Rendered sensors, in Gazebo.**
   - Gazebo, posed from the plant every step, with the world generated from the track,
     renders the ZED 2i pair and the OS1 (its `gpu_lidar`), bridged to Zenoh.
   - The lockstep clock, if the laptop can't render in real time.
   - LiDAR cones: ground removal and clustering with PCL, not our own. (The OS1, done
     2026-12-26, #555: Progress below. The ZED 2i is a later task.)
   - Camera cones: an FSOCO-trained detector, ONNX on the CPU in the sim, TensorRT on
     the Orin.
   - Check, on a laptop: the step 3 missions on rendered sensors, cone recall against
     ground truth, and how long each stage takes on the Pi (fed from recordings).
5. **The virtualized stack.** The stack runs in the `virtual` NixOS host (QEMU), from the
   same module as `orin-nx` and `pi5`, so the sim runs what the car deploys. The sensors
   reach it over TCP. CAN into the VM needs a way through (cannelloni, or the vm-test's
   in-VM vcan).
6. **The car.** The actuators, the remote stop, the DSMS, the status lights and the
   sensors and their mounts, on the bench, then the car. Steps 2-5 fix the interfaces the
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

## Progress

### 2026-11-30: step 1's skeleton, step 0 on the laptop

- `software/autonomy`: the ZeroMQ transport (`[topic, type, bytes]`), MCAP recording and
  replay, the stack (a heartbeat so far). The messages are in `protocols/autonomy`. 10 unit
  tests and a 5 s smoke test (record, replay, record again, the same messages, decoded),
  passing on x86 and on aarch64 (under QEMU). CI: `_autonomy.yml`, x86 and a native arm
  runner, plus clang-format and `buf lint`.
- Gazebo from `nix-ros-overlay` (jazzy's `gz-sim-vendor`, gz sim 8.15): **step 0 done on
  the laptop.** `nix run ./sim/gazebo#spike` renders a world of cones headless with EGL:
  the camera's frames show the blue and yellow cones, the LiDAR sends 1024 x 64 scans. The
  GLX path (on the display) works too. What it took:
  - Gazebo's own mesa, not the system's: the NixOS system's driver is built against glibc
    2.44, Gazebo's closure is on 2.42, so the driver wouldn't load (no GLX config, no EGL,
    a crash making the render window). `sim/gazebo/gz.nix` sets it, as nixGL would.
  - `LD_LIBRARY_PATH` for gz-transport's `gz topic` helper, which has no RUNPATH.
  - It builds from source the first time (about 30 min): ros.cachix.org didn't have it.
  Not tried yet: WSL on the desktop, and an NVIDIA GPU.

### 2026-12-01: step 2, the Driverless System Status

- `firmware/vcu/include/driverless.hpp`: the Driverless System Status (DO.1.1.1's
  flowchart) and the VCU's half of a run. It closes the DV relay once the brakes hold
  pressure, and takes Go only after 5 s in Ready. It hands the actuators to the stack
  only in Driving, and ends the inspection mission at 26 s (since #543 the stack's to end; the
  VCU keeps a 29.5 s backstop). A mission is finished at a
  standstill (by opening the relay, so the EBS activating is Finished). It also drives
  the status lights and the alert sound.
- Every fault opens the relay and ends in Emergency, with the reason kept for
  `dv_status`: the remote stop, the stack going quiet, the DSB, the steering, the DSMS or
  mission switch moving, the brakes letting go, or the EBS activating on its own.
  Emergency holds until the EBS is released, and the relay closes once per DSMS cycle.
- The state machine is plain inputs and outputs, tested against a small bench (the
  circuit, the EBS, the DSB, the TS), each test citing its rule.
- On CAN: `dv_drive_command` (0x12, from the stack, CRC and counter, 50 ms stale) and
  `vcu_dv_status` (0xCF), on the DAQ bus.
- In the VCU: it steps the state machine every pass, before the torque. In Driving, the
  stack's torque replaces the pedal (held to the drivetrain's most), with the same brake
  rule, traction control, Pi ceiling and limits after it. With the DSMS on, the pedal
  makes no torque. The hardware not on CAN yet comes in through `VCU::dv_hardware`. Test
  cases run missions through the whole firmware over CAN.
- Diagrams: `firmware/vcu/docs/driverless.md` (mermaid, kept up to date as this goes).
- The stub actuators and remote stop, in the plant (`software/daq`
  `ksu_daq/sim/dv_hardware.hpp`, unit tested):
  - The hardware: the steering, the DSB, the EBS with its startup check, the remote stop,
    and the DSMS and mission switch, with faults as flags.
  - How they reach the VCU: `vcu_dv_actuators` (0xD0, inverter bus) carries its commands,
    and two sim-only frames on `vcan_sim` carry the rest: the hardware's state in, the
    VCU's pins out.
  - The run: `big-sim --mission NAME [--go-after S] [--stop-at S]`. Checked by hand: a run
    reaches Ready, and Stop opens the circuit and the EBS activates at once. Nothing waits
    to decide; what takes time is the pressure building, held to DT.3.2's 200 ms.
- The stack's first driver, `ksu_autonomy_driver` (`software/autonomy`, on the DAQ bus):
  - What it drives with: autodrive's path follower on the lap plan, and the pose from the
    VectorNav, which the plant sends exactly. It's built from daq's own sources, not a copy.
  - What it does: it drives while `vcu_dv_status` says it may, then says the mission's
    finished.
  - Run by hand, `big-sim --mission autocross`: Go, a standing lap of ac18 in about 66 s
    within 0.2 m of the line, then the VCU's brakes to a standstill, the EBS, Finished.
  - What it took: the stub steering at 180 deg/s at the wheels. At 60 deg/s, with the CAN
    round trip, the follower oscillated lock to lock and slalomed down the track.
- The DV tracks, in kmslap (`analysis/kmslap/events/dv_tracks.py`, `kmslap export-dv`):
  - Acceleration and skidpad to the FSAE Rules 2024's D.9.1 and D.10 (the 2026 main rules
    weren't to hand; the DV supplement points at them), with the DV supplement's
    staging, stops and 17 inner skidpad cones.
  - Autocross courses generated per seed within DD.4.4.1: random harmonics of the radius
    round a centre, scaled as small as the 9 m turning diameter and 200-500 m allow, so
    they have hairpins and chicanes but no cusps.
  - Cones coloured by DD.1.1. Each track's line runs from where the car is staged to past
    its stop zone. Eleven tests, one per rule.
  - Plans: not minimum-time (the solvers want a loop). The speed profile from the car's
    grip, from a standstill to a stop inside the stop zone, with kinematic feedforward.
  - The follower takes open lines, and the driver ends a DV event once past the finish
    and stopped. `big-sim --mission` picks the event's track.
  - Run by hand: acceleration stops 37 m past the finish (75 allowed); skidpad runs right,
    right, left, left at about 10 m/s and stops 12 m past the line (25 allowed); autocross
    laps a generated course in about 35 s within 0.35 m of the line. Each ends Finished.
- Not done: the EBS test and inspection missions' own runs (they borrow the acceleration
  track for now), and spare cones near the track (DD.1.2.1).

### 2026-12-21: the missions scored

- `big-sim --mission NAME --check`: the plant scores the run as the officials would
  (`software/daq` `ksu_daq/sim/dv_score.hpp`, from the plant's truth and `vcu_dv_status`):
  Ready within the minute (DD.3.1.5), the time between the lines (skidpad: four laps, 2 and
  4 timed), cones down or out, off course (all four wheels out, DD.2.1.2), the stop inside
  the zone and Finished within 30 s of it (DD.2.1.3). It stops when the run's over and exits
  0 if it passed. The scorer's tests drive the exported tracks and break each rule.
- Skidpad's lanes ran in to 6 m from the centre line, across the circles: they now end
  where the outer circles meet them (kmslap, with a test that every cone is half a lane
  off the line).
- Run by hand: acceleration passes (4.45 s, stopped 36.5 m past the finish); autocross
  passes (dv_autocross_1, 31.5 s, no cones). **Skidpad fails on 2 cones:** at the
  crossover from the right circle to the left (lap 2 to 3) the plan's curvature flips at
  once, the car, still yawing right, runs 0.63 m wide of the left circle and clips the
  throat where the exit lane meets the outer cones. The laps are 5.8 s, the stop 11.7 m.
- Skidpad clean (tq #9): three things put the car wide at the crossover.
  - The line flipped from right lock to left at once. It now blends the two circles over
    10 m: exact circles outside that, the crossing at the origin, at most about 106 deg/s
    of steering at the wheels (the stub actuator does 180).
  - The DV plans' body slip was kinematic, lr k: 5.1 deg on the skidpad where the car
    holds 1.5. The follower aimed inward of where the car points and sat 0.1-0.35 m
    outside the line, its integral carrying the wrong sign into the left circle. The plans
    now take the steady-state single-track car on its tires (kmslap
    `steady_state_feedforward`). The steer barely changes: this car is near neutral.
  - Their steer looks 0.1 s ahead (`steer_preview`, which daq's follower now honours) for
    the stack's steering lag.
  - Now: within 0.05 m of the line on both circles, about 0.1 m through the crossover,
    0.43 m from the nearest cone, timed laps 5.76 s. Acceleration, the three autocross
    courses and autodrive's ac18 lap (59.47 s) still pass.

### 2026-12-21: step 2's checks, in parallel

Worked as a wave of agents on tq tasks, merged one at a time and run again together.

- CI: `big-sim --mission acceleration --smoke`, Ready then Driving in about 7 s (#13).
- Every mission scored with `--check` (#10, #11):
  - The EBS test on its own track: 40 km/h at 17 m, Stop pressed at 20 m, stopped 4.5 m
    after it (8.5 allowed). It ends in Emergency: a remote stop opening the shutdown circuit
    is Emergency, not Finished (DO.1.1).
  - Inspection on stands: the steering swept +-25 deg (the stack's `--inspection`), the rear
    wheels near 30 rpm, the body still, Finished 26 s after Go. The sweep and wheel-speed
    limits are ours; the rules give no figures.
- `--fault NAME` (#12): each of the eight faults (remote stop, stack silent, DSB, steering,
  DSMS off, mission changed, brake released, EBS triggered) ends in Emergency with its
  reason in 10-60 ms, the EBS braking within 10 ms (DT.3.2: 200 ms).
- Spare cones beside every DV track with a course (DD.1.2.1), never scored (#14).
- Step 3 started (#16 split into #50-#53): the plant's cone sensors, a ZED 2i and an OS1 as a
  filter over the track (`software/daq/sensors/cone_sensors.toml`), publishing ConeArray on
  the stack's transport (#50). Nothing subscribes yet; state estimation is #51.
- Not merged yet: the VCU's DV start sequence (#15). A review found ways to stay or get
  back to ready-to-drive without a fresh Go (a TS loss while Driving; the DSMS or mission
  switched off during the buzzer); being fixed, then reviewed again.
- Run together on the merged branch: the smoke test, acceleration, skidpad, autocross, EBS
  test and inspection `--check`, two faults, and autodrive's ac18 lap (58-61 s): all pass.
- Next (on tq): #15, then #51-#53 (the stack's own state, a map, autocross on it).
- Step 3, the map and the plan (#52): `ksu_autonomy_driver --map` maps the plant's cone reports
  (`ConeMapper`: gated association, a Kalman landmark per cone, colour votes, a cone after 3 scans)
  and plans the line down the middle of the blue and yellow gates as it goes (`Planner`: smoothed
  middles, speed from curvature, the start line of large orange cones, the finish and the stop),
  driven by the same path follower on the stack's own estimate. `big-sim --mission autocross --map`.
  Stray markings are not a cone type of their own; they are obstacles (decided 2026-12-23).
  Diagram: `software/autonomy/README.md`. Scoring autocross on this is #53.

### 2026-12-25: step 3, autocross on the stack's own estimate (#53, after #425)

- `big-sim --private --mission autocross --map --check --track dv_autocross_N`, N = 1-3, each
  with and without `--sensor-noise`: all six pass (time, 0 cones, stopped 17-18 m past the finish,
  Finished 0.2 s after the stop):

  | track | exact sensors | `--sensor-noise` |
  |---|---|---|
  | dv_autocross_1 | 43.45 s | 43.57 s |
  | dv_autocross_2 | 39.67 s | 39.85 s |
  | dv_autocross_3 | 35.90 s | 35.81 s |

- Nothing failed, so the scoring needed no fix. #425's gaps in the `MappedDriver` (found in #52's
  review) are closed first, each with a unit test (`mapping_test.cpp`, `mapped_driver_test.cpp`):
  no large orange line mapped (the staging pose is the line after 30 m, so the lap still ends and
  the mission is reported finished, DD.2.1.3); a car staged on or past the line (it counts as
  crossed); the start line refined until crossed; one side's cones missing (the line goes on by
  the other side's at the track's width) and both (a 2 m/s creep for up to 20 m, then a stop);
  scans drained before the estimate is ready. The plan follower's nearest-point window (200) is
  in software/daq and was left. Flow diagram unchanged (`software/autonomy/README.md`).

### 2026-12-25: strays as obstacles, the planner's gaps (#423, #426)

- Gates are checked: at least the rules' track width (DD.4.4.1, 3 m less 0.3 m for the map's
  error), within 30% of the last gate's width, the way through within 45 deg of the walk's. A stray
  read as blue or yellow makes no gate. Cones the walk doesn't go through are obstacles: the line keeps
  1 m from them (`clearance_m`). Off-course strays change nothing.
- #425's review gaps closed, each with a unit test (`mapping_test.cpp`): the virtual start line is
  across the first gate by the staging pose (off the middle or yawed works) and a real orange line
  confirmed later takes over; the creep budget resets on any real progress of the line's end (1 m);
  the creep follows the line's end curvature and stops 1 m short of a mapped cone; one-side
  extrapolation offsets along the chain's local normal, one side at a time; an orange pair must lie
  across the track the gates make (a stray pair nearer than the real line is passed over).
  Also fixed: a single gate left 1 m ahead with the rest a gap gave an empty line.
- `big-sim --private --mission autocross --map --check`, all six pass, 0 cones:

  | track | exact sensors | `--sensor-noise` |
  |---|---|---|
  | dv_autocross_1 | 43.58 s | 43.62 s |
  | dv_autocross_2 | 39.92 s | 40.25 s |
  | dv_autocross_3 | 36.11 s | 36.34 s |

  Stopped 17.3 m past the finish, Finished 0.2 s after. Flow diagram unchanged except the
  planner node's label (`software/autonomy/README.md`).

Review fixes (5288697), six autocross `--map --check` big-sims again, all PASS, 0 cones: dv_autocross_1
43.56 s / 43.55 s (noise), _2 40.04 / 40.13 s, _3 35.86 / 35.88 s (stopped 17.3-18.3 m past the finish).
A track changing width by more than 30% is followed (a gate square across it with two of its width
beside it is taken when none of the old width is there); gate width is the gate's own, not across the
car's yaw; the line's side at a stray is kept and nothing moves at the car; the creep counts only cones
ahead within 0.9 m and a standing creep ends after 15 s; the orange line's on-track test also holds at
the walk's ends.

### 2026-12-25: the sim's clock in lockstep, `big-sim --fast` (#435)

- Design as built: The clock, above. The plant ticks `ksu/<run>/clock` every millisecond of sim
  time with every CAN frame counted so far per bus; the VCU's SIL (through
  `ksu_autonomy_clock_pipe`), the BMS sim, the controller, the logger and the stack's driver each
  drain their sockets to those counts, step, and ack; liveliness tokens let a killed member go at
  once, and a 10 s timeout drops a hung one. The firmware's logic is untouched (`sil_main.cpp`'s
  harness only); without `--fast` every program runs its old wall-clock path.
- Every regression command passes both ways. Real time and `--fast` agree (wall time includes
  about 1.5 s of start-up with `--fast`):

  | run | real time | `--fast` | speed-up | score (`--fast`) |
  |---|---|---|---|---|
  | acceleration `--check` | 20.4 s | 4.2 s | 4.9x | 4.45 s, 0 cones, stopped 36.50 m past |
  | skidpad `--check` | 39.2 s | 7.2 s | 5.5x | 5.75 s (laps 5.79, 5.79, 5.82, 5.71) |
  | autocross `--check` | 46.6 s | 8.3 s | 5.6x | 31.20 s (31.19 real time) |
  | autocross `--map --check` | 60.1 s | 10.7 s | 5.6x | 43.60 s (43.70 real time) |
  | ebs-test `--check` | 13.8 s | 3.2 s | 4.3x | stopped 4.50 m after Stop (5.00 real time) |
  | inspection `--check` | 37.1 s | 6.7 s | 5.5x | Finished 26.30 s after Go |
  | `--fault stack-silent` | 11.8 s | 2.7 s | 4.4x | Emergency 70 ms after (60 real time) |
  | `--laps 1` | 63.5 s | 8.8 s | 7.2x | 59.65 s, 0 cones (59.67 real time) |

- `sim/determinism.sh` runs each twice: every plant line (each event at its sim time, the score)
  the same, for every command above and `--sensor-noise` too. CI (`_sim.yml`) now runs every
  mission scored with `--fast`, the two faults, and the determinism check on the mapped autocross.
- A tick costs about 0.1 ms of wall time, nearly all of it the round trips over Zenoh.
- Left: the course sweep (#441).

### 2026-12-25: the missions on the next-gen 4WD car (#443, #444)

- The car: kmslap's `car/nextgen.py`, estimated bottom-up (analysis/README.md, "The next-gen
  car"): 292.5 kg with the driver, CG 0.292 m, wheelbase 1.550 m, four DTI F-MOT hubs. DTI over
  AMK on kmslap's bench and ac18 lap; the VCU drives DTIs already.
- `nix run .#big-sim` drives `ng_4wd_dti` now (cars.toml's `sim_default`);
  `big-sim-rwd_emrax` is today's car. To run it at all: the plant takes the VCU's four DTI
  commands and answers as a DTI does (ERPM, voltage, DC current), the BMS sim sums the four DC
  currents, the stack gets the vehicle's parameters, and the car computer's controller doesn't
  ask for control on a hub car (its slip controller is the EMRAX's, and its 240 N m would cap
  all four wheels together).
- Allocation: the VCU's `LOAD` split (by axle load, no yaw control; all the firmware has). The
  Pi's torque vectoring (#446, `--controller qp`) comes on top.
- Every regression command passes, `--fast`. Times against rwd_emrax's, and the plant's peak body
  slip and yaw rate (`/plant/state`):

  | run | rwd_emrax | ng_4wd_dti | peak body slip, yaw rate |
  |---|--:|--:|---|
  | acceleration `--check` | 4.45 s | 4.44 s | 0, 0 |
  | skidpad `--check` | 5.76 s | 5.76 s | 2.4 deg, 77 deg/s |
  | autocross `--check` | 31.19 s | 30.68 s | 4.5 deg, 74 deg/s |
  | autocross `--map --check` | 43.5 s | 43.48 s | 4.3 deg, 73 deg/s |
  | `dv_autocross_2 --map --sensor-noise` | 40.1 s | 40.02 s | 6.2 deg, 78 deg/s |
  | `dv_autocross_3 --map --sensor-noise` | 35.9 s | 35.84 s | 4.8 deg, 80 deg/s |
  | ebs-test, inspection, remote-stop, stack-silent | pass | pass | |
  | `--laps 1` (ac18) | 59.67 s | 57.76 s, 0 cones | 14.2 deg, 111 deg/s |

- The DV times barely move: the DV plans (grip 0.7, 6 m/s^2 at most), not the car, set them. No
  spin anywhere; ac18's lap slides to 14 deg of body slip and recovers, the one place the load
  split shows. Faster DV runs want hub-car plans (more acceleration) and the yaw control.
- After merging #446 and #436: the same results, and `--fault perception-lost` /
  `perception-lost-long` pass. `--controller fixed` (the VCU's load split alone) against
  `--controller qp` (#446 on the Pi): acceleration 4.44 / 4.44 s, skidpad 5.76 / 5.76 s, autocross
  30.68 / 30.90 s, ac18 lap 57.76 / 58.24 s, all clean; peak body slip 0 / 0.7, 2.4 / 2.5,
  4.5 / 4.9, 14.2 / 14.6 deg. qp doesn't help on these plans yet. Its yaw-rate error isn't known:
  ksu_daq_control's exit summary doesn't get printed when big-sim stops it.

### 2026-12-25: the course sweep, `nix run .#sweep` (#441)

- `sim/sweep.py` (flake app `sweep`): kmslap generates a course per seed (`export-dv --seed`, within
  DD.4.4.1) into a scratch directory, and each is run with `big-sim --fast --private --mission
  autocross --map --check [--sensor-noise]`, one at a time or `--jobs N` (each `--private` run has its
  own namespace and run name). The plant's score line is parsed into a table (seed, length, time,
  cones, stop distance, pass or fail and the plant's reason), a summary, `sweep.csv` and `sweep.json`.
  big-sim gained `--courses DIR` (tracks and plans from DIR, not the repo's) so nothing is written to
  the repo's data directories.
- First sweep, seeds 100-129 with `--sensor-noise`: 30 of 30 passed. Courses 245-487 m, times 23.9-48.5 s
  (median 40.5 s), 0 cones on every course, stopped 17.0-18.6 m past the finish. About 11 s of wall
  time a course.

### 2026-12-25: supervision, liveliness per node, a live node graph (#436)

- Design as built: Supervision, above. Every node holds `ksu/<run>/@alive/<node>/<zid>`
  (`liveliness.hpp`, shared with the sim's clock members); the driver's `Supervisor` (`--map`)
  holds the car to a 2 m/s creep when perception's tokens go (at once) or its cones stop for
  0.5 s, stops it after 4 s or 30 m, resumes after three messages in a row, and reports on
  `supervisor/status`. The VCU's stack-alive check is untouched: `dv_drive_command` goes out as
  it did in every mode.
- `ksu_autonomy_graph` prints the live graph from the admin space and the tokens (text, `--json`,
  `--watch`); sessions now enable the admin space and `Publisher` declares a publisher per topic.
- Faults, `big-sim --fast --mission autocross --map` (the plant's truth, `PerceptionLossCheck`):
  - `--fault perception-lost` (sensors silent 2.5 s, tokens kept): 11.2 m/s at the cut, creep 0.5 s
    later on the message age, 2.1 m/s at the lowest, nominal again 40 ms after the cones return, no
    Emergency.
  - `--fault perception-lost-long` (sensors dead 10 s, tokens gone): creep 10 ms after the cut, on
    the token; stopped 4.0 s in (13.9 m crept), held, nominal 40 ms after the sensors return and
    driving on.
  - The perception faults are not in the determinism check (CI): a token going is a Zenoh
    liveliness event, not ordered with the clock's ticks, so the long fault's timing isn't
    guaranteed the same each run (the check gave the same lines twice by luck of ordering, not
    design). The mapped autocross scores as before (43.60 s) and stays deterministic.
  - Sessions enable the admin space only when every listen locator is loopback (the car's
    `--listen tcp/0.0.0.0` has it off, and the graph shows nothing of such a session).
- Every regression command passes with `--fast` (acceleration `--smoke`, the five missions
  `--check`, mapped autocross, `remote-stop`, `stack-silent`, `--laps 1`). CI (`_sim.yml`) runs
  both new faults.
- Left: the perception nodes that don't exist yet (step 4) take over the plant's `perception/*`
  tokens; the stack's other stages (mapper, planner) are in the driver's process and have no
  token of their own until they are programs.

### 2026-12-26: fast DV plans for the hub car (#499), the stack's yaw rate request (#445)

- **The plans** (`kmslap export-dv --profile fast`, `big-sim --plans fast`; conservative stays the
  default). From kmslap's grip envelope for ng_4wd_dti (`gg_envelope`: 12.8 m/s^2 accelerating to
  16 m/s and power-limited above, 13.8-15 lateral, 15-17 braking): 0.8 of the tyres' lateral peak
  (12.7 m/s^2, against 11.1), 0.8 of the envelope's acceleration at each speed (10.3, against 6),
  braking 0.7 of the follower's 16 (11.2, against 9.6), the two shared on a friction ellipse. Without
  the ellipse the plain limits slid the car 12.8 deg and put down 12 cones on dv_autocross_1 on the
  VCU's load split alone. The mapping stack's planner takes 15 m/s, 8 lateral, 7 accelerating, 8
  braking from the fast plans (its own: 12, 5.5, 4.5, 6), further inside: its line is laid from a map
  still being built.
- `big-sim --fast`, 0 cones unless said (the fast columns with the plans as re-exported with the
  fixed-point braking, #532; skidpad and given-line autocross re-run, their lateral error not
  re-measured). Time; peak body slip; peak yaw rate; lateral error from the track's middle
  (rms / peak, the plant's truth); qp's yaw rate error (rms / peak):

  | run | fixed, conservative | fixed, fast | qp, conservative | qp, fast |
  |---|---|---|---|---|
  | acceleration | 4.44 s; 0.0 deg | 3.60 s; 0.0 deg | 4.44 s; 0.8 deg | 3.66 s; 0.7 deg |
  | skidpad | 5.76 s; 2.4 deg; 78 deg/s; 0.04/0.11 m | 5.43 s; 5.7; 92 | 5.76 s; 2.5; 74; 0.04/0.09; 0.10/0.87 rad/s | 5.42 s; 3.6; 81; 0.11/0.82 |
  | autocross | 30.68 s; 4.6; 74; 0.11/0.32 | 29.31 s; 6.7; 71 | 30.90 s; 5.0; 83; 0.06/0.16; 0.17/1.05 | 29.61 s; 5.6; 86; 0.18/1.21 |
  | autocross `--map` | 43.48 s; 4.3; 74; 0.14/0.51 | 38.08 s; 3.2; 87; 0.12/0.42 | 43.60 s; 3.4; 87; 0.14/0.50; 0.17/0.76 | 37.98 s; 4.1; 97; 0.12/0.41; 0.27/1.13 |
  | dv_autocross_2 `--map --sensor-noise` | 40.02 s; 6.2; 78; 0.17/0.65 | 34.76 s; 4.4; 88; 0.15/0.60 | 40.08 s; 6.0; 86; 0.17/0.64; 0.19/0.81 | 34.53 s; 3.6; 102; 0.15/0.57; 0.29/1.15 |
  | dv_autocross_3 `--map --sensor-noise` | 35.84 s; 4.8; 80; 0.21/0.62 | 31.04 s; 5.1; 86; 0.17/0.57 | 35.92 s; 4.2; 98; 0.21/0.62; 0.19/0.91 | 31.40 s; 4.1; 116; 0.18/0.57; 0.28/1.19 |
  | `--laps 1` (ac18, not a DV plan) | 57.76 s; 14.2; 111 | | 58.24 s; 14.6; 112 | |

  The mapped runs and acceleration are the same as before either re-export (the mapping stack plans
  its own speeds; acceleration is a straight). The fast plans take 0.3-5.4 s off, given-line
  autocross 1.3-1.4 s, and every run is clean; qp holds the fast plans' slip lower (skidpad 3.6
  against 5.7 deg, autocross 5.6 against 6.7). With 6950dac's plans (braking at the forward pass's
  lateral load): skidpad 5.61 s both, autocross 31.34 s and 1 cone (fixed) / 31.48 s (qp).
- **The yaw rate request** (above), `--controller qp --yaw-request`: every request taken (none stale,
  out of order or out of range). Path following does not measurably improve: lateral error rms within
  0.005 m of qp without it on every run (autocross 0.063 against 0.060, fast 0.078 against 0.074;
  mapped 0.113-0.205 against 0.121-0.206), times within 0.3 s (fast mapped 38.28, 34.69, 31.59 s
  against 37.98, 34.53, 31.40), peak slip mixed (fast skidpad 4.5 against 3.6 deg, fast dv_autocross_2
  5.2 against 3.6). The request's target is the plan's yaw rate plus the steer's away from the plan's
  steer, which is close to what the steer alone gives on a near-neutral car whose follower tracks
  within 0.1-0.2 m: there is little left for it to correct. It stays off by default.
- Review fixes: the yaw request is held until 100 ms after its stamp (not after it was drained),
  stamps more than 20 ms ahead are clock skew, and the fast plans' braking takes the tighter of a
  step's two lateral loads (the ellipse now holds to 1 + 1e-13 per step, entry included). The fast
  plans were re-exported (the table's fast columns). dv_autocross_1 `--plans fast --controller qp
  --yaw-request`: 31.54 s, 0 cones, 6.5 deg, every request taken.
- **Why 6950dac's fast autocross was 1.9-2.0 s slower, and the fix (#532):** the braking pass read a
  point's lateral load at its speed after the forward pass, an upper bound on its final speed. Where
  that bound is at the lateral limit (the long gentle curves, curvature 0.013-0.023 1/m, capped near
  25 m/s) no braking was allowed there, so the speed had to be down before it: the plan was up to
  7.5 m/s lower over 218 m of dv_autocross_1. Now each braking step's near end is solved for at its
  own final speed (`_brake_entry` in kmslap/driving/paths.py: the larger root of the ellipse's
  quadratic in v^2, the far end's share at its final speed too), so the profile is the ellipse's
  fixed point and still holds it to 1 + 1e-9 per step. A constant-radius arc keeps sqrt(a_lat R) and
  a curve into a hairpin brakes on the analytic curve (tests in analysis/tests/test_dv_tracks.py).
  Plan time: dv_autocross_1 31.90 to 29.36 s, dv_autocross_2 30.88 to 28.89, dv_autocross_3 29.43
  to 26.73, dv_skidpad 25.50 to 24.63; acceleration and the EBS test unchanged.
- **Why fixed put down a cone with 6950dac's plans** (cone 33, blue, at s 160 m; clean again with #532's): not the follower over-driving the
  speed. Through the corner before it the car is within 0.7 m/s of the plan (0.4 under at its peak
  slip, off the throttle and
  the brake), but 1.0 m off the line, at 13.3 m/s^2 lateral (the plan's limit is 12.7) and 7.9 deg of
  body slip on the load split alone; qp, at the same speeds, holds 6.3 deg and 0.32 m. With the old
  plan the car came into that corner at a different speed and state (17 m/s, 4.3 m/s over the plan,
  6.7 deg) and missed the cone. The plan's speed at the cone is the same in both (17.7 m/s, then
  9.1 m/s^2 out of the corner). So it is the fast plan's thin lateral margin on the fixed split,
  which the changed approach exposed, rather than the speed profile or the follower's speed control.
  Nothing was tuned. With #532's plans fixed is clean (29.31 s, 6.7 deg against qp's 5.6), but the
  margin on the fixed split is still thinner than qp's.

### 2026-12-26: the 3 s hold after Driving, the 30 s start (#511)

- DD.3.2.3: the VCU holds the car for `DRIVING_HOLD_MS` (3 s) after Driving begins:
  `DriverlessSystem::step` keeps `stack_drives` off (so `hold_brakes` stays on and the stack's
  torque, steering and brake request are not used). The stack plans nothing to do about it: it
  drives only on `stack_drives`, so it waits. The inspection is exempt (the wheels turn on
  stands, the car stays put, DO.1.3.2's 25-30 s from Go is unchanged). Diagrams in
  `firmware/vcu/docs/driverless.md` updated.
- DD.3.2.4: scored, not enforced: a run that has not started 30 s after Go is a DNF. `dv_score`
  (acceleration, skidpad, autocross; the EBS test and the inspection aren't scored on it) fails
  a car that moves under 3 s into Driving, or starts over 30 s after Go (`go_pressed()`, called
  where the plant presses Go), and ends a run that is still standing 30 s after Go.
- Every regression command passes with `--fast --private`: the five missions `--check`, mapped
  autocross, `remote-stop`, `stack-silent`, acceleration `--smoke`.

### 2026-12-26: no manual step in the start (#513)

- DT.1.1.4 (DSMS on: nobody in the car, the DSO may activate the TS, no other manual step):
  the VCU's start was already compliant. In Driverless Mode `try_ts_enabled` returns only the
  accepted Go, so the RTD button and the brake pedal do nothing. A new test starts a run with the
  pedals untouched and the RTD button never pressed (`[DT.1.1.4]`, `test_vcu.cpp`).
- The sim's plant was not: until ready to drive it sent the VCU a held brake pedal, a driver's
  RTD step. A driverless run now sends none. The start sequence's diagrams
  (`firmware/vcu/docs/driverless.md`) are as before: the TS button and Go are the only steps.

### 2026-12-26: trackdrive, ten laps of ac18, scored; the line lost stops the car (#537)

- **Why both cars failed** (`--mission trackdrive`, the default plans and controller): the stack drove
  autodrive's plan, `plans/ac18_VEHICLE` (kmslap's minimum-time racing line at 0.85 grip, up to
  33.6 m/s), not a DV plan. The plant's own driver laps it 10 times clean (59.0-59.7 s, rwd_emrax), on
  the truth with no lag; the stack, through CAN, the stub steering and the VCU, spun at the same
  corners every lap (s ~700 and ~1035 m), on its own estimate and on the raw VectorNav alike
  (`--raw-pose`), so not the estimator. Lap wrap was not it: s wraps and the laps count; only once
  the car is far off does the follower's forward nearest-point window jump (4WD: 546 to 696 m, 85 m
  off). After a spin the follower's LQR, 8-170 m off the line, saturates the steering at full lock and
  its speed PI holds the plan's speed: rwd_emrax circled at 5.5 m/s, ng_4wd_dti at 27.6 m/s until
  the pack was empty. Nothing stopped them: the supervisor ran only with `--map` and only watched
  perception, and the VCU has no track to see it by. A safety gap, closed here (Supervision, "The
  line lost"). The plant refused `--check` (ac18 is an endurance track, not a DV one), and the stack,
  done after its laps, braked at 50 bar from the line's 28 m/s with no stop zone.
- **The fixes:** `kmslap export-trackdrive` (`plans/ac18_trackdrive_VEHICLE`): ac18's centreline as a
  loop at the conservative DV plans' limits (0.7 grip, 6 m/s^2, braking 9.6, steady-state feedforward,
  0.1 s steer preview), a flying lap's speeds over the line, the centreline smoothed first (its kinks,
  R 2.3-2.9 m, are the car's full-lock turn: the 4WD put down a cone at one at 5 m/s), at most 0.58 m
  off it and no turn under 4.2 m. The stack's lap plan stops 15 m past the line after its laps
  (`PlanFollower::set_stop`, `Driver::kStopPastM`). The supervisor's line check on every line. The
  scorer: trackdrive's laps on a closed track (`DvScore::set_laps`, `--mission-laps`, `big-sim
  --mission trackdrive --laps N`), and any run standing in Driving short of the finish ends when
  Finished would have been due (DD.2.1.3 b) instead of running for ever.
- `big-sim --fast --mission trackdrive --check`, 10 laps, 0 cones, stopped 14.5 m past the line,
  Finished 0.22 s after: ng_4wd_dti 803.47 s (laps 79.4-84.0 s), rwd_emrax 821.15 s (81.2-85.8 s),
  2.5-4 min of wall time. CI runs `--laps 2` (165.79 s, 35 s on a laptop). On autodrive's racing plan
  (the old failure, `--courses`) the supervisor stops each car at its first spin: rwd_emrax 52 s in,
  82 deg from the line; ng_4wd_dti 35 s in, 3.5 m off it, stopped from 10.8 m/s; each run ends a DNF.
- The regression (`--fast`, ng_4wd_dti) is unchanged: acceleration 4.44 s, skidpad 5.76, autocross
  30.68, mapped 43.48 / 40.06 / 35.76, `--laps 1`, ebs-test, inspection, remote-stop, stack-silent,
  perception-lost and -long all pass; `sim/determinism.sh` on the mapped autocross agrees; the line
  check never tripped on them.
- Left (#539, done below): the stack, having stopped the car for a lost line, couldn't ask the VCU
  for Emergency (`dv_drive_command` had no abort): the car stood in Driving, braked by the DSB.
- Accepted as is: the last lap is slower (80.1 against 79.4 s on the 4WD), the stop's braking
  starting before the line (6 m/s^2 to 15 m past it).
- Review fixes: with `--map` the line check judges the mapped cones' corridor, not the re-laid line
  (Supervision, "The line lost"); an excursion is forgotten on a step not checked, and a pose that
  isn't a number holds the state; stopped for a lost line the steering ramps to straight; the
  follower's place jumping further than the car could go is the line lost; the scorer's standing
  rule starts only once the car has moved; export-trackdrive refuses a line under R_MIN (4.0 m: the
  car's 3.1 m full lock with margin; ac18's edges allow 4.2, short of DD.4.4.1's 4.5). The same
  results again: trackdrive 803.47 / 821.15 s, mapped 43.48 / 40.06 / 35.76 s, skidpad 5.76 s,
  perception-lost and -long, determinism; the racing plan still stops at its first spin.

### 2026-12-26: the stack ends the run, the VCU goes to Emergency (#539)

- **On CAN:** `dv_abort` (bit 41) and `dv_abort_reason` (42-45: off course, perception lost, stack
  fault; 4-15 reserved) in `dv_drive_command`, inside its CRC and counter; `vcu_dv_reason` 10 stack
  abort, `vcu_dv_abort_reason` (19-22) and `vcu_dv_abort_held` (23) in `vcu_dv_status`. The logger's
  field numbers stay: signals added later take theirs from the spec (`proto: N`, past the others).
- **The VCU** (`driverless.cpp`): the abort, read from any fresh good frame, opens the relay in any
  state with it closed (Off before Ready, Ready, Driving, then "finishing", #543's Finished asked for): Emergency, latched as every
  fault is; the relay won't close while the stack aborts; after Finished it changes nothing. Tests in
  `test_driverless` (mid-run, in Ready and before, finishing, repeated, after Finished, a corrupt
  frame, a reason without the bit, through the firmware over CAN).
- **The stack** (`supervisor.hpp`): the line lost, perception lost 20 s without a break while Driving, or no pose for 1 s while
  the VCU lets it drive end the run, latched; every frame carries the abort, and the brakes stay asked
  for. `SupervisorStatus.abort`.
- **The sim:** `--fault off-course` (the stub steering runs to full lock silently): on autocross, the
  line lost 1.9 s after, Emergency for the stack's abort, the EBS 10 ms after (CI). The scorer calls
  an Emergency for the stack's abort a DNF with its reason. On autodrive's racing plan (`--courses`
  with it as the trackdrive plan) each car now ends in Emergency at its first spin: ng_4wd_dti 35 s
  in, 3.5 m off the line; rwd_emrax 52 s in, 82 deg from it ("the VCU confirms Emergency" 30 ms after
  the abort).
- Unchanged (`--fast`): trackdrive 10 laps on both cars (803.47 s, 821.15 s), autocross 30.68 s,
  acceleration 4.44 s, remote-stop, stack-silent, perception-lost and -long; `sim/determinism.sh`
  on the mapped autocross agrees.
- Merged with #511's 3 s hold (DD.3.2.3): the abort during the hold opens the relay like any
  fault (test_driverless; big-sim `--fault off-course@SEC` in the hold).

### 2026-12-26: endurance, about 22 km on trackdrive's plan, the energy and the pack scored (#538)

- Design as built: Endurance, above. `big-sim --mission endurance` (trackdrive on the switch, 19 laps of
  ac18, the pack full at 25 C); the plant's `--endurance` scores `endurance_score.hpp` beside `dv_score.hpp`;
  CI runs two laps (165.8 s, 0.82 kWh, PASS). `kmslap endurance-trackdrive` predicts it on the same plan.
- **Neither car finishes: both run the pack flat.** `big-sim --fast --mission endurance --check`, the
  conservative plan, the load split, no regen:

  | | ng_4wd_dti | rwd_emrax |
  |---|--:|--:|
  | laps (of 19) | 15, 17.7 km | 16, 18.9 km |
  | lap times | 83.95, 81.05, then 79.3-80.4 s | 85.86, 82.92, then 81.2-82.1 s; the 16th 83.60 |
  | energy, each lap | 0.413-0.422 kWh | 0.397-0.422 kWh (0.343 the 16th) |
  | energy from the pack | 6.39 kWh (36.1 kWh / 100 km) | 6.38 kWh (33.8 kWh / 100 km) |
  | SOC | 100 to 5.0 % | 100 to 5.0 % |
  | the hottest cell | 39.0 C (limit 45) | 39.0 C |
  | peak power, violations | 79.2 kW, 0 | 79.8 kW, 0 |
  | the end | stood 572 m into lap 16, DNF | stood 249 m into lap 17, DNF |

  Both fail for the energy, not the heat: at 5 % SOC the pack's open-circuit voltage is at the cells'
  3.0 V floor, the plant's pack gives no more, the car stands in Driving and the scorer ends the run
  (DD.2.1.3 b) with a cell at 2.789 V (EV.8.4.2: the BMS sim's weakest cell, whose spread the plant's
  lumped pack limit doesn't see). Both also exceed efficiency's ceiling (30.8 kWh / 100 km, D.13.4.5).
  No fade from heat: the laps get faster over the first five (the pack warming, its resistance falling)
  and hold to 0.1 s until the pack is nearly flat. Nothing was tuned.
- **kmslap's prediction** (`kmslap endurance-trackdrive`, the same line and speeds, the lumped pack):
  ng_4wd_dti 17 laps (20.0 km), 0.381-0.383 kWh a lap, laps 79.9-81.6 s, 6.43 kWh, 35.9 C; rwd_emrax 16
  laps (18.8 km), 0.398-0.424 kWh a lap, laps 81.0-85.6 s, 6.40 kWh, 37.7 C. Both run flat at 5.0 % too.
  rwd_emrax agrees within 0.5 % a lap on energy and 0.1 s on lap time. ng_4wd_dti uses 10 % more a lap
  in big-sim (0.42 against 0.38 kWh) at 0.6 s a lap faster: two laps fewer. Not root-caused; the
  differences between the two are the stack (its own estimate, CAN, the stub steering, the VCU's torque
  path and the DTI command model) against kmslap's follower on the truth. The hottest cell is 1-3 C over
  kmslap's lumped pack: the BMS sim's cell spread (resistance 3.5 %, cooling 10 %) puts one cell above
  the average.
- Left: regen for a driverless car (the stack can't ask for negative torque) and the motors' and
  inverters' temperatures, neither modelled (#557).

### 2026-12-26: the OS1 rendered in the loop, cones from its scans (#555)

`big-sim --private --fast --mission autocross --map --check --sensors rendered-lidar` (ng_4wd_dti,
dv_autocross_1): **PASS, 50.44 s, 0 cones**, stopped 18.29 m past the finish, Finished 0.22 s after.
The stack mapped all 214 cones from its own detections; the plant sent no cones at all.

- **What renders** (sim/gazebo, "The OS1 in the loop"): the track's world from its file
  (`gen_world.py`: every cone as DD.1.1 has it, its stripes as their own meshes with their
  `laser_retro`), and the OS1-128 (128 x 1024, 45 degrees, 10 Hz, 0.5-90 m, 1 cm noise) as a
  `gpu_lidar` on the nose where analysis/kmslap/chassis puts it. Gazebo does no physics: the
  `ksu::PosePipe` plugin puts the car where the plant's true pose says before each scan.
- **How it's synced:** "Rendered sensors on the clock", above. Gazebo's scans and the detector's
  cones are counted on the sim's clock like CAN frames, so the run is the same run however slow the
  render.
- **The detector** (`ksu_autonomy_lidar_cones`, `lidar_cones.hpp`): crop to 25 m, PCL's RANSAC
  plane (within 10 degrees of level, 3 cm) for the ground, Euclidean clusters (0.2 m), a cone's
  size (at most 0.5 m wide, 0.08-0.6 m tall), the axis 5 cm behind the returns' centroid, and the
  colour from the stripes: the returns at the stripe's height against those above and below, a
  white stripe (blue or orange; the body's brightness tells which), a black one (yellow), taller
  than 0.4 m large orange. Without the stripe's band (too few rings), the body's brightness alone at
  confidence 0.4; else the colour is unknown, which the mapper doesn't take (driver.cpp
  `to_colour`): the cone is mapped once it's near enough. The mapper and planner are unchanged.
- **Against the truth** (`tools/cone_recall.py` on the run's 703 scans: every cone on the track,
  hidden or not, from the car's true pose at each scan's stamp):

  | range from the sensor | recall | precision | error mean / RMS | colour right | unknown |
  |---|---|---|---|---|---|
  | 0-5 m | 100.0% | 100.0% | 3 / 5 mm | 99.0% | 0.0% |
  | 5-10 m | 99.5% | 100.0% | 9 / 11 mm | 93.1% | 0.1% |
  | 10-15 m | 92.5% | 100.0% | 15 / 18 mm | 88.3% | 12.9% |
  | 15-20 m | 67.2% | 100.0% | 25 / 29 mm | 97.5% | 5.4% |
  | 20-25 m | 15.3% | 99.0% | 33 / 38 mm | 100.0% | 6.0% |

  With the OS1 236 mm off the ground a cone past 15 m is 1-3 rings tall and the cones in front
  hide more of the row. Gazebo's world is ideal (a flat, featureless ground, a perfect intensity per
  part), so these are an upper bound, not the car's.
- **Wall time per scan on the laptop** (AMD Ryzen 5 7640U, its Radeon 760M through Mesa's radeonsi, EGL
  headless, with other sims running; 703 scans): Gazebo, pose in to points out, mean 29.2 ms (median
  27.7, p95 34.2; the first 649 ms); the detector mean 8.3 ms (p95 11.2): unpack 0.3, crop 0.5, ground
  1.4, clusters 6.0, shape and colour 0.01. The whole run takes 101 s of wall time against 46 s on the
  synthetic cones, so rendering costs about 0.08 s a scan across all the members; both well inside the
  OS1's 100 ms. On the Pi it's still to be measured (from recordings of the points: the recorder
  leaves them out by default, `--exclude`).
- **Deterministic:** `sim/determinism.sh --private --mission autocross --map --check --sensors
  rendered-lidar` runs it twice: every plant line the same.
- **Slower than on the synthetic cones** (43.64 s on the same build): the coloured cones end about 10-15 m
  ahead instead of the synthetic sensor's 25 m, so the line the planner lays is shorter and the car
  brakes for its end more often. More rings (an OS1-128 mounted higher, or pitched down) or the
  camera's colours (the next task) would lengthen it.
- **Not modelled:** the OS1's sweep over the 100 ms (each scan is at one pose), the detector's own
  latency (its cones reach the driver 2 ms after the scan), rain and sunlight.
- **Checks:** `lidar_cones_test` (CI) on two scans Gazebo rendered of dv_autocross_1, saved in
  `tests/data`; `test_gen_world.py` (CI, `.#checks.x86_64-linux.gazebo-world`) on every track's
  world. CI renders nothing: `--sensors rendered-lidar` needs `KSU_GZ_OS1` and runs on a laptop.

### 2026-12-26: the stack decides, the VCU executes (#543)

The user's decision: the stack makes every driving decision, the VCU is a thin safety executor.
What the VCU still decided, and where it went:

- **The inspection's length** (the VCU ended it 26 s into Driving): now the stack's
  `InspectionDriver::kDriveS`; after it the stack stops (no torque, steering straight, 50 bar) and
  asks for Finished. The VCU ends nothing on a timer.
- **Braking to the stop** (the VCU took the brakes, 20 bar, and stopped the stack driving once it
  said it was done): the stack brakes the car itself, as its drivers already did, and asks for
  Finished. Asked for while rolling, nothing changes: the stack still drives, and going silent is
  still a fault (it wasn't while "finishing").
- **Finished**: the stack's request (`dv_mission_finished`, unchanged on CAN, its doc reworded); the
  VCU accepts it only in Driving, the relay closed and no fault that pass, at a standstill that lasts
  (0.2 s under 0.1 m/s): DO.1.1.1's "mission finished and vehicle at standstill".
- **Stayed on the VCU**, whatever the stack says: the watchdog on the stack (DT.3.2: a silent stack
  stops by the EBS), the DV relay and every safety output (DT.4, DO.2.3), Ready's conditions
  (DO.1.1.1, DT.3.1.3), Go only from the remote stop after 5 s (DD.3.2.2), the 3 s hold (DD.3.2.3),
  steering only when ready to drive (DT.2.2.2), the remote stop (DT.3.3), the DSMS (DT.1.1), the
  mission switch (DO.1.2.1), the TS lost, the torque and steering bounds, the lights and the sound
  (DO.1.1.3, DT.1.4.2).
- Tests: `test_driverless` (inspection runs on until the stack asks; Finished while rolling: the
  stack drives on, silence is Emergency, a request taken back, a fault the pass it would stand;
  only from Driving; through the firmware: the stack's brakes and steering pass while it asks),
  `driver_test` (the inspection asks after 26 s). The big sim's runs are the regression: every
  mission's Finished now comes from the stack's request at its own stop.
- Run (`--fast`, both cars where named): acceleration 4.44 s, skidpad 5.77 s, autocross 30.68 s,
  mapped 43.64 / 40.00 / 35.79 s, trackdrive 803.43 s (ng_4wd_dti) and 821.28 s (rwd_emrax), each
  Finished 0.22-0.23 s after the stack's stop; ebs-test; inspection Finished 26.03 s after Go on the
  stack's request; remote-stop, stack-silent, off-course (and @1, in the hold), perception-lost and
  -long; `sim/determinism.sh` on the mapped autocross agrees.
- **Review follow-up, the VCU's floors** (the rules' timings and floors stay the VCU's): the
  inspection's backstop (`INSPECTION_END_MS`, 29.5 s after Go: Finished at a standstill, else
  Emergency `inspection overrun`, `vcu_dv_reason` 11; DO.1.3.2), no Finished in the 3 s hold
  (DD.3.2.3), a brake floor of 20 bar once the stack asks for Finished until accepted, and the
  standstill from the motors' speeds while the VectorNav is quiet. A stack that exits right
  after asking for Finished is Emergency (stack silent): conservative, kept. Tests in
  `test_driverless`; the big sim's inspection, ebs-test, autocross and trackdrive `--check` and
  `sim/determinism.sh` unchanged.

### 2026-12-26: the endurance replay's oddities, checked (#569)

- **0x6B1 Pack_Current is filled and right.** Over the whole ng_4wd_dti run the logged frame follows the
  plant's bus current (correlation 0.9991, both 12.309 Ah); it reads 0 only when nothing is drawn (37 % of
  frames, 35 % for the plant). The replay's extractor never read 0x6B1. Every other BMS field the sim
  sends checked the same way: the voltages, SOC (0.5 %), the cell voltages (0.1 mV) and temperatures.
- **The hub torque was the demand, not a cap.** The VCU passes the stack's request through 1:1 (median
  commanded / requested 1.000); the plan's 6 m/s^2 and, at the top, the 80 kW at the pack ask at most
  ~13.4 N m a motor (kmslap's own follower on the same plan: 11.5). The extractor's ×0.492 ÷ √2 is
  the plant's own scaling; its zeros while the pack gives power are the inverters' torque lag after a
  command drops (the plant's `torque_tau`), which a torque rebuilt from the commands doesn't have.
  Fixed: the plant now logs each hub's torque after the lag, the hub and drive power and the drag on
  `/plant/state` (no more rebuilding), and fills the DTIs' `Actual_ACCurrent`, which was 0, so the VCU
  read every hub motor's torque as 0 (its log and traction control's readback; traction control only
  reads a rear-axle motor, which the hub car hasn't, so nothing drove differently).
- **The 4WD's 10 % over kmslap a lap is not a unit or a cap.** Lap 1, ng_4wd_dti: pack 0.420 kWh in
  big-sim against 0.393 in kmslap, at the same efficiency from the pack to the motors (both 1.066),
  so 7 % more work at the motors (0.394 against 0.368 kWh): 0.014 more of it braking (0.223 against
  0.209 kWh; the brakes on 53 % of the time at the wheels against 40 %), the rest drag and the tyres.
  The stack brakes as kmslap's follower does (44 brake applications against 43, the brake asked for
  40 % of the time, never with torque); the difference is the chain the stack drives through (its
  estimate, CAN, the VCU, the DSB's 50 ms, the inverters' lag) at each change between driving and
  braking. Not tuned. The fixes above don't change the energy.
- **The hottest cell in whole degrees is the Orion's frame:** 0x6B2's High_Temperature is 8 bits at
  1 C (the Orion DBC), and the BMS sim rounds to it as the Orion would. Our own cell frame
  (`bms_cell_temps`) carries 0.5 C, and the endurance score reads that. The plant's `pack_temp` (the
  replay's temperature series) is 0x6B2's Average_Temperature, so it moves in whole degrees too.

### 2026-12-27: the driverless car regenerates, regen first; the 4WD finishes endurance (#557)

- **Design as built:** `firmware/vcu/docs/regen.md`, "Driverless". The stack asks each hub motor for
  its regen on `dv_regen_command` (0x13, new; each axle the hydraulic bias's share), the VCU bounds it
  (`Drivetrain::command_regen`: the 5-8 km/h fade, each motor's curve, the BMS's CCL and pack voltage,
  the 585-595 V fade, slip, the rear no more than the bias's share) and reports what it gave on
  `vcu_motor_torque_commands`; the stack's brake pressure is the rest (`regen_blend.hpp`). Never in
  Emergency or the hold, never once the stack aborts: the EBS, remote stop and abort stay hydraulic.
- **The rules (FSAE 2027, `FSAE_Rules_2027_V1.pdf`, and the DV supplement):**
  - Regen is allowed in DV and in endurance. The DV supplement says nothing of regen; its DA.1.1.2
    applies the main rules. DT.3.1: "the Tractive System is not a Brake System", and DT.3.2.1 a: the
    EBS passive and mechanical, so regen is never the DSB or the EBS. EV.3.3.3: none from 0 to 5 km/h.
    EV.3.3.2: 600 V between any two points (a full pack, 604.8 V open circuit, takes none). T.3.2.4's
    regen travel is the pedal's, for the driver.
  - The Energy Meter (EV.3.2.6) integrates its measured voltage times its measured current: signed, so
    net. EV.3.4.1's violations are EV.3.3.1's 80 kW and EV.3.3.2's 600 V; the scorer reads 80 kW as power
    out (regen peaked at 39 kW in either way).
  - Efficiency (D.13.4.2): "full credit is given for energy recovered through regenerative braking":
    the energy used is the net. The scorer's energy was the signed integral already; each lap's regen and
    the peak regen power are now reported beside it.
- **Endurance with regen** (`big-sim --private --fast --mission endurance --check`, once each):

  | | ng_4wd_dti | rwd_emrax |
  |---|--:|--:|
  | laps | **19 of 19, finished** (PASS), 1521.76 s | 16, DNF (pack flat, as #538) |
  | energy, net / lap | 0.412, 0.331, 0.262, then 0.230-0.238 kWh | 0.397-0.422 kWh |
  | regen / lap | 0.003, 0.075, 0.146, then 0.175-0.183 kWh | 0 |
  | net, recovered | 4.743 kWh net, 3.070 kWh recovered (21.1 kWh / 100 km) | 6.384 kWh, 0 (33.8) |
  | SOC at the end | 30.0 % | 5.0 % |
  | the hottest cell | 43.0 C (limit 45) | 39.0 C |
  | peak power out / in | 79.2 kW / 39.0 kW, 0 violations | 79.8 kW / 0 |

  The 4WD now finishes with 30 % left and under efficiency's ceiling (30.8 kWh / 100 km), where without
  regen it ran flat after 15 laps. Regen is nearly nothing for the first lap and a half: the full pack
  is over 585 V, so EV.3.3.2's fade holds it off until the pack drops. The cost is heat: charging adds
  I^2 R, and the hottest cell reaches 43.0 C, 2 C under the limit (39 C without regen, in 15 laps). The
  lap times are as without regen (79.5-80.3 s flying). rwd_emrax is unchanged: its Cascadia never
  regenerates (the firmware's decision, `regen.md`), so the stack sends no regen there.
- **kmslap's prediction** (`kmslap endurance-trackdrive -d CAR`, now regen first by default:
  `RegenPolicy(blend="first")`): ng_4wd_dti 19 laps, finished, 4.346 kWh net (0.213 a lap steady),
  2.814 kWh recovered, SOC 36.5 %, 38.5 C (the lumped pack); rwd_emrax 16 laps, 6.40 kWh, no regen, flat
  at 5 %. big-sim's 4WD uses 9 % more net and recovers 9 % more: the same gap as #538's 10 % without
  regen, which #569 put down to the chain the stack drives through braking more often (more braking to
  recover, and more to make up). Its hottest cell is 4.5 C over kmslap's lumped pack: the BMS sim's cell
  spread on a pack now working both ways.
- **Checks:** `test/4wd_dti/test_dv_regen` (both 4WD envs) and `test_driverless`; `regen_blend_test`;
  `endurance_score_test`; kmslap `tests/test_regen.py`; `bms_sim_check.py` (charging). big-sim `--fast
  --check`: autocross 30.70 s, skidpad 5.77 s, ebs-test, trackdrive 806.54 s, all PASS; faults
  remote-stop, off-course, stack-silent PASS; `sim/determinism.sh --private --mission autocross --check`
  deterministic.
- Left: the motors' and inverters' temperatures and derating (regen adds to both); the DSB's 50 ms lag
  against regen dropping out at 8 km/h (the stack's pressure follows one frame later); a hub motor's own
  DTI DC brake current isn't modelled in the plant (the VCU sets it, the plant ignores it).

### 2026-12-27: endurance paced: an energy-budgeted plan, the stack's pacer, both cars finish (#575)

- Design as built: Endurance, above ("The pacing"). With #557's regen merged (the hub car regenerates
  first on its four motors; rwd_emrax's Cascadia never does).
- **The budget:** full to 15 % SOC (10 % over the cells' 3.0 V floor at 5.0 %), 5.85 kWh at the
  terminals, 0.308 kWh a lap. Chosen on kmslap's predictions of the plan at 8-40 % (hydraulics only,
  both cars finish every one): down to 15 % the lap time doesn't move (ng_4wd_dti 1516-1522 s for 8-15
  %, rwd_emrax 1523-1530 s; the follower, not the plan's top speeds, sets the lap), so at the same time
  the energy is only efficiency points; past it time starts to cost (20 % +0.6 %, 30 % +2 %, 40 % +4 %
  on the 4WD), and whether that buys points depends on the field's best efficiency, which we don't
  have. 15 % is the last margin that costs no time.
- **The scores** (FSAE 2027 D.12.13 and D.13.4; no field, so these runs are it: Tmin the fastest
  finisher, CO2 0.65 kg/kWh, D.13.4.1; laps points pro rata; efficiency's ceiling 20.02 kg CO2 / 100 km,
  D.13.4.5). `big-sim --fast --mission endurance --check`, once each:

  | | ng_4wd_dti, paced, regen | rwd_emrax, paced | ng_4wd_dti, #538 | rwd_emrax, #538 |
  |---|--:|--:|--:|--:|
  | laps | 19 of 19, PASS | 19 of 19, PASS | 15, DNF (flat) | 16, DNF (flat) |
  | time | 1509.18 s (laps 78.7-84.0 s) | 1556.64 s (81.7-84.2 s) | | |
  | energy, net | 4.42 kWh (2.53 back by regen), 0.23 kWh a lap, 19.7 kWh / 100 km | 5.84 kWh, 0.307 a lap, 26.0 kWh / 100 km | 6.39 kWh, 0.42 a lap, 36.1 | 6.38 kWh, 0.40 a lap, 33.8 |
  | SOC at the end | 35.0 % | 15.0 % | 5.0 % | 5.0 % |
  | hottest cell, lowest cell | 40.5 C, 3.398 V | 34.5 C, 3.144 V | 39.0 C, 2.789 V | 39.0 C |
  | the pace | 0.93 (laps 1-2, full pack: no room for regen) to 1.15 | 0.97-1.00 | | |
  | endurance (time + laps) | 250.0 + 25.0 | 225.4 + 25.0 | 0 + 19.7 | 0 + 21.1 |
  | efficiency | 100 | 52.2 | 0 (over the ceiling) | 0 (over the ceiling) |

  rwd_emrax ends on the target to the tenth (15.0 %): its laps cost 0.306-0.308 kWh against the budget's
  0.308, the pace trimmed to 0.97-0.98 from lap 2 (it spends 4 % more than kmslap's car on the same
  speeds) and back to 1.0 as the pack warms. ng_4wd_dti has more than it can spend: with regen (0.15
  kWh a lap back once the pack has room) its laps cost 0.22 kWh, the pacer runs at its bound, the
  plan's speeds held to trackdrive's (`v_max`, the conservative DV limits), and it finishes with 35 %;
  its pace was trimmed only on the first two laps, where a full pack takes no charge. Its laps are
  0.7 s faster than trackdrive's (#537, 79.4 s): regen brakes it from the first instant, the hydraulics
  after the DSB's lag.
- **kmslap's prediction** of the same plans, open loop: ng_4wd_dti 19 laps, 1520.7 s, 4.06 kWh net (2.48
  back), 41 % at the end; rwd_emrax 19 laps, 1530.1 s, 6.01 kWh (0.317 a lap), 12.2 %. Against the big
  sim: the 4WD 0.8 % slower and 8 % less energy (it doesn't pace up); the RWD 1.7 % faster on 3 % more
  energy, which is what the pacer took back (pace 0.97). The calibration from kmslap's first two laps
  can't see regen (a full pack takes none), so the hub car's plan is budgeted as if it had little; the
  pacer finds the rest.
- Unit tests: `pacer_test` (on budget, over by 20 %, under by 20 % and by 40 % to its bound, a 0.5 % SOC
  with noise, a lap of the current lost, a lap costing 60 % more); `test_endurance_plan` (the OCP: no
  budget is the plan's speeds, a tighter one slower and coasting more, regen faster on the same budget;
  the pack's energy; the plan file).
- Regression (ng_4wd_dti, `--fast --check`): before the merge with #557, unchanged to the hundredth
  (autocross 30.68 s, trackdrive 803.43 s, ebs-test, `sim/determinism.sh` on the mapped autocross); merged,
  autocross 30.70 s and trackdrive 806.54 s (#557's regen braking, not the pacer: no other plan has a
  pacer), ebs-test passes, determinism agrees.
- Left: ng_4wd_dti's 35 % unspent can't buy time inside the conservative DV limits; a faster ceiling
  (`--plans fast`'s grip) for endurance would, and is a safety call, not the pacer's.

### 2026-12-27: rwd_emrax regenerates, at the rear (#580)

- **Design as built:** `firmware/vcu/docs/regen.md`, "rwd_emrax" (its diagram, and the evidence that
  the Cascadia/EMRAX has charged the pack before: the KS6e dyno log, -101.8 A at a zero command).
  Regen at the rear alone, on top of the hydraulics' 0.35 rear bias, is held so the rear's share of
  all the braking stays 0.05 under its ideal at the deceleration VectorNav measures, (1 - w_f) -
  (h / L) a / g with w_f 0.5 and h / L 0.170: 18 % of the hydraulics at 0 g, 11 % at 0.2 g, 4 % at
  0.45 g, **none from 0.587 g**. The stack asks the same at the deceleration its brake gives, in
  `dv_regen_command`'s rear slots; the VCU bounds it against its pressure and VectorNav, forward
  only, at most the Cascadia's 60 A. The plant's EMRAX generates through the datasheet's efficiency
  map and the 0.97 inverter estimate (kmslap's, unchanged).
- **A first version** (a fixed 0.55 rear share, kmslap's lap-sim cap) gave 0.574 kWh back and
  1528.18 s on a plan budgeted for it. The review: 0.55 is not a stability limit, the rear locks
  first from about 0.93 g on mu 1.5 (0.52 g in the wet). Replaced by the rule above.
- **Endurance** (`big-sim-rwd_emrax --private --fast --mission endurance --check`, #575's plan):

  | | rwd_emrax, paced, regen (the rule) | rwd_emrax, paced (#575) |
  |---|--:|--:|
  | laps | 19 of 19, PASS | 19 of 19, PASS |
  | time | 1555.83 s (laps 81.7-84.1 s) | 1556.64 s (81.7-84.2 s) |
  | energy, net | 5.840 kWh, 0.307 a lap, 26.0 kWh / 100 km | 5.84 kWh, 0.307 a lap, 26.0 |
  | regen | 0.007 kWh, peak 0.4 kW | 0 |
  | SOC at the end | 15.0 % | 15.0 % |
  | hottest cell, lowest cell | 34.5 C, 3.144 V | 34.5 C, 3.144 V |

  Regen is nil: the DV plan brakes late and hard (its limit 9.6 m/s^2), nearly all of it past
  0.59 g, where the rule leaves the rear nothing, and its light braking is short. The same with a
  plan budgeted for regen (kmslap export-endurance --regen: its calibration lap measured 0.0002 kWh
  back, and big-sim 1567.71 s, 0.008 kWh), so rwd_emrax keeps #575's plan and kmslap budgets
  regen on the hub cars only. Where rwd_emrax's regen would count is a driver's endurance, braking
  lighter and earlier (0.2-0.4 g: 11-6 % of the hydraulics).
- **Checks:** VCU native 536, 57, 57 (`test_regen_rwd`: where regen reaches 0, light, medium and
  hard braking, the pressure and pedal gates, backwards, 60 A; `test_driverless`: 0.7 g,
  backwards); autonomy 134 (`regen_blend_test`); kmslap `test_regen.py`; gen_tool 78. big-sim
  `--fast --check`, rwd_emrax: autocross 31.21 s, trackdrive 821.46 s, ebs-test; ng_4wd_dti:
  autocross 30.71 s, trackdrive 806.57 s, ebs-test; remote-stop and stack-silent on both; all PASS;
  `sim/determinism.sh` on autocross deterministic on both.
- Left: the Cascadia's EEPROM regen settings, 0x202 and the AN1 pressure scale on the bench
  (regen.md, "To settle before the car").

### 2026-12-27: the on-board command links (#582)

The modules and the MCU share one board, so the commands go over on-board links first and the DAQ
bus stays their backup (and the sensor and telemetry bus): `firmware/vcu/docs/onboard-link.md`.

- **One codec, two transports.** `protocols/can/codec/ksu_link.hpp`: the codec's frames (ID, payload,
  their own counter and CRC-8) in a packet with its own CRC-16; the CM5's SPI as fixed 128-byte
  blocks, one each way per exchange (1 kHz), the Orin's UART as COBS packets.
- **The VCU takes each stream from one source** (`command_links.hpp`): on-board first; CAN only once
  the link has been quiet 15 ms, never mixed, never back while CAN delivers; every switch logged and
  in `vcu_command_links` (0xD1). The timeouts are unchanged: both dead is a silent stack.
- **In the big sim** the SIL listens on two Unix sockets carrying the wire's bytes, counted on the
  clock like a bus (`link_cm5=N`, `link_orin=N`); `--no-links` is the old CAN-only path. The stack
  and the controller send on the link and mirror every frame on CAN.
- Results (`--fast --check`): the same as CAN only, to the printed digit. rwd_emrax autocross
  31.21 s, trackdrive 821.46 s (with #580's review fixes), ebs-test stopped 4.50 m after Stop; ng_4wd_dti autocross 30.71 s,
  trackdrive 806.57 s, ebs-test 4.50 m. Faults on autocross: `link-dead` and `link-garbage` switch
  to CAN at 11.441 s (the stack's fault at 11.43 s, inside the 25 ms bound) and pass as before; `can-dead` stays on the link
  and passes; `links-dead` is Emergency 70 ms after, the brakes at once, as `stack-silent`.
  remote-stop and stack-silent pass; `sim/determinism.sh` agrees with the links.
- Review fixes: a source counts as delivering only with frames its receiver would take (layout and
  a counter newer than the last admitted, from either path), so a frozen link fails over
  (`--fault link-frozen`: CAN at 11.441 s, the run as before, both cars) and a late copy can't
  latch a counter fault; the UART port never rewrites a packet the DMA is sending; idle SPI blocks
  stay out of the port's ring, its drops in 0xD1; `--can-mirror` is 1 or 0. Lap times unchanged
  (rwd 31.21 s, 821.46 s; ng 30.71 s, 806.57 s).
