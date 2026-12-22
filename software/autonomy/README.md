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
| `ksu_autonomy --pub ENDPOINT` | the stack; for now only its heartbeat, 10 Hz on `heartbeat` |
| `ksu_autonomy_record -o FILE --sub ENDPOINT...` | everything on the endpoints into an MCAP file |
| `ksu_autonomy_replay FILE --pub ENDPOINT` | a recording back onto an endpoint, at its recorded pace (`--rate`) |
| `ksu_autonomy_driver [--can IF] [--pub ENDPOINT] [--raw-pose]` | the driver, on the DAQ bus: estimates the car's state from the VectorNav and the wheel speeds (`state/estimate`, `StateEstimate`) and drives the lap plan on it (sim/README.md) |

For example, to record the stack and play it back:

    ksu_autonomy --pub ipc:///tmp/stack &
    ksu_autonomy_record -o run.mcap --sub ipc:///tmp/stack --for 10
    ksu_autonomy_replay run.mcap --pub ipc:///tmp/replay

## The transport

ZeroMQ PUB/SUB, each message three frames: `[topic, type, bytes]` (the topic, the protobuf
type's full name, the serialized message). The shape is HyTech drivebrain's
(`[type, bytes]`), with the topic in front so subscribers filter by topic. Queues are short
(100 messages), and `Subscriber::receive_latest` keeps only the newest message per topic,
for sensor streams where a late frame is worth less than the next.

The messages are in [protocols/autonomy](../../protocols/autonomy). A recording has a
channel per topic and the protobuf schema of each type, so Foxglove and the `mcap` CLI read
it without this code, and replay sends types it was never built with.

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
