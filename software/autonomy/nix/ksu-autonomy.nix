# The autonomy stack. withLidar: the LiDAR cone detector too, on PCL (the sim's build, big-sim); the
# default (the Pi, the Orin) leaves PCL out. The build runs the unit tests and the smoke test (the stack's
# heartbeats recorded, replayed and recorded again, the two recordings the same).
{ lib, stdenv, cmake, pkg-config, protobuf, zenoh-c, zenoh-cpp, spdlog, gtest, lz4, zstd, mcap-cpp, mcap-cli, jq
, eigen, kalman, pcl, withLidar ? false
, nlohmann_json, tomlplusplus, ksu_can_codec
, protos, daq, devices, revision ? "unknown" }:

stdenv.mkDerivation {
  pname = "ksu-autonomy" + lib.optionalString withLidar "-lidar";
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
  buildInputs = [ protobuf zenoh-c zenoh-cpp spdlog gtest lz4 zstd mcap-cpp nlohmann_json tomlplusplus eigen kalman ]
    ++ lib.optional withLidar pcl;

  cmakeFlags = [
    "-DKSU_AUTONOMY_PROTO_DIR=${protos}"
    "-DKSU_DAQ_DIR=${daq}"
    "-DKSU_DEVICES_DIR=${devices}"
    "-DKSU_CAN_CODEC_DIR=${ksu_can_codec}"
    "-DKSU_AUTONOMY_REV=${revision}"
    "-DKSU_AUTONOMY_WERROR=ON"
    (lib.cmakeBool "KSU_AUTONOMY_LIDAR" withLidar)
  ];

  doCheck = true;

  meta = {
    description = "KSU's driverless stack";
    mainProgram = "ksu_autonomy";
    platforms = lib.platforms.linux;
  };
}
