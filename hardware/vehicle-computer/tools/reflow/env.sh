# Machine settings. Defaults are for the desktop (Altium local, scripts run in WSL).
# W: this folder (tools, and work outputs: *.json, *.csv, pngs/, all git-ignored).
# EDA_URL / EDA_TOKEN_FILE: eda-agent's HTTP server and its token file (bin/eda.sh). With no token
# file, eda.sh falls back to ~/.claude.json's eda-agent Authorization header (the laptop setup).
export JQ=${JQ:-jq}
export PY=${PY:-python3}
export W=${W:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)}
export E=${E:-$W/bin/eda.sh}
export EDA_URL=${EDA_URL:-http://100.98.180.64:8767/mcp}
export EDA_TOKEN_FILE=${EDA_TOKEN_FILE:-"/mnt/c/Users/Mathewos/EDA Agent/workspace/http-token"}
# DESK: the Windows C: drive as seen here (/mnt/c on the desktop's WSL); empty = fetch with scp from DESK_HOST
export DESK=${DESK-/mnt/c}
export DESK_HOST=${DESK_HOST:-mathewos@100.103.248.89}
export D='C:\Users\Mathewos\Documents\KSUAltium\Vehicle Computer'
export P="$D\Vehicle Computer.PrjPcb"
# fetch C:\Users\Mathewos\Documents\NAME to a local path
fetch() { if [ -n "$DESK" ]; then cp "$DESK/Users/Mathewos/Documents/$1" "$2"; else scp -q -F /dev/null -i ~/.ssh/id_ed25519 "$DESK_HOST:/mnt/c/Users/Mathewos/Documents/$1" "$2"; fi; }
