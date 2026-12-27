# The spike (sim/AUTONOMY.md step 0): worlds/spike.sdf rendered, headless by default.
# Leaves the camera's frames and one LiDAR scan (as text) in a directory, and says whether
# both arrived.
{ writeShellApplication, coreutils, gz }:

writeShellApplication {
  name = "gz-spike";
  runtimeInputs = [ coreutils gz ];
  text = ''
    usage() {
      cat >&2 <<EOF
    Usage: gz-spike [--gui | --display] [--out DIR]

      (default)  the server only, rendering headless with EGL
      --display  the server only, rendering through the display (GLX)
      --gui      Gazebo's GUI, on the display
      --out DIR  where the frames and the scan go (default: a new directory in /tmp)
    EOF
      exit 1
    }
    mode=headless
    out=""
    while (( $# )); do
      case "$1" in
        --gui) mode=gui; shift ;;
        --display) mode=display; shift ;;
        --out) [[ $# -ge 2 ]] || usage; out=$2; shift 2 ;;
        *) usage ;;
      esac
    done
    out=''${out:-$(mktemp -d -t gz-spike.XXXXXX)}
    mkdir -p "$out/frames"
    out=$(realpath "$out")
    sed "s|FRAMES_DIR|$out/frames|" ${./worlds/spike.sdf} > "$out/spike.sdf"

    # Its own partition, on loopback: nothing else's Gazebo traffic
    export GZ_IP=127.0.0.1 GZ_PARTITION=gz-spike-$$

    if [[ $mode == gui ]]; then
      exec gz sim -r -v 3 "$out/spike.sdf"
    fi
    flags=(-s -r -v 3)
    [[ $mode == headless ]] && flags+=(--headless-rendering)
    timeout 90 gz sim "''${flags[@]}" "$out/spike.sdf" > "$out/server.log" 2>&1 &
    server=$!
    trap 'kill $server 2>/dev/null || true' EXIT

    scan_ok=0
    timeout 30 gz topic -e -t /os1 -n 1 > "$out/scan.txt" 2> "$out/topic.err" && scan_ok=1
    # The camera renders only while something subscribes to it
    timeout 20 gz topic -e -t /zed/left > /dev/null 2>&1 &
    for _ in $(seq 30); do
      (( $(find "$out/frames" -name "*.png" | wc -l) >= 3 )) && break
      sleep 0.5
    done
    frames=$(find "$out/frames" -name "*.png" | wc -l)

    echo "LiDAR scan: $( ((scan_ok)) && echo "yes, $(wc -c < "$out/scan.txt") bytes" || echo no)"
    echo "camera frames: $frames"
    echo "in $out (server.log has Gazebo's output)"
    (( scan_ok && frames > 0 ))
  '';
}
