# The C++ codec for every car (gen_tool/codec.py), with the test vectors every
# implementation replays (gen_tool/vectors.py):
#   include/ksu_can_core.hpp     the hand-written core
#   include/ksu_link.hpp         the on-board links' packets (SPI and UART), the same frames
#   <car>/ksu_can.hpp            the car's messages
#   <car>/vectors.txt
#   <car>/car.dbc                the car's DBC, for tools that read one
#   <car>/runtime.json           its every, stale_after and protect, for the Python API
#   <car>/ksu_can.proto          the logger's protobuf schema (gen_tool/proto.py)
#   test/test_codec.cpp          the vectors' replay, for every implementation to build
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
    install -m644 codec/ksu_can_core.hpp codec/ksu_link.hpp $out/include/
    install -Dm644 codec/test/test_codec.cpp $out/test/test_codec.cpp
    python3 -W ignore gen_tool/codec.py --out $out
    python3 -W ignore gen_tool/vectors.py --out $out
    python3 -W ignore gen_tool/proto.py --out $out
    python3 -W ignore gen_tool/vehicles.py --out dbc >/dev/null
    for dbc in dbc/vehicles/car_*.dbc; do
      car=$(basename "$dbc" .dbc)
      install -m644 "$dbc" "$out/''${car#car_}/car.dbc"
    done
  '';
}
