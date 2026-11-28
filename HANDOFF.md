# Handoff: build the KSU racecar monorepo

You're building one repository out of six. Everything below was true on 2026-11-28; check
anything you depend on before relying on it. Read this whole file before starting.

## Why

KSU Motorsports' car software is split across six repos that depend on each other through
pinned flake inputs, GitHub release tarballs and a vendored copy. One change to the DBC
(the CAN database) currently means committing and pushing in up to four repos, in order,
bumping a lock at each step. In one repo it should be one commit, tested by one CI. The
user wants to consolidate rather than add repos.

## The repos

All are on the laptop under `~/dev/`. The branch named is the active one (where the current
work is); it isn't always the default branch.

| Repo | Remote | Active branch (default) | What it is |
|---|---|---|---|
| `ksu-ms-dbc` | KSU-MS/ksu-ms-dbc | `vcu-traction-pi` (`main`) | Source of truth for CAN: `gen_tool/can_descriptor.json` and `gen_tool/vehicles.json` generate one DBC per vehicle; CI releases a C `can_lib` per vehicle as tarballs |
| `kms-vcu` | KSU-MS/VCU | `ota-sil` (`main`) | Teensy 4.1 VCU firmware (PlatformIO), OTA bootloader, a SIL build (`nix build .#sil`), Renode emulation, FSAE requirement tracing |
| `ksu-fw-common` | KSU-MS/ksu-fw-common | `main` | Small shared firmware library (CAN, ADC helpers). Vendored as a copy in `kms-vcu/lib/ksu-fw-common` (not a submodule, and that copy has local edits) |
| `ksu_daq` | KSU-MS/ksu_daq | `cpp-logger` (`master`) | Car computer software: C++ logger (MCAP + Foxglove), the controller, vehicle models, the BMS sim and plant (the virtual car); also the old Python logger |
| `ksu_nixos` | KSU-MS/ksu_nixos | `multi-board` (`master`) | NixOS for the car computers (Pi 5, Jetson Orin NX, Xavier NX) plus a QEMU `virtual` target; consumes ksu_daq and ksu-ms-dbc |
| `python-data-analysis` | **mathbrook**/python-data-analysis (the user's personal account) | `master` | kmslap: vehicle and lap simulation, analysis, battery-in-the-loop; exports parameters, the plant (CasADi C) and parity vectors into ksu_daq |

Sizes: kms-vcu `.git` 59 MB (only about 1 MB tracked; the rest of its working tree is local
PDFs, zips and `.pio` build output, which aren't tracked). python-data-analysis `.git`
87 MB, **269 MB tracked**, mostly `cardata/` CSVs (single files up to 29 MB) and
`legacy/batterySimTest.ipynb` (23 MB). The other four are small.

### How they depend on each other today

```
ksu-ms-dbc ──(flake input can_pkg_flake)──────────▶ ksu_daq
ksu-ms-dbc ──(flake input ksu-ms-dbc)─────────────▶ ksu_nixos
ksu-ms-dbc ──(GitHub release tarball, a tag)──────▶ kms-vcu  (platformio.ini: vcu-traction-pi-156;
                                                              kms-vcu/nix/sil.nix pins its hash)
kms-vcu    ──(flake input, packages.sil)──────────▶ ksu_daq  (VM test runs the SIL VCU)
ksu_daq    ──(flake input data_acq)───────────────▶ ksu_nixos
ksu-fw-common ──(copied into lib/)────────────────▶ kms-vcu
python-data-analysis ──(kmslap export-params / export-plant --out <ksu_daq>,
                        files committed into ksu_daq)──▶ ksu_daq  (vehicle_params/, plant/,
                                                                   tracks/, tests/vectors/)
python-data-analysis ──(cardata/mcap/build_vehicles.sh reads ksu-ms-dbc)
```

Nixpkgs pins differ: ksu_daq `nixos-26.05`; ksu_nixos follows nixos-raspberrypi's nixpkgs
(and jetpack-nixos keeps its own); kms-vcu and python-data-analysis `nixos-unstable`;
ksu-ms-dbc `nixpkgs-unstable`. **Don't unify them as part of the import.** ksu_daq
deliberately doesn't make kms-vcu follow its nixpkgs, because the SIL was tested on its own.

### Outside consumers (things that may break)

- `ksu-ms-dbc` releases: kms-vcu's `platformio.ini` (`vcu-traction-pi-156`), plus repos
  outside these six: `~/dev/kms-cell-load` references ksu-ms-dbc, and
  python-data-analysis's `legacy/parser_utils/download_latest_dbc_from_releases.py` pulls
  releases. Other boards' firmware may too. Keep a release flow that publishes the same
  artifact names, or change every consumer.
- `ksu_nixos` also uses `github:KSU-ms/data_offload_app`, a separate repo that's not in
  scope. Ask the user whether it joins.
- `ksu-fw-common`: check `~/dev` and the KSU-MS org for other firmware that uses it before
  you treat the vendored copy as the only consumer.

### CI today

- kms-vcu `.github/workflows/ci.yml`: PlatformIO tests (ASan/UBSan), firmware builds, OTA
  end-to-end in SIL and Renode, the requirements trace, and the Nix SIL packages.
- ksu-ms-dbc `release_lib.yml`: pytest, the DBC build, then dbcc (in a container image,
  `ghcr.io/mathbrook/ccoderdbc`) makes `can_lib` tarballs released per vehicle.
- python-data-analysis `ci.yml`: pytest (about 140 tests, about 2 minutes).
- ksu_daq `create_dbc_and_proto.yml`: the old Python flow.
- ksu_nixos: none. Its checks need an aarch64 builder.
- ksu_daq's real checks are `nix flake check`: five vehicle builds with unit tests, and an
  x86 NixOS VM test (logger, parity with the Python logger, chrony clock, controller vs the
  SIL VCU, BMS sim, plant). The VM test needs KVM.

## What to build

### Target layout (a proposal: confirm names with the user)

```
racecar-monorepo/
  flake.nix          root: devshells and an aggregate of every project's checks
  dbc/               ksu-ms-dbc
  vcu/               kms-vcu
  fw-common/         ksu-fw-common (then drop the copy in vcu/lib/, see below)
  daq/               ksu_daq
  nixos/             ksu_nixos
  analysis/          python-data-analysis
  .github/workflows/ one workflow per project, each with path filters
```

### Approach

1. **Import with history**, each repo into its subdirectory: `git filter-repo
   --to-subdirectory-filter <dir>` on a fresh clone, then merge into the monorepo with
   `--allow-unrelated-histories`.
   - **Tags will collide** (ksu-ms-dbc's release tags such as `vcu-traction-pi-156`).
     Prefix them, e.g. `dbc/vcu-traction-pi-156` (filter-repo `--tag-rename`).
   - **Branches:** bring every remote branch across, prefixed (`dbc/main`, `vcu/ota-sil`).
     The monorepo's main line should hold each project's *active* branch from the table,
     not its default. Ask the user if it's unclear.
   - Use **local** clones (`git clone --no-local ~/dev/<repo>`) so commits that aren't
     pushed yet come along. python-data-analysis has 3 unpushed commits right now. Only
     committed state comes across; check `git status` in each and tell the user about
     anything uncommitted rather than committing it yourself.
2. **Keep every project building and passing, in place, before you change anything.**
   Phase 1 is a pure import: each subdirectory keeps its own `flake.nix`, its own nixpkgs
   pin, its own PlatformIO and uv setup.
3. **Then rewire the cross-repo links, one at a time, verifying after each:**
   - ksu_daq's `can_pkg_flake` and `kms-vcu` inputs, and ksu_nixos's `ksu-ms-dbc` and
     `data_acq` inputs, become in-repo references. Nix 2.34 is installed: relative path
     inputs within the same repo work (`url = "path:../dbc"`, or a root flake that passes
     them). Check the lock behaviour.
   - The vendored `vcu/lib/ksu-fw-common` gets replaced by `fw-common/` (PlatformIO
     `lib_extra_dirs` or a symlink). Diff the copy against upstream first: the copy has
     local edits (`can_tools.cpp`, changed 2026-11-26) that have to survive.
   - kms-vcu's `can_lib` tarball: it can keep coming from releases at first (CI must still
     publish them from `dbc/`). Generating it in-tree from `dbc/` is the end state, but
     the dbcc step currently runs in a container image, so that's a separate step.
   - kmslap's exports (`kmslap export-params`, `kmslap export-plant --out <daq>`) become
     repo-relative. Keep the outputs committed: the C++ tests check against them, and
     they're generated with a specific CasADi (3.8.2).
4. **CI:** one workflow per project with `paths:` filters, plus a cross-project workflow
   for changes to `dbc/` (it should run everything that consumes the DBC). Keep the
   release job that publishes `can_lib` per vehicle, so outside consumers keep working.
5. **Large data (python-data-analysis):** don't silently drop or rewrite it. Present the
   choice to the user: Git LFS for `cardata/` and the big notebooks (history rewritten
   with `git lfs migrate`), leaving `cardata/` in its own repo, or keeping it as it is.

### Verification (each must pass, in the monorepo, before you report done)

- `dbc/`: `nix develop -c pytest -q gen_tool` and `nix build .#default`. The generated DBCs
  must be **byte-identical** to the ones built from the original repo.
- `vcu/`: `pio test -e native`, `pio run -e teensy41`, `nix build .#sil`,
  `tools/run_e2e.sh tools/sil` (it uses an unprivileged user and network namespace for
  vcan, and needs the `vcan` module loaded, which it is).
- `daq/`: every `checks.x86_64-linux.*`, including `vm-test`.
- `nixos/`: `nix build .#virtual` (x86), and the board systems
  `.#packages.aarch64-linux.{pi5,orin-nx,xavier-nx}` with `--accept-flake-config --option
  extra-platforms i686-linux`, so that all aarch64 work goes to the remote builder (local
  qemu builds of the Jetson sources fail). The mathbrook Cachix cache has most of it.
- `analysis/`: `nix develop -c pytest`.
- The point of all this: make a throwaway change to a DBC signal on a branch, and show
  that one commit rebuilds and tests dbc → daq → nixos (and vcu, once it builds `can_lib`
  in-tree). Don't merge it.

## Rules

- **Don't create, push to or rename anything on GitHub, and don't archive the old repos,
  without the user saying so.** Build the monorepo locally in `~/dev/racecar-monorepo`
  and ask before publishing. Which org and name (KSU-MS? python-data-analysis is under the
  user's personal account) is the user's call.
- **Don't touch the six original working trees.** Other Claude sessions are working in
  some of them right now with uncommitted changes (kms-vcu: 18 files, python-data-analysis:
  9). Clone from them; never check out, stash, reset or commit in them.
- **Secrets:** `vcu/keys/ota-dev.key` is a development signing key committed **on
  purpose** (see `keys/README.md`); leave it. Scan the imported history for anything else
  (tokens, other `*.key`) before publishing. Never print or commit the Cachix auth token.
- Don't include anything from `~/dev/mcx-monorepo`. It belongs to the user's employer.
- Commit messages end with the attribution line the harness gives you.

## Environment quirks on this laptop

- There's no `python3` on the host: use `nix shell nixpkgs#python3 -c ...` or a project's
  devshell.
- `du` is aliased to dust: use `command du`.
- The shell is zsh, so `$var` doesn't word-split: use arrays for argument lists.
- `LD_LIBRARY_PATH` is set system-wide (alsa/pipewire, built against a newer glibc) and
  breaks QEMU. ksu_nixos's launcher unsets it; do the same for anything QEMU-based.
- aarch64 builds go to a remote builder whose key is root-only by design. Don't change its
  permissions.
- Creating vcan interfaces needs root, or `unshare --user --map-root-user --net` (the vcan
  module is loaded).

## Questions to ask the user before or while you work

1. The repo's name and org, and whether python-data-analysis moves out of the personal
   account.
2. What to do with python-data-analysis's 269 MB of data (LFS, a separate repo, or as is).
3. Whether `data_offload_app` (and `kms-cell-load`) join.
4. Directory names, if the proposal above doesn't suit.
5. After it's verified: publish, then archive the old repos with a pointer, or keep them
   mirrored for a while?

## Where the work stands (context, not tasks)

Active work in these repos, so your import catches the current state:

- **ksu_daq `cpp-logger`:**
  - the C++ logger;
  - the controller (`ksu_daq_control`, the Pi's torque ceiling for the VCU's supervisor);
  - `ksu_daq_models` (kmslap's wheel loads and pack, bit-exact, with a Python module);
  - the BMS sim and the plant, which make up the virtual car: `nix run .#virtual-car`.
- **ksu_nixos `multi-board`:** the boards plus the QEMU `virtual` target.
- **kms-vcu `ota-sil`:** OTA, the Pi supervisor, the SIL package, and per-motor torques. An
  external-car SIL mode is pending: it lets the plant replace the SIL's fake car.
- **ksu-ms-dbc `vcu-traction-pi`:** 1 Mbps DAQ bus, the supervisor messages, per-cell BMS
  frames. It's ahead of `main` and hasn't merged.
- **python-data-analysis `master`:** the exporters (e2296c2).
