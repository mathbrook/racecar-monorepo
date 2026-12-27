#!/usr/bin/env bash
# Run a Python command with build123d (OpenCascade) available, outside the locked kmslap
# environment: build123d's OCP/VTK wheels are big and need libGL/X11, so they're kept out
# of uv.lock and flake.nix. uv fetches them once into its cache (~300 MB); nix provides
# the system libraries the wheels link. Run from analysis/:
#
#   kmslap/accumulator/cad.sh -m kmslap.accumulator.cad cosmx 140 1 --out out/accumulator
#
# Without Nix: `uv run --no-project --with build123d==0.9.1 python ...` and your system's libGL.
set -euo pipefail
libs=$(nix build --no-link --print-out-paths nixpkgs#libGL nixpkgs#xorg.libX11 nixpkgs#xorg.libXrender \
       nixpkgs#xorg.libXext nixpkgs#fontconfig.lib nixpkgs#freetype nixpkgs#expat nixpkgs#zlib \
       nixpkgs#stdenv.cc.cc.lib | grep -Ev -- '-(man|dev|doc)$' | sed 's|$|/lib|' | paste -sd:)
export LD_LIBRARY_PATH="$libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PYTHONPATH="$PWD${PYTHONPATH:+:$PYTHONPATH}"
uv=$(command -v uv || echo "nix run nixpkgs#uv --")
exec $uv run --no-project --python 3.12 --with build123d==0.9.1 --with matplotlib==3.9.2 python "$@"
