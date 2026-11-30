# The autonomy stack. The build runs the unit tests and the smoke test (the stack's
# heartbeats recorded, replayed and recorded again, the two recordings the same).
{ lib, stdenv, cmake, pkg-config, protobuf, cppzmq, zeromq, libsodium, spdlog, gtest, lz4, zstd, mcap-cpp, mcap-cli, jq
, protos, revision ? "unknown" }:

stdenv.mkDerivation {
  pname = "ksu-autonomy";
  version = "0";

  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions [
      ../CMakeLists.txt
      ../include
      ../src
      ../apps
      ../tests
    ];
  };

  nativeBuildInputs = [ cmake pkg-config protobuf mcap-cli jq ];
  # libsodium: zeromq's CMake config links it into the programs, and without it here its
  # directory never reaches their RUNPATH
  buildInputs = [ protobuf cppzmq zeromq libsodium spdlog gtest lz4 zstd mcap-cpp ];

  cmakeFlags = [
    "-DKSU_AUTONOMY_PROTO_DIR=${protos}"
    "-DKSU_AUTONOMY_REV=${revision}"
    "-DKSU_AUTONOMY_WERROR=ON"
  ];

  doCheck = true;

  meta = {
    description = "KSU's driverless stack";
    mainProgram = "ksu_autonomy";
    platforms = lib.platforms.linux;
  };
}
