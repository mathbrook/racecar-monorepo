#!/usr/bin/env bash
# eda.sh TOOL '{json args}': call one eda-agent MCP tool over HTTP (token never printed)
set -euo pipefail
U=${EDA_URL:-http://100.98.180.64:8767/mcp}
if [ -n "${EDA_TOKEN_FILE:-}" ] && [ -r "$EDA_TOKEN_FILE" ]; then H="Bearer $(tr -d '\r\n' < "$EDA_TOKEN_FILE")"
else H=$(jq -r '.mcpServers["eda-agent"].headers.Authorization' ~/.claude.json); fi
T=$(mktemp)
curl -s -m 30 -D "$T" -o /dev/null -X POST $U -H "Authorization: $H" -H 'Content-Type: application/json' -H 'Accept: application/json, text/event-stream' \
  -d '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"eda.sh","version":"0"}}}'
S=$(grep -i mcp-session-id "$T" | cut -d' ' -f2 | tr -d '\r'); rm -f "$T"
c() { curl -s -m "${TIMEOUT:-300}" -X POST $U -H "Authorization: $H" -H "mcp-session-id: $S" -H 'Content-Type: application/json' -H 'Accept: application/json, text/event-stream' -d "$1"; }
c '{"jsonrpc":"2.0","method":"notifications/initialized"}' >/dev/null
c "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"$1\",\"arguments\":${2:-{\}}}}" | sed -n 's/^data: //p' | jq -r '.result.content[]?.text // ., .error // empty'
