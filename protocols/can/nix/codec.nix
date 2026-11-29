# The C++ codec for every car (gen_tool/codec.py), with the test vectors every
# implementation replays (gen_tool/vectors.py):
#   include/ksu_can_core.hpp     the hand-written core
#   <car>/ksu_can.hpp            the car's messages
#   <car>/vectors.txt
{ lib, stdenv, python313 }:

stdenv.mkDerivation {
  name = "ksu-can-codec";
  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions [ ../gen_tool ../spec ../codec ];
  };
  nativeBuildInputs = [ (python313.withPackages (ps: [ ps.cantools ps.pyyaml ])) ];
  installPhase = ''
    mkdir -p $out/include
    install -m644 codec/ksu_can_core.hpp $out/include/
    python3 -W ignore gen_tool/codec.py --out $out
    python3 -W ignore gen_tool/vectors.py --out $out
  '';
}
