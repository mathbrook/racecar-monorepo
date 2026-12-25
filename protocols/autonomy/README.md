# The autonomy stack's messages

Protobuf, one package (`ksu.autonomy.v1`). Each goes over Zenoh as
a key, an encoding naming its type and the bytes, and into MCAP with its schema (`software/autonomy`). Images and
point clouds will use Foxglove's schemas (`foxglove.CompressedImage`,
`foxglove.PointCloud`), so Foxglove shows them as they are.

`buf lint` checks them (STANDARD rules) in `software/autonomy`'s flake checks. A
change that breaks the wire format gets a new package version (`v2`).
