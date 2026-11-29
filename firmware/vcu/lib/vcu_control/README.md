# vcu_control

Launch / traction controller shared by the VCU firmware (`include/traction_control.hpp`)
and kmslap's simulator (`analysis/controller/`, which symlinks directly to these files).

- `ws_teeth > 0`: wheel speed sensor input-capture edges (`ws_edges`, `ws_last_edge_us`).
- `ws_teeth = 0`: wheel rpm decoded over CAN (`ws_rpm`, `ws_rpm_new`), used by the VCU
  since wheel speeds arrive from the AN1 nodes.

See `docs/traction-control.md`.
