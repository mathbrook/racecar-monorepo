#!/usr/bin/env bash
# The binaries end to end, in a few seconds: the stack's heartbeats recorded, the recording
# replayed and recorded again, and the two recordings holding the same messages.
# Usage: smoke.sh KSU_AUTONOMY KSU_AUTONOMY_RECORD KSU_AUTONOMY_REPLAY
set -euo pipefail
stack=$1 record=$2 replay=$3
dir=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$dir"' EXIT

# Explicit loopback locators and no multicast: the sandbox may have none, and parallel runs
# mustn't find each other. A run name of its own as well
port=$((20000 + RANDOM % 20000))
run=smoke-$$

"$stack" --run "$run" --listen "tcp/127.0.0.1:$port" --no-scout --for 5 &
"$record" -o "$dir/a.mcap" --run "$run" --connect "tcp/127.0.0.1:$port" --no-scout --count 10 --for 6

"$replay" "$dir/a.mcap" --run "$run" --listen "tcp/127.0.0.1:$((port + 1))" --no-scout --wait 1.5 &
"$record" -o "$dir/b.mcap" --run "$run" --connect "tcp/127.0.0.1:$((port + 1))" --no-scout --count 10 --for 6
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
