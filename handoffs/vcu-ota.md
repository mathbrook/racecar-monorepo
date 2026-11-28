# Handoff: VCU OTA / SIL session ("VCU OTA upgrades over CAN")

Written 2026-11-28, stopping for the monorepo move.

## Where

- Repo `~/dev/kms-vcu` (GitHub KSU-MS/VCU), branch **`ota-sil`**, PR #4 into
  `new-vcu`. A proof of concept for the new-vcu owner. There's no Teensy
  hardware: everything is verified in the native tests, the SIL and Renode.
- Pushed up to **`22d236b`** (origin/ota-sil == local HEAD). CI was green
  through `dd1f2c8`; the runs for `77ec89c`, `137fcdf` and `22d236b` hadn't
  been checked when this was written.
- The long-form state and TODO list is `kms-vcu/HANDOFF.md` (untracked, read
  it first). Its docs: `docs/ota.md`, `docs/pi-supervisor.md`,
  `docs/regen.md`, `docs/vehicles.md`, `docs/hardware.md`,
  `docs/requirements.md`.

## OTA over CAN

Done and tested: UDS over ISO-TP on the DAQ bus, signed images (Ed25519,
dev key in `keys/`), A/B slots with a bootloader, trial boot and rollback.
Tested natively, in the SIL (`tools/sil/test_e2e.py`) and on the real
firmware in Renode (`renode/test_ota_e2e.py`). Still open: an anti-rollback
counter, a real signing key, and the bench checklist in `docs/ota.md` once
there's hardware.

## Done this session (all pushed)

- `dd1f2c8`: a non-blocking ADS1018 driver (`include/ads1018.hpp`). It saves
  ~2 ms per loop, and the 200 Hz torque command is no longer ~175 Hz. The
  Renode ADS1018 model enforces the conversion time, and the Renode ADC
  model is now C#.
- `fa8e629`: the BSE is read from J1.21 (ADS1018 AIN2, +-4.096 V).
  **Not calibrated**: `parameters.hpp` has APPS1's voltages. The wiring is
  assumed, and needs checking on the car.
- `695dd56`: the DAQ bus is 1 Mbps (decided).
- `77ec89c`: the SIL as a flake package, `nix build .#sil` /
  `.#sil-4wd_dti` (`nix/sil.nix`). The ksu_daq VM test uses it.
- `137fcdf`: Pi supervisor. After a silence the Pi re-earns control (500 ms),
  and a restarted controller's counter resyncs.
- `22d236b`: the Pi's per-motor torques (0x011) on the hub cars. Each motor
  is held to its limits and the total to the driver's request (EV.3.1.3).
  Drive only. Fixed with it: on the hub cars the 0x010 ceiling was capped
  at 240, and the fallback ramp ended at once. The fallback ramp is now
  `PI_FALLBACK_RAMP_MS`. The randomised EV.3.1.3 tests were near-vacuous;
  they now keep the Pi in control.

## Unfinished, uncommitted (in kms-vcu; the kms-vcu-c6 session commits the tree)

The SIL's external-car mode (`vcu-sil --driver vcan_sim`), asked for by the
ksu_daq session for its closed-loop virtual car:

- `lib/vcu_sim/sim_inputs.hpp` (new): frames on vcan_sim.
  - `SIM_DRIVER_INPUTS` 0x700: throttle and brake in 1/10000 of their
    travel, raw steering counts, and a BSPD-tripped bit.
  - `SIM_RAW_INPUTS` 0x701: raw APPS1, APPS2, brake and steering counts.
  - 500 ms of silence releases the pedals.
- `sil/sil_main.cpp`: the `--driver IF` option.
- `lib/vcu_sim/sim_car.hpp`: settable BSPD sense raws.
- `tools/sil/setup_vcan.sh`, `tools/run_e2e.sh`, `conftest.py`: `vcan_sim`
  added to the vcan setup.
- `tools/sil/test_external.py` (new): the SIL plus `renode/fakecar.py` plus a
  driver on vcan_sim.

State:
- **Builds.** The first test (the driver drives it) passes.
- **Bug, known cause, not fixed:** `test_a_driver_gone_quiet_releases_the_pedals`
  hangs. The "driver inputs lost" message is never printed, because
  `sil_main.cpp` compares `inputs.fresh(now)` before and after the receive
  within one tick. The fresh-to-stale change happens between ticks, so it's
  never seen. Fix: keep the last printed state in a variable. Also,
  `Sil.wait_for` blocks on `readline` with no timeout, which is why a missing
  line hangs rather than fails.
- The raw-counts test hasn't run yet (it comes after the hanging one).
- Not done yet:
  - a `--external` alias, which the ksu_daq launcher expects;
  - dash RTD/TC buttons in the 0x700 frame (byte 7), so the sim doesn't
    need a dash board;
  - a flag faking only the ACU's shutdown status and precharge (not
    `--healthy-ts`, which also fakes 0x6B1 and M167, and those clash with
    the BMS sim and the plant);
  - native tests for `SimInputs`;
  - docs.
- Without `--healthy-ts` the SIL fakes **nothing** on CAN. That's what the
  ksu_daq plant needs.

## Open questions for the ksu_daq session (unanswered)

- **Hub-car feedback the plant must send:** the VCU reads DTI 0x20 (ERPM,
  input voltage) and 0x21 (AC/DC current) per node. See `src/dti_hv500.cpp`
  and `sim_car.cpp`'s `hub_feedback`. AMK KW26 isn't written yet.
- **Commands the plant reads:** DTI 0x01 Set AC current (A peak), 0x08/0x09
  max AC (brake) current, 0x0A/0x0B max DC (brake) current, all in
  `src/dti_hv500.cpp`.

## Open TODOs (more in kms-vcu/HANDOFF.md)

- Regen from the Pi's per-motor torques.
- Per-wheel TC on the hub cars.
- Saving TC's learned values across power cycles.
- An OTA anti-rollback counter.
- `Periodic` drift: it reschedules from when it fired, not when it was due.
- AMK KW26.
- Regen on rwd_emrax.
- `kmslap mcap --torque-mode load`.
- On the car: BSE calibration and its J1.21 wiring, the pedal box's free
  travel, the DTI regen sign, and the 0x0B unit.
- Merge ksu-ms-dbc `vcu-traction-pi`; a real OTA signing key.
