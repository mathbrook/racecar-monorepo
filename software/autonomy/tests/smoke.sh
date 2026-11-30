#!/usr/bin/env bash
# The binaries end to end, in a few seconds: the stack's heartbeats recorded, the recording
# replayed and recorded again, and the two recordings holding the same messages.
# Usage: smoke.sh KSU_AUTONOMY KSU_AUTONOMY_RECORD KSU_AUTONOMY_REPLAY
set -euo pipefail
stack=$1 record=$2 replay=$3
dir=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$dir"' EXIT

"$stack" --pub "ipc://$dir/stack" --for 5 &
"$record" -o "$dir/a.mcap" --sub "ipc://$dir/stack" --count 10 --for 4

"$replay" "$dir/a.mcap" --pub "ipc://$dir/replay" --wait 0.5 &
"$record" -o "$dir/b.mcap" --sub "ipc://$dir/replay" --count 10 --for 4
wait

# The messages, without the times they were logged: those differ between the recordings
messages() { mcap cat "$1" --json | jq -c '{topic, sequence, data}'; }
mcap doctor "$dir/a.mcap"
messages "$dir/a.mcap" > "$dir/a.json"
messages "$dir/b.mcap" > "$dir/b.json"
n=$(wc -l < "$dir/a.json")
# Decoded, not just counted: the stack's heartbeats, through the schema the recorder wrote
[[ $(jq -s 'map(select(.data.node == "stack")) | length' "$dir/a.json") -eq 10 ]]
echo "recorded $n heartbeats, replayed and recorded $(wc -l < "$dir/b.json")"
[[ $n -eq 10 ]]
diff "$dir/a.json" "$dir/b.json"
echo "smoke: PASS"
