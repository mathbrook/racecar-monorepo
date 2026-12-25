# The SIL VCU (sil/sil_main.cpp): the firmware's control logic as a Linux
# program on SocketCAN, for other repos' tests (ksu_daq's VM test runs the
# Pi's controller against it). The same sources and flags as `pio run -e
# sil`, built with plain gcc so it builds in the Nix sandbox:
#
#   nix build .#sil && ./result/bin/vcu-sil --healthy-ts
#   nix build .#sil-4wd_dti      # or .#sil-ng_4wd_dti
#
# Its OTA key is the dev key (keys/ota-dev.pub), as `pio run -e sil` has it.
# codec: protocols/can's `nix build .#codec`, every car's CAN codec (header-only).
{ lib, stdenv, codec, vehicle ? "rwd_emrax" }:

let
  # The vehicle's define (platformio.ini's [vehicle_<name>])
  define = {
    rwd_emrax = "VEHICLE_RWD_EMRAX";
    "4wd_dti" = "VEHICLE_4WD_DTI";
    ng_4wd_dti = "VEHICLE_NG_4WD_DTI";
  }.${vehicle};
  car = "${codec}/${vehicle}";

  # The libraries in lib/, with what PlatformIO leaves out of the native
  # build: ksu-fw-common's Arduino-only sources (scripts/native_skip_arduino.py)
  libs = [ "ksu-fw-common" "monocypher" "ota" "vcu_boot" "vcu_control" "vcu_sim" ];
in
stdenv.mkDerivation {
  pname = "vcu-sil-${vehicle}";
  version = "0";

  # Rooted at the repo so lib/ksu-fw-common, a symlink to ../../common,
  # and lib/ksu_devices, one to sim/devices, resolve inside the source
  src = lib.fileset.toSource {
    root = ../../..;
    fileset = lib.fileset.unions [
      ../include ../src ../sil ../lib ../keys/ota-dev.pub ../../common
      ../../../sim/devices
    ];
  };
  sourceRoot = "source/firmware/vcu";

  buildPhase = ''
    runHook preBuild

    # scripts/ota_key.py: the public key as a list of bytes
    key=$(tr -d ' \n' < keys/ota-dev.pub | sed 's/../0x&,/g; s/,$//')

    flags=(
      -Wall -Werror=return-type
      -fsanitize=address,undefined,float-cast-overflow
      -fno-sanitize-recover=all -fno-omit-frame-pointer
      -DAUTO_VERSION=0 -DFW_PROJECT_IS_DIRTY=0 -DFW_PROJECT_IS_MAIN_OR_MASTER=0
      -D${define} -DVCU_OTA_PUBLIC_KEY=$key
      -Iinclude -Isrc -I${car} -I${codec}/include
      ${lib.concatMapStringsSep " " (l: "-Ilib/${l}") libs}
      -Ilib/ksu_devices/include
    )

    # sim/devices (lib/ksu_devices): the models the SIL shares with the virtual car; its
    # library.json says which sources PlatformIO takes
    sources=(src/*.cpp sil/sil_main.cpp lib/ksu_devices/src/cascadia_cm.cpp lib/ksu_devices/src/acu.cpp)
    for l in ${lib.concatStringsSep " " libs}; do
      sources+=(lib/$l/*.c lib/$l/*.cpp)
    done

    # A Makefile, so the compiles run in parallel and any failure stops it
    objects=()
    {
      for s in "''${sources[@]}"; do
        [ -e "$s" ] || continue
        case "$s" in
          src/main.cpp | */logger.cpp | */gps.cpp) continue ;;
        esac
        o=obj/$(echo "$s" | tr / _).o
        objects+=("$o")
        echo "$o: $s"
        if [[ $s == *.c ]]; then
          printf '\t@mkdir -p obj && $(CC) -c %s $< -o $@\n' "''${flags[*]}"
        else
          printf '\t@mkdir -p obj && $(CXX) -c -std=gnu++17 %s $< -o $@\n' "''${flags[*]}"
        fi
      done
      echo "vcu-sil: ''${objects[*]}"
      printf '\t$(CXX) -fsanitize=address,undefined,float-cast-overflow $^ -o $@\n'
    } > Makefile
    make -j"''${NIX_BUILD_CORES:-1}" vcu-sil

    runHook postBuild
  '';

  installPhase = ''
    install -Dm755 vcu-sil $out/bin/vcu-sil
  '';

  meta = {
    description = "The KSU VCU's control logic on SocketCAN (${vehicle})";
    mainProgram = "vcu-sil";
    platforms = lib.platforms.linux;
  };
}
