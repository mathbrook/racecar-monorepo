# The device models and their unit tests (Cascadia CM, ACU, the pack, wheel loads). Consumers
# build the same sources into their own programs (add_subdirectory); this is the models' own
# build and test, so a change here is checked without building a simulation.
{ lib, stdenv, cmake, gtest, tomlplusplus }:

stdenv.mkDerivation {
  pname = "ksu-devices";
  version = "0";

  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions [ ../CMakeLists.txt ../include ../src ../python ../tests ];
  };

  nativeBuildInputs = [ cmake ];
  buildInputs = [ tomlplusplus gtest ];

  doCheck = true;

  meta = {
    description = "KSU device models";
    platforms = lib.platforms.linux;
  };
}
