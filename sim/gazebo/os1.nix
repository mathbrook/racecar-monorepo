# The OS1 rendered in Gazebo for the big sim (sim/AUTONOMY.md step 4): `ksu-gz-os1 TRACK.json`
# makes the track's world (gen_world.py) and runs Gazebo's server on it, headless, with the pose
# pipe (plugin/pose_pipe.cc) on fds 3 and 4. ksu_autonomy_gz_lidar starts it and is its Zenoh side:
#
#   ksu_autonomy_gz_lidar --clock gz --sensor $out/share/os1.toml ... -- $out/bin/ksu-gz-os1 TRACK.json
#
# big-sim --sensors rendered-lidar does that, given this package (KSU_GZ_OS1).
{ lib, stdenv, cmake, writeShellApplication, symlinkJoin, runCommand, coreutils, python3, rosPackages, gz }:

let
  jazzy = rosPackages.jazzy;
  plugin = stdenv.mkDerivation {
    pname = "ksu-gz-pose-pipe";
    version = "0";
    src = ./plugin;
    nativeBuildInputs = [ cmake ];
    dontWrapQtApps = true;  # a library: Gazebo loads it
    buildInputs = [ jazzy.gz-sim-vendor jazzy.gz-transport-vendor jazzy.gz-plugin-vendor jazzy.gz-msgs-vendor
      jazzy.gz-math-vendor jazzy.sdformat-vendor ];
  };
  launcher = writeShellApplication {
    name = "ksu-gz-os1";
    runtimeInputs = [ coreutils python3 gz ];
    text = ''
      usage() {
        cat >&2 <<EOF
      Usage: ksu-gz-os1 TRACK.json [--sensor FILE] [--out DIR] [--gui | --world-only]

        Gazebo's server on TRACK's world, headless (EGL), the car posed through fds 3 and 4
        (ksu_autonomy_gz_lidar runs it so)
        --sensor FILE  the LiDAR's numbers (default: this package's share/os1.toml)
        --out DIR      where the world goes (default: a new directory in /tmp)
        --gui          the world in Gazebo's GUI, the car where it starts: to look at
        --world-only   write the world, print its path, and stop
      EOF
        exit 1
      }
      [[ $# -ge 1 && -f $1 ]] || usage
      track=$1
      shift
      sensor=${./sensors/os1.toml}
      out=""
      mode=server
      while (( $# )); do
        case "$1" in
          --sensor) [[ $# -ge 2 ]] || usage; sensor=$2; shift 2 ;;
          --out) [[ $# -ge 2 ]] || usage; out=$2; shift 2 ;;
          --gui) mode=gui; shift ;;
          --world-only) mode=world; shift ;;
          *) usage ;;
        esac
      done
      out=''${out:-$(mktemp -d -t ksu-gz-os1.XXXXXX)}
      plugin_name=ksu-gz-pose-pipe
      [[ $mode == server ]] || plugin_name=""
      world=$(python3 ${./gen_world.py} "$track" --sensor "$sensor" --out "$out" --plugin "$plugin_name")
      if [[ $mode == world ]]; then
        echo "$world"
        exit 0
      fi
      export GZ_SIM_SYSTEM_PLUGIN_PATH=${plugin}/lib''${GZ_SIM_SYSTEM_PLUGIN_PATH:+:$GZ_SIM_SYSTEM_PLUGIN_PATH}
      # Its own partition, on loopback: no other Gazebo's traffic
      export GZ_IP=127.0.0.1 GZ_PARTITION=ksu-gz-os1-$$
      if [[ $mode == gui ]]; then
        exec gz sim -v 3 "$world"
      fi
      # Seeded: the LiDAR's range noise is the same each run
      exec gz sim -s -r --headless-rendering --seed 1 -v "''${KSU_GZ_VERBOSITY:-2}" "$world"
    '';
    meta.description = "Gazebo on a track's world with the OS1, posed through a pipe";
  };
  share = runCommand "ksu-gz-os1-share" { } ''
    mkdir -p $out/share
    cp ${./sensors/os1.toml} $out/share/os1.toml
    cp ${./gen_world.py} $out/share/gen_world.py
  '';
in
symlinkJoin {
  name = "ksu-gz-os1";
  paths = [ launcher share ];
  passthru = { inherit plugin; };
  meta.description = "The OS1 rendered in Gazebo on a track's world, posed through a pipe";
}
