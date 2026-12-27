# The codec against its vectors, every car: builds codec/test/test_codec.cpp with each
# car's header (warnings as errors, as the firmware builds) and runs it.
# Then the on-board links' packets (codec/test/test_link.cpp).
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
    # The on-board links' packets (ksu_link.hpp): car-independent, a real command frame through them
    $CXX -std=c++17 -O1 -Wall -Wextra -Werror -I ${codec}/include -I ${codec}/rwd_emrax \
      codec/test/test_link.cpp -o test_link
    ./test_link
  '';
  installPhase = "touch $out";
}
