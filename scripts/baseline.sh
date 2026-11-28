#!/usr/bin/env bash
# Baseline: run every verification from HANDOFF.md against fresh clones of the
# original repos (never their working trees), so later failures can be told
# apart from ones that already existed.
#
# usage: scripts/baseline.sh <workdir>   (clones and logs go under <workdir>)
set -uo pipefail

work=${1:?usage: baseline.sh <workdir>}
mkdir -p "$work/logs"
summary="$work/summary.tsv"
: >"$summary"

# Runs one check, logging to logs/<name>.log and appending name, result and
# seconds to summary.tsv. Never aborts the run.
check() {
  local name=$1 dir=$2; shift 2
  local start=$SECONDS rc
  echo ">>> $name"
  (cd "$dir" && "$@") >"$work/logs/$name.log" 2>&1
  rc=$?
  printf '%s\t%s\t%ss\n' "$name" "$([ $rc = 0 ] && echo PASS || echo "FAIL($rc)")" \
    $((SECONDS - start)) | tee -a "$summary"
}

for repo in ksu-ms-dbc kms-vcu ksu-fw-common ksu_daq ksu_nixos python-data-analysis; do
  [ -d "$work/$repo" ] || git clone -q --no-local "$HOME/dev/$repo" "$work/$repo"
  git -C "$work/$repo" log -1 --format="$repo %h %s" | tee -a "$work/heads.txt"
done

nixflags=(--accept-flake-config)

# dbc
d=$work/ksu-ms-dbc
check dbc-pytest "$d" nix develop "${nixflags[@]}" -c pytest -q gen_tool
check dbc-build "$d" nix build "${nixflags[@]}" .#default -o result
(cd "$d" && find -L result -name '*.dbc' -exec sha256sum {} + | sort -k2) >"$work/dbc-hashes.txt"

# vcu
d=$work/kms-vcu
check vcu-pio-test "$d" nix develop "${nixflags[@]}" -c pio test -e native
check vcu-pio-teensy "$d" nix develop "${nixflags[@]}" -c pio run -e teensy41
check vcu-sil "$d" nix build "${nixflags[@]}" .#sil -o result-sil
check vcu-e2e "$d" nix develop "${nixflags[@]}" -c tools/run_e2e.sh tools/sil

# daq: every x86_64 check, one at a time to keep memory in bounds
d=$work/ksu_daq
mapfile -t daq_checks < <(nix eval "${nixflags[@]}" --json "$d#checks.x86_64-linux" \
  --apply builtins.attrNames | tr -d '[]"' | tr ',' '\n')
for c in "${daq_checks[@]}"; do
  check "daq-$c" "$d" env -u LD_LIBRARY_PATH nix build "${nixflags[@]}" ".#checks.x86_64-linux.$c" --no-link
done

# nixos
d=$work/ksu_nixos
check nixos-virtual "$d" env -u LD_LIBRARY_PATH nix build "${nixflags[@]}" .#virtual --no-link
for b in pi5 orin-nx xavier-nx; do
  check "nixos-$b" "$d" nix build "${nixflags[@]}" --option extra-platforms i686-linux \
    ".#packages.aarch64-linux.$b" --no-link
done

# analysis
d=$work/python-data-analysis
check analysis-pytest "$d" nix develop "${nixflags[@]}" -c pytest -q

echo; cat "$summary"
