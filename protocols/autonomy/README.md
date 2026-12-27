# The autonomy stack's messages

Protobuf, one package (`ksu.autonomy.v1`). Each goes over Zenoh as
a key, an encoding naming its type and the bytes, and into MCAP with its schema (`software/autonomy`). Images and
point clouds use Foxglove's schemas (`foxglove.CompressedImage`,
`foxglove.PointCloud`), so Foxglove shows them as they are.

`foxglove/` holds the Foxglove schemas in use, copied unchanged from
[foxglove-sdk](https://github.com/foxglove/foxglove-sdk) 0.31.0 `schemas/proto` (MIT, `foxglove/LICENSE`):

| Topic | Type | From |
|---|---|---|
| `perception/os1/points` | `foxglove.PointCloud` | the OS1, rendered in Gazebo in the sim (`ksu_autonomy_gz_lidar`): `x y z intensity` float32 and `ring` uint16, in the sensor's frame; `pose` is the sensor's mount in `frame_id` `base_link` |
| `sim/truth/pose` | `foxglove.PoseInFrame` | the plant's true pose of the car (`frame_id` `map`), for the sim's renderer and the scorers only: no stack node subscribes it |

`buf lint` checks them (STANDARD rules, `foxglove/` excepted) in `software/autonomy`'s flake checks. A
change that breaks the wire format gets a new package version (`v2`).
