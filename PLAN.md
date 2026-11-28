# Monorepo plan

Drafted 2026-11-28 from HANDOFF.md plus a read-only survey of the six repos, the KSU-MS org
and the other Claude sessions. Nothing has been cloned, built or published yet.

## What the survey found

**Live work.** Three sessions are partway through work. All three hit the usage limit at about
14:40 and are idle until 17:40.

| Repo (branch) | HEAD | Uncommitted | In progress |
|---|---|---|---|
| kms-vcu (`ota-sil`) | 22d236b, pushed | 5 tracked files modified, plus `sim_inputs.hpp` and `test_external.py` | `vcu-sil --external` mode. Its new e2e test hangs: `Sil.wait_for` has no timeout |
| ksu_daq (`cpp-logger`) | db20c29, pushed | none | Hub cars, plus `--track <name>` instead of a full path. Waiting for kmslap to commit before re-exporting |
| python-data-analysis (`master`) | e2296c2, **3 commits not pushed** | `export_plant.py`, `cli.py`, `test_drivetrain.py` | `export-plan` with hub and regen options; regen runs R1–R3 still going on the desktop |
| ksu-ms-dbc (`vcu-traction-pi`) | 277d164, pushed | none | |
| ksu_nixos (`multi-board`) | 926cddc, pushed | none | |
| ksu-fw-common (`main`) | 9100f85 (2025-06) | none | |

The untracked files are mostly PDFs, CSVs, zips, HANDOFF.md and INDEX.md. Some of them, such
as kms-vcu's `schematic/` and `tools/schematic/nets.json`, may be meant to be tracked.

**Consumers outside the six repos.** There are more than HANDOFF.md lists:
- **ksu-fw-common** is used as a PlatformIO dependency by **8CU, TCU, MDB, coneLogger and
  eveLogger** as well as VCU. The `KSU-MS/ksu-fw-common` repo has to keep working.
- **ksu-ms-dbc releases** are used by **8CU, TCU, AN1-tester (Cargo.toml) and VCU**. kms-cell-load
  only mentions them in its docs. Release download URLs include the repo name, so the releases
  have to keep coming from `KSU-MS/ksu-ms-dbc`.
- There's also a **`KSU-MS/python-data-analysis`** (it has `parser_utils/download_latest_dbc_from_releases.py`),
  as well as `mathbrook/python-data-analysis`. I need to know which one is canonical.

**Tools.** `git-filter-repo`, `git-lfs` and `pio` aren't on the PATH. I'll use `nix shell
nixpkgs#git-filter-repo` and the vcu devshell.

## Approach: the import is conservative, the restructuring isn't

You said there's more consolidation to come and that we're designing for the next car, so
the current layout isn't sacred. The plan has two halves:
- **Import (phases 0–2): keep it faithful.** Bring the history across and check that
  everything still builds. That's the safety net, so that later breakage shows up as a
  regression and isn't confused with import damage. It's cheap, and it's what lets the
  live sessions move over.
- **After that (phase 3 onward): restructure freely.** Phase 3 below is the minimum
  rewiring. Bigger changes are all fair game once the baseline is green:
  - one root flake with one nixpkgs (the "don't unify" rule only covers the import);
  - a shared `can/` codegen used by firmware, daq and analysis, which retires the dbcc
    container and the tarball releases;
  - a `firmware/` tree that also takes in 8CU, TCU and MDB;
  - dropping the legacy Python logger and `analysis/legacy`.
- **Still binding:** the car-side consumers outside the repo (8CU, TCU, MDB, AN1-tester and
  so on keep using the DBC releases and fw-common) until they move in or the next car
  replaces them.

## Phases

### 0. Decisions and baselines (no monorepo yet)
- Get answers to the questions at the end.
- **Baseline every check against fresh clones of the original repos**, never their working
  trees: the full verification list from HANDOFF.md. Record pass or fail, the times, and the
  sha256 of every generated DBC. A failure afterwards can then be blamed on the import or
  on something that was already broken.

### 1. Scripted import (`scripts/import.sh`, safe to re-run)
For each repo, the script:
`git clone --no-local ~/dev/<repo>`, then `git filter-repo --to-subdirectory-filter <dir>
--tag-rename '':'<dir>/'`, then renames every branch to `<dir>/<branch>`, then
`git merge --allow-unrelated-histories` of the active branch into `main`.
- It's a script, not a one-off, because **the source repos keep moving**. A rehearsal now,
  then the same script at cutover (phase 6).
- It prints each repo's uncommitted and untracked files rather than committing them.
- After import: a secret scan (gitleaks or trufflehog via nix) over the whole history,
  allowing only `vcu/keys/ota-dev.key`.

### 2. Every project builds in place
Phase 1 changes nothing else. Each subdirectory keeps its own flake, nixpkgs pin, PlatformIO
and uv setup. Run the phase 0 checks again from inside the monorepo and compare: the DBC
hashes must match exactly. Then add a thin root `flake.nix` that only re-exports each
subflake's checks and devshells.

### 3. Rewire the links one at a time, checking after each
1. **fw-common:** diff `vcu/lib/ksu-fw-common` against `fw-common/` (`can_tools.{cpp,hpp}`
   differ, and the copy has a README). Merge the edits into `fw-common/`, then point vcu at it
   with `lib_extra_dirs` and delete the copy. Run `pio test -e native` and `pio run -e teensy41`.
2. **daq ← dbc, daq ← vcu:** change `can_pkg_flake` and `kms-vcu` to `path:../dbc` and
   `path:../vcu`. Keep the separate nixpkgs pins (no `follows`). See what `flake.lock` records,
   and that an edit in `dbc/` actually invalidates daq. Run every `checks.x86_64-linux.*`,
   including `vm-test`.
3. **nixos ← dbc, nixos ← daq:** the same change, then `.#virtual` and the three aarch64
   boards on the remote builder.
4. **analysis → daq:** make the default output paths of `kmslap export-*` repo-relative
   (`../daq`). The outputs stay committed. Re-exporting with CasADi 3.8.2 should leave
   `git diff` empty.
5. **vcu ← dbc `can_lib`:** keep using the release tarball for now. Building it in-tree
   (bringing the dbcc container step into nix) is a separate, later step.

### 4. CI
- One workflow per project with `paths:` filters, ported from the current ones.
- A `dbc-consumers` workflow that runs when `dbc/**` changes and builds dbc, daq checks and nixos `virtual`.
- **No outward releases or mirrors** (decision 6). The vcu can keep downloading the existing
  `vcu-traction-pi-156` tarball, which stays up on the old repo, until `can_lib` is generated
  in-tree. Generating it in-tree now comes early, because nothing else needs the releases.
- Nothing in the repo now can run the VM test (KVM) or the aarch64 nixos checks. Either a
  self-hosted runner or leave them manual for now.

### 5. Large data in analysis
This is your choice (see question 2). If it's LFS: `git lfs migrate import --include=
'analysis/cardata/**,analysis/legacy/*.ipynb'` runs on the monorepo before it's published,
so only the new repo's history is rewritten.

### 6. Cutover with the live sessions
This is the hard part, because three sessions are mid-feature.
1. Wait until each session reaches a commit point, and you commit or discard what's left
   (kms-vcu's external-car mode, kmslap's `export-plan`). Nothing gets stashed for them.
2. Re-run `scripts/import.sh` and phases 2 and 3 (scripted by then) on the new HEADs.
3. Write a handoff for each session. New sessions start in `racecar-monorepo/<dir>`, and the
   old working trees become read-only.
4. Publish to `mathbrook/racecar-monorepo` only once you say so. The old repos aren't touched.

### 6b. Hardware
After the import, one commit copies `~/dev/kms-vcu/schematic/` (Altium: 6 SchDoc, PrjPcb,
PcbDoc, Cam and a zip, 34 MB; never tracked, so there's no history to keep) into
`hardware/vcu/`. The binary Altium files go in LFS.

### 7. The demo
On a throwaway branch, change one DBC signal and show that one commit rebuilds and tests dbc,
then daq, then nixos. Don't merge it.

## Decisions (2026-11-28)
1. **Home:** the user's personal GitHub, `mathbrook/racecar-monorepo`. Publish only after verification
   and an explicit go-ahead. `mathbrook/python-data-analysis` is the canonical one.
   **Every repo imports from the local clones' active branches**, which hold the real
   progress, not from the stale `main`/`master` on GitHub. Local-only branches come too.
2. **Data:** Git LFS for `cardata/` and the big notebooks.
3. **Scope:** `data_offload_app`, `kms-cell-load`, 8CU, TCU and MDB join later, not in the
   first import.
4. **Directory names:** layer-based, as below (confirmed).
5. **Old repos:** left completely alone. No archive, no pointer, no mirror.
6. **KSU-MS:** this is the user's own project now. No releases go to `KSU-MS/ksu-ms-dbc` and
   no mirror pushes go to `KSU-MS/ksu-fw-common`. Whatever the org's other boards depend on
   stays where it is, untouched.

### Proposed layout
```
protocols/can/    ksu-ms-dbc: CAN database and code generation (everything depends on it;
                  later protocols/proto/ for zeromq + protobuf messages of the autonomy stack)
firmware/vcu/     kms-vcu
firmware/common/  ksu-fw-common    (8CU, TCU, MDB later as firmware/<board>/)
software/daq/     ksu_daq          (car-computer apps; free to split up later)
software/os/      ksu_nixos
analysis/         python-data-analysis (kmslap)
hardware/         board designs: the VCU's Altium source (now untracked in kms-vcu/schematic/,
                  34 MB, via LFS), kms-cell-load's KiCad boards later
```
