#!/usr/bin/env bash
# The same run twice on the sim's clock (big-sim --fast) must be the same run: every event the
# plant logs, with its sim time (Ready, Go, Driving, the stop, laps, faults), and the scores
# (time, cones, stop distance), to the printed precision. Exits 0 if the two agree.
#
#   sim/determinism.sh --private --mission skidpad --check
#   BIG_SIM=./result/bin/big-sim sim/determinism.sh --laps 1     # on the vcan buses (CI)
#
# BIG_SIM is the big sim to run (default: nix run .#big-sim from here), with --fast and the
# arguments given.
set -euo pipefail

if [[ $# -eq 0 ]]; then
  echo "usage: [BIG_SIM=...] $0 BIG-SIM-ARGS... (e.g. --private --mission acceleration --check)" >&2
  exit 2
fi
if [[ -n ${BIG_SIM-} ]]; then
  big_sim=("$BIG_SIM")
else
  big_sim=(nix run "$(cd "$(dirname "$0")/.." && pwd)#big-sim" --)
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# The plant's lines, without the wall clock's stamps and without the run's own name and files
plant_events() {
  sed -n 's/^\[plant\] \[[^]]*\] \[[a-z]*\] //p' "$1" | grep -v -e 'big-sim-' -e 'recording to ' || true
}

statuses=()
for i in 1 2; do
  status=0
  KSU_BIG_SIM_DIR=$work/run$i "${big_sim[@]}" --fast "$@" >"$work/$i.log" 2>&1 || status=$?
  statuses+=("$status")
  plant_events "$work/$i.log" >"$work/$i.events"
  echo "run $i: exit $status, $(wc -l <"$work/$i.events") plant lines; $(grep -E 'PASS|FAIL' "$work/$i.events" | tr '\n' ' ')"
done

if [[ ${statuses[0]} != "${statuses[1]}" ]] || ! diff "$work/1.events" "$work/2.events"; then
  echo "NOT DETERMINISTIC: $*" >&2
  exit 1
fi
echo "deterministic: $*"
