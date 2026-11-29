# The codec against its vectors, every car: builds codec/test/test_codec.cpp with each
# car's header (warnings as errors, as the firmware builds) and runs it.
{ lib, stdenv, codec }:

stdenv.mkDerivation {
  name = "ksu-can-codec-test";
  src = lib.fileset.toSource {
    root = ../.;
    fileset = ../codec;
  };
  buildPhase = ''
    for dir in ${codec}/*/; do
      car=$(basename "$dir")
      case "$car" in include | test) continue ;; esac
      $CXX -std=c++17 -O1 -Wall -Wextra -Werror -I ${codec}/include -I "$dir" \
        codec/test/test_codec.cpp -o "test_$car"
      ./"test_$car" "$dir/vectors.txt"
    done
  '';
  installPhase = "touch $out";
}
