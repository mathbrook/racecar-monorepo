# Handoff: kms-vcu (becomes `firmware/vcu/`), frozen 2026-11-28

Branch `ota-sil` (PR #4 → `new-vcu`). Last commit `1789343` "WIP: drive the
SIL from outside", **committed locally but NOT pushed**: the push failed with
`Bad owner or permissions on /home/matty/.ssh/config`. That file is a
home-manager symlink into `/nix/store`, and OpenSSH rejects it. Fix that, then
run `git push origin ota-sil` from `~/dev/kms-vcu`. `origin/ota-sil` stops at
`22d236b`.

The full project state (what's built, the long TODO list, hardware decisions
still to confirm) is in `kms-vcu/HANDOFF.md`, which is untracked; read that
next. This file covers only the last piece of work and the loose ends.

## The SIL driven from outside (`vcu-sil --driver IF`)

The request called this "`--external` mode". The flag in the code is
`--driver`.

Goal: a closed-loop virtual car (or a gamepad, or a test) drives the SIL VCU
the way a car would. Nothing is faked on CAN: run it without `--healthy-ts`,
and the ACU, inverter and dash come over the vcan buses. The non-CAN inputs
(the ADS1018's APPS1/APPS2/brake/steering and the BSPD sense lines) come on a
separate bus, `vcan_sim`, so they can't be mistaken for car traffic.

Done (in `1789343`):
- `lib/vcu_sim/sim_inputs.hpp` holds the protocol and the `SimInputs` class.
  - `0x700` SIM_DRIVER_INPUTS: throttle and brake as 0..10000 of their
    travel, through the firmware's calibration; raw steering counts; bit 0 of
    byte 6 trips the BSPD.
  - `0x701` SIM_RAW_INPUTS: raw ADC counts for each channel, for faking wiring
    faults.
  - The last frame received is the one in force. After 500 ms of silence the
    pedals read released.
- `sim_car.hpp`: the BSPD's sense values are now fields on `Car` instead of a
  hard-coded `update_bspd(0,0,0)`.
- `sil/sil_main.cpp` has the `--driver IF` option. It prints `driver inputs
  heard` and `driver inputs lost, pedals released` when the inputs come and go.
- `vcan_sim` is added to `tools/sil/setup_vcan.sh`, `tools/run_e2e.sh` and the
  `BUSES` list in `conftest.py`.
- `tools/sil/test_external.py` has three e2e tests: driving, a driver that
  goes quiet, and raw counts with APPS1 unplugged (T.4.2.10).

Not done:
- **The e2e tests in `test_external.py` hang** (details in the next section).
  None of the three has passed yet.
- The `pio test -e native` and `native_4wd_dti` unit suites were not re-run
  after this change. There are no unit tests for `SimInputs` itself.
- `docs/` doesn't describe `--driver` or the `vcan_sim` protocol yet. The
  `--help` text and the header comment in `sim_inputs.hpp` are the only
  documentation.
- `nix/sil.nix` (`nix build .#sil`) was not rebuilt to check that the new
  header is picked up. It should be, since it sits in `lib/vcu_sim`, but this
  is unverified.
- Not used by any consumer yet: ksu_daq's VM test (`nix/vm-test.nix`) still
  runs `vcu-sil --daq vcan_ctl --healthy-ts`.

## The hanging e2e test

`Sil.wait_for` (`tools/sil/test_e2e.py:36`) checks a deadline, but it calls
`self.proc.stdout.readline()`, which blocks with no timeout. If the SIL is
alive but never prints the expected line, the call never returns, the deadline
check never runs again, and pytest hangs instead of failing. The likely
triggers in `test_external.py`:
- `sil.wait_for("driver inputs heard")` in `test_the_driver_drives_it`. The
  `driving` fixture runs the driver at 100 Hz from the start, so "heard" may
  already have been printed. If the fixture didn't consume it, it's still in
  the pipe. Otherwise it never comes again and the read blocks.
- Any test where the SIL stays up but goes quiet.

What I'd try next:
1. Make `wait_for` time out for real. Read stdout on a background thread into
   a `queue.Queue`, or into a list with a `threading.Condition`, and use
   `queue.get(timeout=remaining)`. `select` on the pipe plus a non-blocking
   read also works. Then a missing line fails with the output so far instead
   of hanging. This also covers the existing `test_e2e.py` callers.
2. Have `wait_for` search the lines already collected in `self.output` before
   reading more, so a line printed during the fixture (such as `driver inputs
   heard`) still counts.
3. Run with `pytest -x --timeout=30` (pytest-timeout) as a backstop.
4. Then see whether the three tests pass on their own merits. Unchecked so
   far: torque at 50 % = 0.5 × 240 within 3 %, and whether the raw-count fault
   sets torque to 0 within 0.3 s.

## Promises to other sessions

- **ksu_daq** (branch `cpp-logger`): the Pi side of the supervisor was handed
  over on 2026-11-28, with the DAQ bus at 1 Mbps (`docs/pi-supervisor.md`).
  kms-vcu provides the SIL as a flake package (`.#sil`, `.#sil-4wd_dti`) for
  their VM test. The `--driver`/`vcan_sim` input was meant as the hook for a
  ksu_daq plant (a virtual car closing the loop through the SIL), but it isn't
  pushed, isn't tested, and ksu_daq doesn't use it yet. Treat the `0x700` and
  `0x701` layouts as a draft until the e2e tests pass. I can't find anything
  more specific in the repos about what the plant needs.
- **ksu-ms-dbc**: the firmware pins prerelease `vcu-traction-pi-156`. Merging
  `vcu-traction-pi` and pinning a numbered release is still open.
- The "VCU OTA upgrades over CAN" session had no separate uncommitted changes
  in the tree. Everything in the working tree went into `1789343`.

## Known broken or untested

- `1789343` is not pushed (SSH config, see the top).
- The `test_external.py` e2e tests hang, and the `Sil.wait_for` bug above
  affects every SIL e2e test.
- Untested since the change: the unit suites, the nix SIL build, and the
  Renode e2e run.
- From `HANDOFF.md`: the BSE on J1.21 is not calibrated, and nothing has been
  tested on hardware (there's no Teensy).

## Open TODOs

The top of the list (the full list is in `kms-vcu/HANDOFF.md`):
1. Fix `Sil.wait_for`, get `test_external.py` green, and document `--driver`.
2. `kmslap mcap --torque-mode load`, for a replay log in the VCU's own split.
3. Regen from the Pi's per-motor torques (`0x011`).
4. The AMK KW26 inverter, then `4wd_amk` and the `awd_*` cars.
5. Regen on rwd_emrax, per-wheel TC on the hub cars, saving TC's learned
   values, and an OTA anti-rollback counter.

## Left untracked in kms-vcu on purpose

- `HANDOFF.md` and `kms-vcu-hub-motors-handoff.md` are working notes. Bring
  them into the monorepo's handoffs if wanted.
- `INDEX.md`, `teensy41-renode-refs.zip`, `IMXRT1060RM_rev3_annotations.pdf`,
  `IMXRT1060CEC_rev0_1.pdf`, `winbond_w25q64jvxgim.pdf`, `schematic41.png`:
  the Teensy 4.1 / i.MX RT1062 reference bundle for the Renode model.
- `FSAE_Rules_2027_V1.pdf`: the rules that `docs/requirements.md` cites.
- `schematic/` (34 MB): the Altium VCU rev5 project. `tools/schematic` reads
  it from `../../schematic`. The earlier schematic commit (`760694e`) left it
  out on purpose. Consider Git LFS in the monorepo.
- `tools/schematic/nets.json` is generated: `uv run netlist.py
  ../../schematic/*.SchDoc > nets.json` (`docs/hardware.md`).
