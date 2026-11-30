# Protocol Design & Implementation Review

Date: 2026-11-29  
Scope: [DESIGN.md](DESIGN.md) and the Steps 1–4 implementation under `protocols/can/`, plus VCU and DAQ consumer integration (`firmware/vcu/src/pi_supervisor.cpp`, `firmware/vcu/src/vcu.cpp`, `software/daq/ksu_daq_control/src/pi_command.cpp`).

## Status

Updated as items are resolved; the review below is as written.

| Item | Status |
|---|---|
| 4.1 Python `SyntaxError` | Fixed before it was committed (`53ed2a6`) |
| Hygiene: staged `egg-info/`, empty `codec.new` | Fixed: never committed, now ignored; `codec.new` removed |
| 4.2 `uint64_t` wraps, drops offset | Fixed: only a whole 64-bit unsigned field is `uint64_t`; wider fields are `int64_t` (saturating, with offset) |
| 4.3 64-bit signed UB | Fixed: `raw_min`/`raw_max` special-case 64 bits |
| 4.4 Three multiplexer rules | Fixed by constraint: `spec.check` requires a multiplexer to be raw (unsigned, scale 1, offset 0), so the three agree; unused bits follow the active group in C++ and Python |
| 4.6 Python rounding, time going back, `scale: 0`, missing vectors | Fixed: exact half-away rounding; not fresh before the last heard; `scale: 0` rejected (schema and `spec.check`); vectors gain rounding (halfway, either side, NaN, ±Inf) and sealed-frame lines, replayed by C++, the VCU, daq and Python |
| 1.6 CRC/counter geometry unchecked | Fixed: `spec.runtime` requires a whole-byte 8-bit raw CRC and a 1-8 bit raw counter, unmultiplexed |
| 1.7 `used[8]`, union of mux groups | Fixed: sized to the frame, active group only; replay buffers 64 bytes |
| 4.5 `vectornav_state` 0+16 big-endian | Open: the only big-endian signal of ours, from `can_descriptor.json`; needs the AN1 / evelogger firmware or a capture |
| 1.1 Single-frame acceptance after silence | Fixed: a protected `Rx` is `valid()` only after `confirm` good frames in sequence after the first; a frozen frame past `stale_after` never settles |
| 1.2 No latched fault | Fixed: `take_fault()` holds the first fault until read; `valid()` (trusted) is apart from `fresh()` (recent data) and drops on any fault |
| 1.3 Rogue counter poisons the baseline | Fixed: a counter that jumped isn't adopted; the next good frame starts the sequence afresh, so it costs one rejection, and settling again |
| 1.4 Checks `PiSupervisor` needed, `kMaxLost` hardcoded | Fixed: protected frames must be exactly `kLength` with unused bits clear; `protect: {max_lost, confirm}` in the spec. `PiSupervisor` sits on two `Rx`s (frame checks, counters, silence, settling, latched faults), keeping its own value checks and `PI_HEALTHY_MS`. Range checks stay the consumer's (the Pi's ceiling limit is the drivetrain's). Vendor debounce rules are step 5's |
| Shared E2E vectors (6, item 2) | Done: `Q` lines, receiver scenarios from a reference in `vectors.py`, replayed by C++ (and daq's build) and Python |
| 1.5 CRC covers 16 bits of the ID | Open: for new protected messages and CAN FD (step 7); the Pi's frames are standard IDs |
| 3.1 Two buses modelled, no gateway | Fixed: `cars.toml` has the VCU's three buses (`ACC`, `INV`, `DAQ`) and its forwarding (`[[forward]]`); every device names its network (the vendor DBCs' 30 messages had no bus, so the old check never saw them); `test_no_id_collisions_on_a_bus` checks each bus's traffic, sent and forwarded. No car has a collision. DAQ carries everything, so an ID is one message's across the car, which is what `find()` and `by_id()` rely on |
| 3.2 `bus:`/`senders:` drift | Fixed where the firmware says: `vcu_status` on all three; pedals, lifetime distance and board data on DAQ; `an1_steeringpot` sent by the VCU too (the only DBC change: a `BO_TX_BU_`, and the old bus's comment gone). `vcu_set_parameter` is from `tool`, a person's laptop setting the VCU's parameters (pedal calibration; maybe obsolete once the new infra can do it); `bms_cell_voltages`/`temps` are from `ksu_bms`, our next-generation BMS, not the Orion. `vcu_board_readings_one`/`two` are back, as KS6e's VCU had them (1 Hz, raw counts) but laid out for rev5: the BSPD's three senses and the SDC's two, and the six spare inputs, on DAQ. `vcu_distance_tracker_motor` (energy, distance, km/kWh overall and over the last second) and `vcu_pedal_threshold_settings` (the calibration `Pedals` is using, four groups laid out to match it) are back on DAQ at 1 Hz; `vcu_lifetime_ontime` carried the pack's Wh until then, and is seconds now. No `receivers:` yet: it comes with per-node code |
| 2.x DESIGN.md, 5.x | Open: before step 7 |

## Summary

Moving off the split `dbcc` / `cantools` pipelines toward a single specification, one codec core, and shared cross-language test vectors is the right direction. However, scrutinizing the protocol layer reveals **serious E2E safety holes**, **self-contradictory wire-evolution rules in `DESIGN.md`**, **unmodeled gateway/bus topology**, and **concrete bugs already present in the C++ and Python codecs**.

The most telling symptom is that the one safety-critical protected link on the car (`pi_torque_command` / `pi_motor_torque_command`) **does not use `Rx<M>` or `Tx<M>`**—both ends bypass the runtime and drop down to `seal` / `crc_ok` / `unused_bits_clear`. In production firmware, `Rx<M>` is currently only used on unprotected messages, leaving its entire E2E verification state machine untested in real operation.

---

## 1. E2E Protection & Runtime Protocol Flaws

### 1.1 Stale-reset defeats the rolling counter (`Rx<M>::on_frame`)
* **Where:** `protocols/can/codec/ksu_can_core.hpp` (`Rx::on_frame`), `protocols/can/python/ksu_can/__init__.py` (`Rx.on_frame`)
* **Issue:**
  ```cpp
  const bool ok = !heard_ || !fresh(now_ms) || (ahead >= 1 && ahead <= kMaxLost + 1);
  ```
  The very first frame at startup, or the very first frame after any silence longer than `kStaleAfterMs`, is accepted immediately as `Status::OK`.
* **Failure mode:** A wedged sender or retransmitting CAN controller repeating a **single frozen frame (constant counter)** at a period slightly slower than `stale_after` (e.g., every 31 ms for a 30 ms timeout) satisfies `!fresh(now_ms)` on every arrival and returns **`Status::OK` forever**.
* **Fix:** Follow AUTOSAR E2E state-machine semantics: start in `INIT` / `SYNC` (and return to `SYNC` after staleness) where the first valid-CRC frame records the baseline counter **without** promoting to `OK`/valid until at least one subsequent frame confirms a valid counter increment (or a spec-configured settling count/window passes).

### 1.2 No sticky/latched fault; `fresh()` stays true after bad frames
* **Where:** `protocols/can/codec/ksu_can_core.hpp` (`Rx`), `protocols/DESIGN.md` ("Generated code")
* **Issue:**
  * If a `BAD_CRC`, `BAD_COUNTER`, or `SHORT` frame arrives, `rx.fresh(now_ms)` **continues returning `true`** for the remainder of `kStaleAfterMs`.
  * If a bad frame arrives and a valid frame arrives behind it before the control loop polls (the exact scenario addressed in commit `49ebcbc` for `PiSupervisor`), `rx.last` is silently overwritten with `OK` and the fault is lost.
  * `DESIGN.md` sketches `if (cmd.fresh() && cmd.intact())`, which does not exist in `Rx<M>`.
* **Fix:** Give `Rx<M>` an explicit health state (`INIT`, `OK`, `FAULTED`, `STALE`) and/or latched fault flags that remain tripped across `on_frame()` calls until explicitly observed/cleared or re-earned through settling.

### 1.3 `BAD_COUNTER` unconditionally poisons `counter_`
* **Where:** `protocols/can/codec/ksu_can_core.hpp` (`Rx::on_frame`), `protocols/can/python/ksu_can/__init__.py` (`Rx.on_frame`)
* **Issue:** `counter_ = c` runs *before* checking `if (!ok) return last = BAD_COUNTER;`.
* **Failure mode:** A single rogue, stale, or out-of-order frame with a valid CRC (e.g., counter `0` when expecting `5`) fails with `BAD_COUNTER` **and overwrites `counter_` to `0`**, causing the next legitimate frame (counter `6`) to also fail with `BAD_COUNTER`.
* **Fix:** Do not blindly adopt an invalid counter into the active expected baseline—either ignore the rogue counter (or track resync separately) and transition to a fault/resync state.

### 1.4 `Rx<M>` omits checks safety consumers actually require, and hardcodes `kMaxLost = 2`
* **Where:** `protocols/can/codec/ksu_can_core.hpp` (`Rx`), `firmware/vcu/src/pi_supervisor.cpp`
* **Issue:**
  * `Rx<M>` checks `len < M::kLength` rather than `len != M::kLength`, silently accepting oversized frames with trailing bytes (`pi_supervisor.cpp` checks `len != M::kLength`).
  * `Rx<M>` never calls `unused_bits_clear<M>` and never validates physical signal bounds (`[minimum, maximum]`).
  * `kMaxLost = 2` is hardcoded as a static constant in both C++ and Python. That only matches `every: 10ms` / `stale_after: 30ms` and cannot represent different loss budgets or vendor debounce rules like Cascadia's `{ bad: +5, good: -1, fault_at: 20 }` promised in `DESIGN.md`.
* **Fix:** Drive E2E profile parameters (`max_lost`, `debounce`, `min_ok_init`, `exact_length`, `check_unused_bits`) from the spec so `PiSupervisor` and vendor devices can actually use `Rx<M>`.

### 1.5 CRC-8 ID binding truncates 29-bit extended CAN IDs (and omits `extended` and `length`)
* **Where:** `protocols/can/codec/ksu_can_core.hpp` (`frame_crc`), `protocols/can/python/ksu_can/__init__.py` (`Message.crc`)
* **Issue:** Only the low 16 bits of the arbitration ID (`kId & 0xFF`, `(kId >> 8) & 0xFF`) are fed into CRC-8.
* **Failure mode:** Standard ID `0x0010` and extended ID `0x18000010`—or any two 29-bit extended IDs sharing their low 16 bits—produce identical CRCs. Frame length (`DLC`) and the `extended` flag are not covered either.
* **Fix:** For v2 / CAN FD / any newly protected message, hash all 4 bytes of the ID (including the extended-ID flag bit) and the frame length (or explicit Data ID) into the CRC. Keep legacy 2-byte ID hashing scoped only to existing v1 Pi frames if wire compatibility is required.

### 1.6 CRC byte-skipping can silently leave co-located signals unprotected
* **Where:** `protocols/can/codec/ksu_can_core.hpp` (`detail::in_signal`, `frame_crc`), `protocols/can/python/ksu_can/__init__.py` (`_crc_bytes`, `crc`), `protocols/can/gen_tool/spec.py` (`runtime`)
* **Issue:** `frame_crc` skips every byte `b` where `in_signal(b, crc)` is true. Nothing in `spec.py` or `messages.schema.json` validates the CRC or counter signal's geometry.
* **Failure mode:**
  * A non-byte-aligned CRC signal (e.g., `52+8`) causes **both bytes 6 and 7** to be excluded from the CRC, leaving adjacent payload/counter bits completely unprotected.
  * A CRC signal whose width isn't 8 bits silently truncates on `seal()` and fails ~15/16 of checks on `crc_ok()`.
* **Fix:** Validate in `spec.py` that `crc8` is unsigned, `length == 8`, `start % 8 == 0`, `scale == 1`, `offset == 0`, and non-multiplexed; and that `counter` is unsigned, `1 <= length <= 8`, `scale == 1`, `offset == 0`, and non-multiplexed.

### 1.7 Stack buffer overflow in `unused_bits_clear` (and `test_codec.cpp`) for CAN FD
* **Where:** `protocols/can/codec/ksu_can_core.hpp` (`unused_bits_clear`), `protocols/can/codec/test/test_codec.cpp` (`replay`)
* **Issue:** `uint8_t used[8] = {};` (and `uint8_t got[8] = {};` in `test_codec.cpp`) hardcodes classic CAN's 8-byte maximum. Any CAN FD frame (`length > 8`) triggers an out-of-bounds stack write.
* **Secondary issue:** For multiplexed messages, `unused_bits_clear` computes the union of signals across *all* multiplexer IDs rather than only the active mux branch, allowing non-zero garbage in bytes unused by the active branch.
* **Fix:** Size `used` to `M::kLength` (with a minimum of 1 for 0-byte frames), check `present()` for muxed signals, and verify `len == M::kLength` where strict length is required.

---

## 2. Protocol Design Contradictions in `DESIGN.md`

### 2.1 "Adding a signal at the end is safe" contradicts "Protection goes last"
* **Where:** `protocols/DESIGN.md` ("How bits and IDs are derived")
* **Issue:**
  1. If protection (counter + CRC) goes *last*, appending a new signal either moves the protection fields (breaking wire compatibility) or cannot go at the end.
  2. If appending a signal grows frame length (`DLC`, e.g. 4 → 6 bytes or FD 8 → 12 bytes), old receivers enforcing `len != kLength` reject new senders, and new receivers enforcing `len < kLength` reject old senders.
  3. Even without growing `DLC`, old receivers running `unused_bits_clear` reject any frame where the newly appended signal is non-zero.
* **Fix:** Place E2E protection headers at **byte 0** (fixed prefix, matching AUTOSAR E2E profiles) so payload growth never relocates CRC/counter. Explicitly define compatibility semantics for frame length growth and trailing/unused bits.

### 2.2 Auto-derived IDs "by sender, then position in file" *do* renumber other senders
* **Where:** `protocols/DESIGN.md` ("How bits and IDs are derived")
* **Issue:**
  * The doc claims assigning lowest free ID in `(priority_band, sender, file_position)` order means *"appending one never renumbers the others."* That is mathematically false across senders: appending a `normal` message to `acu.yaml` shifts every `normal` message belonging to `bms`, `dash`, `pi`, and `vcu` by +1.
  * Reserving all vendor IDs *"in any car"* before allocating means adding a new car variant with a new vendor device can shift IDs on **all existing cars**.
  * There is no `reserved_ids` mechanism for deleted messages, so removal shifts subsequent IDs.
  * Alphabetical sender names arbitrarily determine CAN arbitration priority within a band (`acu` beats `vcu` solely because `'a' < 'v'`).
* **Fix:** Do not allocate IDs sequentially across senders in a shared pool. Either:
  1. Partition CAN IDs structurally (like Cyphal / J1939: `[priority bits | sender_node_id | explicit_local_msg_id]`) so senders own disjoint non-overlapping subspaces and appending/deleting in one sender can never affect another, **or**
  2. Keep explicit message IDs (just as protobuf keeps explicit field numbers) and use the validator to enforce priority bands, vendor reservations, and collision freedom.

### 2.3 `reserved: [old_name]` cannot preserve bit positions
* **Where:** `protocols/DESIGN.md` ("How bits and IDs are derived")
* **Issue:** Protobuf's `reserved` works because tags are explicit and wire types are self-describing. In a positional bit-packed CAN frame, replacing a deleted signal with `reserved: [old_name]` discards its bit width—the generator has no way to know how many bits to skip.
* **Fix:** Reserve holes in-place with explicit bit widths (e.g., `_reserved_0: { reserved_bits: 12 }`), or require explicit bit offsets for stable frames.

### 2.4 Under-specified range + resolution bit-width derivation
* **Where:** `protocols/DESIGN.md` ("A message", "How bits and IDs are derived")
* **Issues:**
  * **Binary floating-point drift:** `(0.07 - 0) / 0.01 == 7.000000000000001` in IEEE-754; naive `ceil` bumps a 3-bit field to 4 bits. Width derivation must use exact `Decimal` arithmetic.
  * **Signed vs unsigned+offset ambiguity:** `range: [-40, 87.5], resolution: 0.5` fits in 8 bits as unsigned with `offset: -40`, but requires 9 bits as signed two's-complement with `offset: 0`. The spec must define a deterministic encoding rule.
  * **Missing sentinel / SNA ("Signal Not Available") support:** Current messages rely on raw sentinels (`0xFFFF` = no ceiling in `vcu_pi_ceiling`, `0xFFFF` = no cell in `bms_cell_voltages`, `0xFF` = no sensor in `bms_cell_temps`), forcing `pi_command.cpp` into `ksu::can::detail::get_raw`. A meaning-first spec needs first-class sentinel/optional representation so derived widths reserve the sentinel codepoint and generated structs expose it cleanly.

### 2.5 CAN FD details and bus-load analysis are missing
* **Where:** `protocols/DESIGN.md` ("Buses: classic CAN now, CAN FD on the next car")
* **Issues:**
  * *"Protected FD frames use CRC-16 by default"* omits the exact algorithm (polynomial, init, reflection, final XOR, endianness, Data ID encoding, and whether DLC padding bytes are hashed). Also note that AUTOSAR E2E Profile 4 uses CRC-32P4 for >8-byte frames, while Profile 5 uses CRC-16-CCITT-FALSE (`0x1021`).
  * `FDF` and `BRS` (Bit Rate Switch) flags are not modeled.
  * **No static bus-load check:** The spec knows bitrates, frame lengths, and `every:` periods, yet does not compute worst-case bit-stuffed bus utilization (including gateway-forwarded traffic on `DAQ`).

---

## 3. Bus Topology, Gatewaying, and Spec-vs-Reality Drift

### 3.1 Spec models 2 buses while the car has 3 buses + an active VCU gateway
* **Where:** `protocols/can/spec/cars.toml`, `firmware/vcu/src/vcu.cpp`
* **Issue:** `cars.toml` defines two physical buses (`KSX`, `DAQ`) and maps both `inverter` and `accumulator` onto `KSX`. The actual VCU has three physical buses (`acc_can`, `inv_can`, `daq_can`) and actively forwards **all** `acc_can` and `inv_can` frames onto `daq_can`, plus `MSGID_0X6B3` (`acc_can` → `inv_can`) and Cascadia DC voltage (`inv_can` → `acc_can`).
* **Consequence:** `test_no_id_collisions_on_a_bus` keys by `(bus_name, extended, id)`. Because gateway forwarding isn't modeled, an ID used on `KSX` and reused on `DAQ` **passes CI** while causing a **real ID collision on the DAQ bus** when the VCU mirrors it. Meanwhile, `Car._by_id` (Python) and `find()` (C++) ignore `bus` completely and silently return only one message on cross-bus ID overlap.

### 3.2 `messages.yaml` already disagrees with firmware on `bus:` and `senders:`
Before generating per-node `comms.tx` / `comms.rx` APIs, `messages.yaml` needs a full audit against `vcu.cpp`:

| Message | Spec (`messages.yaml`) | Actual firmware (`vcu.cpp`) |
|---|---|---|
| `vcu_pedals_travel` (`0xC4`) | `bus: inverter` (`KSX`) | Sent only on `daq_can` (`DAQ`) |
| `vcu_pedal_readings` (`0xC5`) | `bus: inverter` (`KSX`) | Sent only on `daq_can` (`DAQ`) |
| `vcu_lifetime_distance_and_ontime` (`0xCB`) | `bus: inverter` (`KSX`) | Sent only on `daq_can` (`DAQ`) |
| `vcu_board_data` (`0x3BC`) | `bus: inverter` (`KSX`) | Sent only on `daq_can` (`DAQ`) |
| `vcu_status` (`0xC3`) | `bus: inverter` (`KSX`) | Sent on **all three** buses (`inv`, `acc`, `daq`) |
| `an1_steeringpot` (`0x383`) | `senders: [an1_fm]` | Sent by VCU (`send_steering_raw_message`) |
| `vcu_set_parameter` (`0xC9`) | `senders: [vcu]` | **Received** by VCU (`set_parameter`); sent from a laptop |

Also, `messages.yaml` / `messages.schema.json` does not yet have a `receivers:` field or multi-bus / gateway routing declarations.

---

## 4. Concrete Bugs in the Current Implementation

### 4.1 Syntax error in staged Python codec
* **Where:** `protocols/can/python/ksu_can/__init__.py` (lines 130–134)
* **Issue:** Duplicate/corrupted method signature fragment (`| None:` + second docstring) inside `Message.decode` causes an immediate `SyntaxError` on import.

### 4.2 `uint64_t` signals (33–63 bits, or unsigned with positive offset) wrap instead of saturating and drop `offset`
* **Where:** `protocols/can/gen_tool/codec.py` (`field_type`, `_encode_field`, `_decode_field`), `protocols/can/codec/ksu_can_core.hpp` (`encode_unsigned64`)
* **Issue:** `field_type()` picks `uint64_t` for *any* unsigned whole-valued signal with `hi >= 2^32` (e.g., 40-bit unsigned, or 32-bit unsigned with `offset: 100`).
  * `_encode_field` routes all `uint64_t` fields to `encode_unsigned64`, which does `return value & mask(s.length);` — **wrapping instead of saturating** and **ignoring `s.offset`**.
  * `_decode_field` returns raw `bits` — **also ignoring `s.offset`**.
* **Why tests missed it:** Today's only `uint64_t` signals are 64-bit with `offset: 0`, and `test_codec.cpp`'s `parse_u64` calls `std::strtoull`, which clamped `hi + 1000` to `ULLONG_MAX` during text parsing before `encode_unsigned64` was ever called.

### 4.3 C++17 Undefined Behavior for 64-bit signed signals
* **Where:** `protocols/can/codec/ksu_can_core.hpp` (`raw_min`, `raw_max`)
* **Issue:** `-(int64_t(1) << (s.length - 1))` and `(int64_t(1) << (s.length - 1)) - 1` invoke signed left-shift overflow UB in C++17 when `s.length == 64`, and `-INT64_MIN` is signed overflow UB even in C++20.
* **Fix:** Special-case `s.length == 64` to return `INT64_MIN` / `INT64_MAX` (or shift in `uint64_t`).

### 4.4 Three inconsistent definitions of multiplexer matching (plus C++/Python state divergence)
* **Where:** `ksu_can_core.hpp` (`present`), `codec.py` (`encode`/`decode`), `ksu_can/__init__.py` (`encode`, `Rx.on_frame`)
* **Issue:**
  * `ksu_can_core.hpp`'s `present()` compares `mux_ids` against **raw unsigned** bits (`get_raw`).
  * `codec.py` compares against the **decoded physical field** (signed + offset, or even `double`).
  * `ksu_can/__init__.py` compares against **raw signed** bits (no offset).
  * In `Rx`, C++ mutates `rx.msg` in place—creating a mixed struct of signals from different mux groups with no per-group freshness—whereas Python replaces `rx.values` with only the active mux group's signals.

### 4.5 Suspected pre-existing wire-layout bug in `vectornav_state` skipped by tests
* **Where:** `protocols/can/spec/messages.yaml` (`vectornav_state`), `protocols/can/gen_tool/tests/test_vehicles.py` (`test_signals_fit_their_frame`)
* **Issue:** `vectornav_state.inertial_navigation_state` is declared `bits: 0+16, byte_order: big`. In DBC Motorola numbering, bit `0` is the **LSB of byte 0**, so a 16-bit big-endian signal starting at bit 0 spans **byte 0 bit 0, all of byte 1, and byte 2 bits 7..1** (almost certainly meant to be `7+16` or little-endian `0+16`).
* **Why tests didn't flag it:** `test_signals_fit_their_frame` explicitly skips big-endian signals (`if sig.get("byte_order") != "big":`), and `spec.py` performs no overlap/bounds validation itself during codegen.

### 4.6 Cross-language parity & test-vector blind spots
* **Python `_round` IEEE-754 bug:** `ksu_can/__init__.py`'s `math.floor(abs(x) + 0.5)` disagrees with C's `std::round` on `0.49999999999999994` (`math.nextafter(0.5, 0.0)`) and odd floats near `2^52`.
* **Backwards timestamp divergence:** When `now_ms < heard_ms`, C++ `uint32_t` underflow marks `Rx::fresh()` as `false`, whereas Python's signed `int` subtraction evaluates `<= stale` as `true`.
* **Missing vector categories:** `vectors.py` only emits raw-grid round-trip (`R`) and saturation (`E`) vectors. It does **not** emit non-grid rounding vectors (halfways, negative halfways, `NaN`, `±Inf`) or E2E protection vectors (valid CRC/counter, bad CRC, repeated counter, skipped counter, short frame, non-zero unused bits) as promised in `DESIGN.md`.
* **No `scale == 0` check:** Neither `messages.schema.json` nor `spec.py` forbids `scale: 0`.

---

## 5. Embedded Runtime, Operational, & Hygiene Concerns

* **Thundering-herd TX bursts:** `Tx<M>::due()` sets `next_ms_ = now_ms` on first call for every periodic message, synchronizing all 10 ms, 50 ms, 100 ms, and 1 s messages onto the exact same tick (`t = 0, 100, 200...`). Support per-message phase offsets (`phase_ms`) to spread TX mailbox load.
* **TX failure vs counter/schedule desync:** `Tx::due()` advances `next_ms_` before transmit succeeds, and `Tx::encode()` increments `counter_` even if the CAN TX mailbox is full and drops the frame—consuming receiver `kMaxLost` headroom.
* **ISR tearing hazard (Open Question #6):** Mutating `comms.tx.<msg>.<field>` from the main loop while a timer ISR runs `comms.poll()` causes torn multi-field (and `double` on 32-bit MCU) frames unless double-buffered or snapshotted atomically.
* **MCU flash/CPU overhead:**
  * `detail::position()` for big-endian signals runs an $O(\text{length})$ loop inside `get_raw`/`set_raw`'s $O(\text{length})$ loop = $O(\text{length}^2)$ (~500 iterations per 32-bit DTI signal).
  * `ksu_can.hpp` bundles test-vector reflection (`get`, `set` pulling `<cstdlib>`/`strtod`/`strtoll`, `exact`, `get_bits`, `by_name`, `visit` instantiating a template over ~100+ structs) and full `SignalDef` string tables into the single header included by firmware. Split reflection/test helpers into a separate header (`ksu_can_reflect.hpp`) and consider direct bit-ops in generated `encode`/`decode`.
* **Capture verification (`verified: true`) false confidence:** Checking ID, length, and rate against a candump does not verify signal bit layout, endianness, signedness, or scaling, and breaks on event-driven frames or EEPROM-configurable vendor broadcast rates.
* **Version heartbeat needs an immutable wire contract:** The spec hash must hash the **canonical wire layout** (not spec file text/comments), and the heartbeat frame's own ID and bit layout must be permanently frozen across major versions so mismatched nodes can still decode each other's version.
* **UDS competition lockouts (`> 80 kW`):** A YAML flag alone cannot enforce FSAE EV.3.3.1; specify the actual enforcement mechanism (volatile-only override reset on boot, diagnostic session / security access, or compile-time competition build flag).
* **Inconsistent units:** `messages.yaml` mixes `N*m` / `Newton-meters`, `C` / `Celsius`, `Percentage`, `bool`, and has `unit: seconds` on `acu_imd_pwm_duty` (a duty cycle). Enforce a canonical unit vocabulary if the spec is meant to be meaning-first.
* **Repo hygiene:** `protocols/can/python/ksu_can.egg-info/` build artifacts are staged in git, and `protocols/can/gen_tool/codec.new` is an empty leftover file.

---

## 6. Recommended Priority Order

1. **Immediate correctness fixes (before completing Step 4):**
   * Fix the `SyntaxError` in `protocols/can/python/ksu_can/__init__.py`.
   * Fix `encode_unsigned64` / `_decode_field` (offset + saturation), C++17 UB in `raw_min`/`raw_max`, `used[8]` → `used[M::kLength]`, Python `_round`, and `scale == 0` / big-endian bounds validation.
   * Unify multiplexer matching semantics across C++ core, C++ codegen, and Python.
   * Check `vectornav_state.inertial_navigation_state` (`0+16`, big-endian) against actual VectorNav frames/logs.
   * Remove staged `ksu_can.egg-info/` and empty `gen_tool/codec.new`.
2. **Fix the E2E runtime so `PiSupervisor` can actually use `Rx<M>`:**
   * Add `INIT`/`SYNC` confirmation (no single-frame acceptance after silence), latched fault state, non-poisoning counter handling, exact-length & unused-bit enforcement, and spec-driven `max_lost` / debounce parameters.
   * Validate CRC/counter signal alignment, width, signedness, and scale/offset in `spec.py`.
   * Add shared E2E and non-grid rounding vectors to `vectors.py`.
3. **Model real buses and gatewaying before per-node codegen:**
   * Represent all 3 physical buses and VCU gateway forwarding rules in `cars.toml`, extend collision checking to effective per-bus traffic (including forwarded `DAQ` frames), and audit `bus:` / `senders:` / `receivers:` in `messages.yaml`.
4. **Revise `DESIGN.md` before Steps 6–7 lock in wire v2 / CAN FD:**
   * Move E2E headers to **byte 0** (fixed prefix) and include full 29-bit ID + `extended` + `length` in the CRC.
   * Replace cross-sender sequential ID derivation with either structurally partitioned IDs (`priority | sender | local_id`) or explicit IDs validated against bands/vendor reservations.
   * Replace `reserved: [old_name]` with explicit bit-width reservations, define `Decimal`-based width derivation + signed/offset + sentinel rules, specify exact CAN FD CRC/BRS/padding rules, and add static bus-load checking.
