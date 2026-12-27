# One vehicle's CAN definitions as sources for the C++ logger: its DBC, its protobuf schema
# (protocols/can's ksu_can.proto, the one the Python logger used) as C++ classes and as a
# descriptor set, the CAN codec (protocols/can: ksu_can.hpp, every message typed), the
# generated decoders from frames to messages, and test vectors of what the Python logger
# made of sample frames.
{ lib, stdenv, can_pkg, ksu_can_codec, protobuf, python3, vehicle }:

let
  python = python3.withPackages (ps: [ ps.cantools ps.protobuf ]);
  codegen = lib.fileset.toSource {
    root = ../codegen;
    fileset = ../codegen;
  };
in
stdenv.mkDerivation {
  pname = "ksu-can-${vehicle}";
  version = "0";

  dontUnpack = true;

  nativeBuildInputs = [ protobuf python ];

  buildPhase = ''
    runHook preBuild
    cp ${can_pkg}/vehicles/car_${vehicle}.dbc car.dbc
    cp ${ksu_can_codec}/${vehicle}/ksu_can.proto .
    protoc --cpp_out=. --include_imports --descriptor_set_out=ksu_can.bin ksu_can.proto
    python ${codegen}/gen_decoders.py car.dbc ksu_can.proto .
    python ${codegen}/gen_test_vectors.py car.dbc ksu_can.bin decode_vectors.txt
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p $out/include $out/src $out/share
    cp ksu_can.pb.h ksu_can_decode.hpp $out/include/
    cp ${ksu_can_codec}/include/ksu_can_core.hpp ${ksu_can_codec}/include/ksu_link.hpp ${ksu_can_codec}/${vehicle}/ksu_can.hpp $out/include/
    cp ksu_can.pb.cc ksu_can_decode.cpp $out/src/
    cp car.dbc ksu_can.proto ksu_can.bin decode_vectors.txt $out/share/
    cp ${ksu_can_codec}/${vehicle}/vectors.txt $out/share/codec_vectors.txt
    # beside car.dbc, for the Python API (protocols/can/python: ksu_can.load(share/car.dbc))
    cp ${ksu_can_codec}/${vehicle}/runtime.json $out/share/
    cp ${ksu_can_codec}/test/test_codec.cpp $out/src/test_codec.cpp
    runHook postInstall
  '';
}
