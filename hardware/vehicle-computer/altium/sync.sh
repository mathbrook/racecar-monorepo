#!/usr/bin/env bash
# Copy the Altium project from the Windows desktop (where Altium runs) into this folder.
# Altium works on the desktop copy; run this, review `git status`, then commit.
# Usage: sync.sh [user@host]   (default: the desktop's WSL over Tailscale)
set -euo pipefail
host=${1:-mathewos@desktop-17id03o-2}
src="/mnt/c/Users/Mathewos/Documents/KSUAltium/Vehicle Computer/"
here=$(cd "$(dirname "$0")" && pwd)
# Altium's own clutter: local history, previews, logs, autosave and lock files
nix shell nixpkgs#rsync -c rsync -av --delete \
  --exclude 'History/' --exclude 'Project Logs for*/' --exclude '__Previews/' \
  --exclude 'Project Outputs for*/' --exclude '*.SchDocPreview' --exclude '*.PcbDocPreview' \
  --exclude '*.~*' --exclude '*.$$$' --exclude '*.LOCK' --exclude 'sync.sh' --exclude 'README.md' --exclude '.gitignore' --exclude '*.PrjPcbStructure' \
  -e 'ssh -F /dev/null -i ~/.ssh/id_ed25519' "$host:$src" "$here/"
