# cardata/mcap: the car logger's format

What `kmslap mcap` (`kmslap/reporting/mcap_log.py`) needs to write simulated logs the
team's tools read like real ones:

| What | From |
|---|---|
| the car's CAN database (`car.dbc`) and the logger's protobuf schema for it (`ksu_can.bin`, a descriptor set) | not here: built from this checkout's `protocols/can`, as the logger is, by `nix build ../software/daq#ksu-can-<vehicle>` (`share/`), one per drivetrain (`protocols/can/gen_tool/vehicles.json`). `mcap_log.vehicle_dir` builds it; the log's metadata records the revision |
| `log_profile.json`: message rates, VectorNav noise, pedal raw ranges | measured from twelve real logs from 2025-06-13 (the car stationary, wheels off the ground), under that day's message names |

The logger (`software/daq`, a fork of HyTech's `data_acq`): CAN frame → cantools
decode with the DBC (value tables as names) → `pack_protobuf_msg` into the generated
message (lowercased message name; field names are signal names without spaces or
parentheses; value tables become strings, scaled signals floats, 1-bit bools) →
`mcap_protobuf` `Writer` to topic `<message>_data`, stamped with the Pi's clock.

The June 2025 logs were made with an older DBC (`ancient-pkgs` @ `64a9257`: the proto
generated from it matches those logs field for field). The current DBC renamed most of
the VCU and VectorNav messages, added the AN1 boards (wheel speeds, load cells, shock
pots, brake pressures, steering pot, tire / motor / coolant temperatures) and fixed the
old field definitions (signed pack current, 16-bit cell voltages). Those logs' temporary
quirks (inverter torque reported negative, the VectorNav mounted on its side) are fixed
on the car and not reproduced.

When the DBC renames a message, update `SENSORS` (or `HUB_SENSORS`) in `mcap_log.py`:
its tests check every mapped message is written in the logger's schema.
