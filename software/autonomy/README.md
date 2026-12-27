# The driverless stack

What drives the car in FSAE Driverless: it sees through the sensors, decides where to go
and asks the VCU to go there. The plan is [sim/AUTONOMY.md](../../sim/AUTONOMY.md). So far
it has its skeleton (step 1): the transport, the messages, recording and replay. Its
stages come next.

    nix build ./software/autonomy               # builds, runs the unit tests and the smoke test
    nix flake check ./software/autonomy         # and clang-format and buf lint
    nix develop ./software/autonomy             # cmake, protoc, clang-format, buf

## The programs

| Program | Does |
|---|---|
| `ksu_autonomy` | the stack; for now only its heartbeat, 10 Hz on `heartbeat` |
| `ksu_autonomy_record -o FILE [--sim-clock]` | everything under the run's prefix into an MCAP file; with `--sim-clock`, stamped with the sim's clock |
| `ksu_autonomy_replay FILE` | a recording back onto the transport, at its recorded pace (`--rate`) |
| `ksu_autonomy_driver [--can IF] [--raw-pose] [--clock NAME]` | the driver, on the DAQ bus: estimates the car's state from the VectorNav and the wheel speeds (`state/estimate`, `StateEstimate`) and drives the lap plan on it (sim/README.md); with `--clock`, on the sim's clock |
| `ksu_autonomy_clock_pipe --clock NAME -- PROGRAM` | a program without Zenoh (the VCU's SIL) on the sim's clock: its ticks on fd 3, its acks on fd 4 |
| `ksu_autonomy_graph [--json] [--watch SEC]` | the live node graph: each program (by its liveliness token) with what it publishes and subscribes, and each topic's writers and readers, from Zenoh's admin space |
| `ksu_autonomy_lidar_cones [--clock NAME]` | the LiDAR's cones: each scan on `perception/os1/points` (`foxglove.PointCloud`) to its cones on `perception/os1/cones` (below, "Cones in the LiDAR's scans"); node `perception/os1`. Only in the LiDAR build (`-DKSU_AUTONOMY_LIDAR=ON`, `nix build .#ksu_autonomy_lidar`, which big-sim uses): PCL stays out of the default build |
| `ksu_autonomy_gz_lidar --clock NAME --sensor FILE -- PROGRAM` | the sim's side, not the stack's: Gazebo's OS1 (sim/gazebo `ksu-gz-os1`) on the transport, posed from the plant's `sim/truth/pose` at each scan's tick, its scans on `perception/os1/points` |

Every program takes the transport's flags: `--run NAME`, `--connect LOCATOR`, `--listen LOCATOR`
(repeatable) and `--no-scout`. For example, to record the stack and play it back (on one
machine they find each other; across machines add `--connect tcp/HOST:7447` and
`--listen tcp/0.0.0.0:7447`):

    ksu_autonomy &
    ksu_autonomy_record -o run.mcap --for 10
    ksu_autonomy_replay run.mcap

## The transport

Zenoh pub/sub (`zenoh-cpp`). A message is a sample on the key `ksu/<run>/<topic>` (run `default`
if none is given) with its protobuf type's full name in the encoding
(`application/protobuf;ksu.autonomy.v1.Heartbeat`) and the serialized message as payload:
HyTech drivebrain's `[type, bytes]` frame, with the topic as the key. One `Session` per
program; subscribers keep a short queue (100 messages), and `Subscriber::receive_latest` keeps
only the newest message per topic, for sensor streams where a late frame is worth less than
the next. Runs are kept apart by the prefix; tests pass `--no-scout` and loopback locators,
as multicast scouting may not work in a sandbox. Shared memory for large payloads is a
follow-up (sim/AUTONOMY.md, "Transport").

The sim's clock in lockstep (`lockstep.hpp`, sim/AUTONOMY.md "The clock") is on the same
transport: the plant's `lockstep::Clock` ticks on `clock`, each program's `lockstep::Member` acks
on `clock/ack/<name>` and holds a liveliness token on `clock/member/<name>` while it runs.
`now_ns()` (`clock.hpp`) is the tick's time once `set_sim_now()` has been called, else the wall
clock. With `SessionOptions::lossless` every publish blocks rather than drops (`--clock` runs).

Every node holds a liveliness token while it runs, `ksu/<run>/@alive/<node>/<zid>` (`liveliness.hpp`:
`driver`, `recorder`, `stack`, `replay`, `plant`, and `perception/<sensor>` for each cone sensor
the plant simulates). `@alive` is a verbatim chunk, so `ksu/<run>/**` doesn't match it and
nothing is recorded. A node's tokens go the moment its session closes. Sessions enable Zenoh's
admin space, and `Publisher` declares a Zenoh publisher per topic, so `ksu_autonomy_graph` can
list who publishes and subscribes what.

The messages are in [protocols/autonomy](../../protocols/autonomy). A recording has a
channel per topic and the protobuf schema of each type, so Foxglove and the `mcap` CLI read
it without this code, and replay sends types it was never built with.

## Supervision

With `--map`, the driver runs a supervisor (`supervisor.hpp`, sim/AUTONOMY.md "Supervision") on
the perception nodes' tokens and the cone messages' age. Perception lost (a token gone with none
left, or no cones for `--lost-after`, 0.5 s) holds the car to a creep (`--creep-mps`, 2 m/s); in
creep past `--creep-budget-s` (4 s) or `--creep-budget-m` (30 m) it brakes to a stop and holds;
three messages in a row with a token alive resume it. The mode and its reason are logged and on
`supervisor/status` (`SupervisorStatus`). It only lowers the driver's command: `dv_drive_command`
goes out at 100 Hz in every mode, so the VCU's stack-alive check (DD.3.2.2, on CAN) is untouched,
and the VCU never depends on Zenoh. `tests/supervisor_test.cpp` has the state machine;
`big-sim --mission autocross --map --fault perception-lost` (and `-long`) the car (sim/README.md).

## Endurance pacing

On an endurance plan (`kmslap export-endurance`: one with `plan.pacer`, #575) the driver paces itself
(`pacer.hpp`, sim/AUTONOMY.md "Endurance"). It hears the BMS's pack voltage and current (0x6B1) and SOC
(0x6B3) on the DAQ bus; each quarter of a lap's planned energy it compares the energy left above the
plan's `soc_end` with the laps left and trims the pace (the plan's speeds scaled, never past
trackdrive's), logging each trim and publishing `control/pacer` (`PacerStatus`). The VCU bounds the
torque as for any plan. `tests/pacer_test.cpp`: on budget, over, under, a noisy 0.5 % SOC, a lap of the
current lost, a lap lost to a fault.

```mermaid
flowchart LR
    bms["BMS (0x6B1 V, I; 0x6B3 SOC)"] --> pacer["Pacer<br/>spent: V x I, drawn to the SOC<br/>left / laps left vs a lap's cost<br/>pace ~ (need / cost)^(1/2), damped"]
    plan["plans/ac18_endurance_VEHICLE<br/>(v, v_max, e_cum, plan.pacer)"] --> pacer
    pacer -- "pace, each quarter lap" --> follower["PlanFollower<br/>min(pace v, v_max)"]
    follower -- dv_drive_command --> vcu[VCU]
    pacer -- "control/pacer (PacerStatus)" --> rec[recording, Foxglove]
```

## Where it's checked

CI (`.github/workflows/_autonomy.yml`) builds it on x86 and aarch64 (the Pi and the Orin),
runs the unit tests and the smoke test (the stack's heartbeats recorded, replayed and
recorded again, the two recordings the same, in about 5 s), and lints. It never runs a
mission.

## The state estimate

`StateEstimator` (`state_estimator.hpp`) is an extended Kalman filter, [mherb/kalman](https://github.com/mherb/kalman)
on Eigen (MIT, header-only; nixpkgs has no Kalman filter library, and no GTSAM, so
`nix/kalman.nix` pins it). The state is the car's position, heading, velocity in its own frame, yaw
rate and the gyro's bias; the accelerometer drives the prediction and each VectorNav frame (position,
NED velocity, heading, gyro) and the wheel speed corrects it as it arrives. `tests/state_estimator_test.cpp`
runs it on a synthetic run with known truth and the plant's sensor noise, and holds its errors
to bounds. `tools/estimate_error.py` scores a sim run's `state/estimate` recording against the plant's.

## The map and the line (step 3)

With `--map`, `ksu_autonomy_driver` isn't given the track. It maps the cones the sensors report,
plans the line down the middle of them as it goes, and follows that line with the same path
follower, on its own state estimate (`MappedDriver`, `driver.hpp`).

```mermaid
flowchart LR
    os1["OS1 scans<br/>(perception/os1/points, foxglove.PointCloud;<br/>in the sim Gazebo's: ksu_autonomy_gz_lidar)"] --> lidar
    lidar["ksu_autonomy_lidar_cones (PCL)<br/>RANSAC ground, Euclidean clusters,<br/>a cone's size, colour from the stripes' intensity"] -- "perception/os1/cones<br/>(ConeArray, base_link)" --> mapper
    sensors["ZED 2i; or the plant's synthetic cones<br/>(perception/NAME/cones,<br/>ConeArray, car frame)"] --> mapper
    est["StateEstimator<br/>(VectorNav + wheel speeds)"] -- "pose history,<br/>by the scan's stamp" --> mapper
    mapper["ConeMapper<br/>gated nearest-neighbour association,<br/>Kalman landmark per cone,<br/>colour votes"] -- "map/cones<br/>(ConeMap, 2 Hz)" --> out1[recording, Foxglove]
    mapper -- "cones seen 3+ scans" --> planner["Planner<br/>checked blue/yellow gates, smoothed middle line<br/>clear of strays, speed from curvature,<br/>start line, finish and stop"]
    planner -- "planner/path<br/>(PlannedPath, at each replan)" --> out1
    planner -- "line every 0.1 s" --> follower["PlanFollower<br/>(software/daq)"]
    est -- pose --> follower
    follower -- dv_drive_command --> vcu[VCU]
    follower -- "control/yaw_request<br/>(YawRequest, 100 Hz: the plan's<br/>steer and yaw rate here)" --> tv["ksu_daq_control<br/>--controller qp --yaw-request<br/>(torque vectoring, on the Pi)"]
    tv -- "pi_motor_torque_command<br/>(bounded by the pi_supervisor)" --> vcu
```

- `ConeMapper` (`cone_mapper.hpp`): a detection is put in the map's frame from the estimate at
  the scan's time, associated to the nearest landmark inside a gate (Mahalanobis, and metres),
  one detection to a landmark per scan, and merged by a Kalman update. What matches nothing is a
  tentative landmark: it is in the map after 3 scans and dropped after 1.5 s if it never gets
  them, so a detection of nothing never makes a cone. Each landmark votes on its colour,
  weighted by the detector's confidence. Cones the sensors miss stay in the map.
- `Planner` (`planner.hpp`): the track's blue cones are its left and yellow its right (DD.1.1),
  so a blue and a yellow cone a track's width apart are a gate. It walks from the car through the
  nearest gate ahead that the car can turn to, smooths the middles, and takes the speed from the
  line's curvature (lateral acceleration, accelerating, braking), stopping where the line ends so
  the car can always stop in what it sees. The first gate of large orange cones is the start
  line; once the car has crossed it, the next time it is on the walk it is the finish, and the line
  stops 18 m past it (DD.4.4). The line is refined as more of its cones are confirmed, until the car
  crosses it; a car staged on it or just past it has crossed it. The line must lie across the track
  the gates make (a stray orange pair beside it or along it is passed over). If no large orange line
  is mapped, the line is across the first gate by the staging pose (so a pose off the middle or
  yawed still crosses it) once the car has driven 30 m, so the lap still ends and the mission is
  reported finished (DD.2.1.3); a real line confirmed later, before the car is back, takes over.
- A gap in the cones: where one side's are missing, the walk goes on by the other's at the track's
  width from them (the last gate's), offset along the local normal of that side's chain, one side
  at a time (no zigzag between blue- and yellow-derived points); where both are, the line goes on at
  2 m/s at the curvature it had, for up to 20 m of blind driving (any real progress of the line
  resets that), and stops 1 m short of a mapped cone in its way (a creep, then a stop if no cones
  return).
- Stray markings and spare cones (DD.1.2.1) are not a cone type of their own (decided 2026-12-23):
  they are obstacles, ordinary map cones. A gate must be at least the rules' track width (DD.4.4.1,
  3 m, less 0.3 m for the map's error), its way through within 45 degrees of the walk's, and
  within 30% of the last gate's width, so a stray read as blue or yellow makes no gate. (A track
  that changes width by more is followed: a gate square across the track that two others of its
  width stand by is taken when none of the old width is there.) Every cone the walk doesn't go
  through (the start line's large orange aside) is an obstacle: the line keeps 1 m from it, moving
  off sideways over a few metres, on the side first chosen, and not at the car. The creep only
  counts cones ahead of it, within 0.9 m, and a creep standing still for 15 s ends.
- `tests/mapping_test.cpp` has the mapper and planner on synthetic scenes with known truth;
  `tests/mapped_driver_test.cpp` drives dv_autocross_1 with a kinematic car and a perfect sensor
  with a field of view and range, given no track.
- In the big sim: `big-sim --private --mission autocross --map --check` (sim/README.md).
