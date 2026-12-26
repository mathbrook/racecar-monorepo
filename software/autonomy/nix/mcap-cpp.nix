# Foxglove's MCAP library for C++ (MIT): header-only, reads and writes. nixpkgs has only
# the CLI. Compile it into one file with MCAP_IMPLEMENTATION; it needs lz4 and zstd.
{ stdenvNoCC, fetchFromGitHub }:

stdenvNoCC.mkDerivation rec {
  pname = "mcap-cpp";
  version = "2.1.2";

  src = fetchFromGitHub {
    owner = "foxglove";
    repo = "mcap";
    rev = "releases/cpp/v${version}";
    hash = "sha256-yh+YAtNVGcbt1lw/6SIbVP1d3dog7aYKb7bwYUWnbYY=";
  };

  dontBuild = true;
  installPhase = ''
    mkdir -p $out/include
    cp -R cpp/mcap/include/mcap $out/include/
  '';
}
