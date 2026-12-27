# The big sim: the VCU's firmware (as a Linux program, the SIL) driving the virtual car, with
# the car computer's logger and controller on the DAQ bus as on the car. One command:
#
#   nix run .#big-sim                       # autodrive laps ac18
#   nix run .#big-sim -- --gamepad          # the first gamepad plugged in
#   nix run .#big-sim -- --private --for 70 # no sudo, no Foxglove: a headless run
#   nix run .#big-sim -- --laps 1           # one lap, then pass or fail (CI runs this)
#   nix run .#big-sim -- --private --mission skidpad --check   # a driverless run, scored
#   nix run .#big-sim -- --private --mission acceleration --smoke  # Ready, then Driving (CI)
#   nix run .#big-sim -- --private --fast --mission skidpad --check   # the same, on the sim's clock
#   nix run .#big-sim -- --private --fast --mission endurance --check  # ~22 km, energy and pack scored
#
# The plant (kmslap's double-track model) is the driver and the motor: its pedals go to the
# VCU on vcan_sim, the VCU's torque command comes back on vcan_inv. The BMS sim is the
# accumulator, and for now the ACU too (always healthy). See README.md.
# `vehicle` is the one parameter both binaries are built from (flake.nix picks ksu_daq and vcu-sil
# for it); the assertions fail the evaluation if either was built for another vehicle.
{ lib, writeShellApplication, iproute2, util-linux, procps, ksu_daq, ksu_autonomy, vcu-sil, vehicle }:

assert lib.assertMsg (vcu-sil.pname == "vcu-sil-${vehicle}")
  "big-sim: the SIL VCU is ${vcu-sil.pname}, not built for ${vehicle}";
assert lib.assertMsg (ksu_daq.pname == "ksu-daq-${vehicle}")
  "big-sim: the car computer is ${ksu_daq.pname}, not built for ${vehicle}";

writeShellApplication {
  name = "big-sim";
  # Its name says which car, in the store path and in `ps`: big-sim-<vehicle> is not interchangeable
  runtimeInputs = [ iproute2 util-linux procps ];
  text = ''
    buses=(vcan_acc vcan_inv vcan_daq vcan_sim)

    usage() {
      cat >&2 <<EOF
    Usage: big-sim [--gamepad [DEV]] [--private] [--fast] [--for SEC] [--laps N [--lap-window MIN:MAX]]
                   [--controller slip|fixed|qp|yaw [--yaw-request]] [--plans conservative|fast] [--tire-scale X]
                   [--mission NAME [--track NAME] [--courses DIR] [--go-after SEC] [--stop-at SEC] [--check | --smoke | --fault NAME[@SEC]]]
                   [--sensor-noise] [--raw-pose | --map [--sensors synthetic|rendered-lidar]]]

      --gamepad [DEV]  drive with a gamepad instead of autodrive (kmslap's driver on ac18);
                     without DEV, the first one plugged in. Left stick steers, R2
                     throttle, L2 brake, button 1 (circle on a PlayStation pad) back to
                     the start
      --private      make the buses in a private network namespace: no sudo, but nothing
                     outside it (Foxglove) can reach the sim
      --fast         run on the sim's clock in lockstep, not the wall clock: the plant owns
                     the clock, and the VCU, the BMS sim, the controller, the logger and the
                     stack each step only when it ticks, so the run goes as fast as they can
                     and is the same run each time (sim/AUTONOMY.md "The clock")
      --for SEC      stop after SEC seconds (of the wall clock)
      --laps N       autodrive N laps, then stop: exit 0 if they were clean (the VCU ready
                     to drive and staying so, no cones, every lap inside --lap-window). With
                     --mission trackdrive: its laps (default 10); endurance: its laps (default 19)
      --lap-window MIN:MAX  the lap times --laps accepts, s
      --mission NAME a driverless run, nobody driving: the DSMS on and NAME on the mission
                     switch (inspection, ebs-test, acceleration, skidpad, autocross,
                     trackdrive), the stub actuators and remote stop (firmware/vcu
                     docs/driverless.md). A gamepad is then only the remote stop: button 0
                     Go, button 2 Stop. The stack drives the mission's track: dv_acceleration
                     (and for inspection), dv_ebs_test, dv_skidpad, dv_autocross_1, ac18
                     (trackdrive, 10 laps, on plans/ac18_trackdrive_VEHICLE: kmslap export-trackdrive).
                     endurance: trackdrive on the switch for about 22 km (19 laps of ac18), the
                     pack starting full, on plans/ac18_endurance_VEHICLE (kmslap export-endurance:
                     the speeds the pack allows, the stack pacing itself from the BMS); with
                     --check the energy, the Energy Meter's 80 kW and the BMS's SOC and cells
                     scored too (sim/AUTONOMY.md, "Endurance")
      --track NAME   another track for the mission (dv_autocross_2, dv_autocross_3, ac18)
      --courses DIR  look for the track and its plan in DIR/tracks and DIR/plans (kmslap export-dv --out DIR)
                     instead of the ones built in, for --track names not in the repo (sim/sweep.py)
      --go-after SEC press Go once the VCU's been Ready this long (default 6; 0: gamepad only)
      --stop-at SEC  press Stop SEC into the run (the EBS test on its own track decides for
                     itself: once it's at 40 km/h past 20 m, unless this is given)
      --check        score the run as the officials would (ebs-test, acceleration, skidpad, autocross
                     on their DV tracks, trackdrive's laps of ac18): Ready in time, the time, the
                     laps, cones, off course, the
                     stop and Finished (the EBS test: 40 km/h within 20 m, stopped within 8.5 m
                     of the remote stop, ended Emergency). Stop when it's over: exit 0 if it passed
      --smoke        only that the VCU goes Ready, then Driving (about 7 s): exit 0 if it
                     did within 20 s (CI)
      --fault NAME[@SEC]  inject a fault SEC into Driving (brake-released: into Ready) and check
                     the VCU ends in Emergency with its reason, the EBS braking within
                     200 ms (DT.3.2): exit 0 if so. NAME: remote-stop, stack-silent,
                     dsb-fault, steering-fault, dsms-off, mission-changed, brake-released,
                     ebs-triggered, off-course (default 5 s in: the steering runs to full lock
                     silently, the stack ends the run, stack abort: off course, within 6 s (3 s after the 3 s hold); on a
                     mission with a line, e.g. autocross). Each run takes about 10 s. With --map: perception-lost (the
                     sensors silent 2.5 s: the car must slow, then resume) or perception-lost-long
                     (their nodes dead 10 s: it must stop, then resume), with no Emergency
                     The on-board link (#582, firmware/vcu/docs/onboard-link.md): link-dead (the
                     Orin's link dies SEC into Driving: the VCU must take the stack's commands off
                     CAN within its bound and the run pass as it would), link-garbage (its packets'
                     CRC broken: the same), link-frozen (it repeats one valid packet: the same),
                     can-dead (the commands' CAN mirror dies: nothing changes),
                     links-dead (both: a silent stack, Emergency)
      --no-links     no on-board links: the modules' commands on the DAQ bus only, as the current car
      --sensor-noise the VectorNav and the wheel speeds with noise and bias, as the car's
                     would have (software/daq/sensors/state_sensors.toml); else exact
      --raw-pose     the stack drives on the VectorNav's pose as it is, not on its own
                     estimate of its state
      --map          autocross only: the stack is not given the track. It maps the cones the
                     plant's sensors report, plans the line down the middle of them as it
                     goes, and stops past the start line it maps (sim/AUTONOMY.md, step 3)
      --sensors NAME with --map: where the cones come from. synthetic (default; CI): the plant's
                     cone sensors, a filter over the track's cones. rendered-lidar (--fast only;
                     a laptop, never CI): the OS1 rendered by Gazebo on the track's world, posed
                     from the plant on the sim's clock, and the stack's LiDAR cone detector on its
                     scans (sim/AUTONOMY.md step 4). Needs Gazebo: KSU_GZ_OS1=$(nix build
                     ./sim/gazebo#os1 --print-out-paths)
      --controller NAME  the car computer's torque ceiling for the VCU: slip (default), slip-based
                     traction control on the plant's wheel and VectorNav speeds, or fixed, 240 N m,
                     which takes no torque away. Hub motor cars: qp or yaw, torque vectoring,
                     each motor's torque instead (the steer is the stack's: driverless only).
                     When it ends the controller's summary is printed as [control summary]
                     lines, with qp's yaw rate error (rms, peak) against its target while it
                     had one (missions; the autodrive laps give it none)
      --plans NAME   the DV plans the stack drives: conservative (default; grip 0.7, 6 m/s^2) or
                     fast (the car's grip envelope with a margin: plans/dv_*_VEHICLE_fast, and the
                     mapping stack's planner limits they carry; kmslap export-dv --profile fast)
      --yaw-request  qp or yaw: torque vectoring aims for the stack's yaw rate request, its plan's
                     yaw rate where the car is (control/yaw_request on the stack's transport, #445);
                     once a request is stale, its own target from the steer again
      --tire-scale X the plant's tyre grip scale (its own is 0.6): lower, to see traction control
                     work. A test knob

    Without --private it needs ''${buses[*]}: sudo firmware/vcu/tools/sil/setup_vcan.sh
    Recordings go in \$KSU_BIG_SIM_DIR (default ~/.local/state/ksu-big-sim): the logger's
    (the DAQ bus) and the plant's (its Foxglove channels), to watch again in Foxglove.
    EOF
      exit 1
    }

    pad=""
    private=0
    fast=0
    duration=0
    laps=0
    lap_window=""
    mission=""
    check=0
    fault=""
    track=""
    courses=""
    sensor_noise=0
    dv_args=()
    raw_pose=()
    map=0
    controller=(--controller slip)
    plans=conservative
    yaw_request=0
    tire_scale=()
    sensors=synthetic
    links=1
    link_fault=""
    args=("$@")
    while (( $# )); do
      case "$1" in
        --gamepad)
          if [[ $# -ge 2 && $2 != --* ]]; then pad=$2; shift 2; else pad=auto; shift; fi ;;
        --private) private=1; shift ;;
        --fast) fast=1; shift ;;
        --for) [[ $# -ge 2 && $2 =~ ^[0-9]+$ ]] || usage; duration=$2; shift 2 ;;
        --laps) [[ $# -ge 2 && $2 =~ ^[1-9][0-9]*$ ]] || usage; laps=$2; shift 2 ;;
        --lap-window) [[ $# -ge 2 ]] || usage; lap_window=$2; shift 2 ;;
        --mission) [[ $# -ge 2 ]] || usage; mission=$2; shift 2 ;;
        --track) [[ $# -ge 2 ]] || usage; track=$2; shift 2 ;;
        --courses) [[ $# -ge 2 && -d $2 ]] || usage; courses=$(realpath "$2"); shift 2 ;;
        --go-after|--stop-at) [[ $# -ge 2 ]] || usage; dv_args+=("$1" "$2"); shift 2 ;;
        --check|--smoke) check=1; dv_args+=("$1"); shift ;;
        --fault)
          [[ $# -ge 2 ]] || usage
          check=1
          fault=$2
          # The on-board link's faults are the stack's to make (#582). One path lost is no fault at
          # all: the run must pass as it would; both lost is a silent stack, the plant's to check
          case "$2" in
            link-dead|link-dead@*|link-garbage|link-garbage@*|link-frozen|link-frozen@*|can-dead|can-dead@*) link_fault=$2; dv_args+=(--check) ;;
            links-dead|links-dead@*) link_fault=$2; dv_args+=("$1" "$2") ;;
            *) dv_args+=("$1" "$2") ;;
          esac
          shift 2 ;;
        --no-links) links=0; shift ;;
        --sensor-noise) sensor_noise=1; shift ;;
        --raw-pose) raw_pose=(--raw-pose); shift ;;
        --map) map=1; shift ;;
        --sensors) [[ $# -ge 2 && $2 =~ ^(synthetic|rendered-lidar)$ ]] || usage; sensors=$2; shift 2 ;;
        --controller) [[ $# -ge 2 && $2 =~ ^(slip|fixed|qp|yaw)$ ]] || usage; controller=(--controller "$2"); shift 2 ;;
        --plans) [[ $# -ge 2 && $2 =~ ^(conservative|fast)$ ]] || usage; plans=$2; shift 2 ;;
        --yaw-request) yaw_request=1; shift ;;
        --tire-scale) [[ $# -ge 2 ]] || usage; tire_scale=(--tire-scale "$2"); shift 2 ;;
        *) usage ;;
      esac
    done
    if (( fast )) && [[ -n $pad ]]; then
      echo "--fast is the sim's own clock: not with --gamepad" >&2
      exit 1
    fi
    if (( laps )) && [[ -n $pad || ( -n $mission && $mission != trackdrive && $mission != endurance ) || -n $lap_window && -n $mission ]]; then
      echo "--laps is for autodrive or --mission trackdrive or endurance (its laps), not with --gamepad or another mission" >&2
      exit 1
    fi
    if (( ''${#dv_args[@]} + ''${#raw_pose[@]} + sensor_noise + map )) && [[ -z $mission ]]; then
      echo "--go-after, --stop-at, --check, --smoke, --fault, --sensor-noise, --raw-pose and --map are for --mission" >&2
      exit 1
    fi
    if [[ -n $track && -z $mission ]]; then
      echo "--track is for --mission" >&2
      exit 1
    fi
    if (( yaw_request )) && [[ ''${controller[1]} != qp && ''${controller[1]} != yaw ]]; then
      echo "--yaw-request is for torque vectoring: --controller qp or yaw" >&2
      exit 1
    fi
    if (( map )) && [[ $mission != autocross || ''${#raw_pose[@]} -gt 0 ]]; then
      echo "--map is for --mission autocross, and not with --raw-pose" >&2
      exit 1
    fi

    if [[ $sensors == rendered-lidar ]]; then
      if (( ! map || ! fast )); then
        echo "--sensors rendered-lidar is for --map, on the sim's clock (--fast): Gazebo renders in lockstep" >&2
        exit 1
      fi
      if [[ -z ''${KSU_GZ_OS1-} || ! -x ''${KSU_GZ_OS1-}/bin/ksu-gz-os1 ]]; then
        echo "--sensors rendered-lidar needs Gazebo: KSU_GZ_OS1=\$(nix build ./sim/gazebo#os1 --print-out-paths)" >&2
        exit 1
      fi
      if [[ $fault == perception-lost* ]]; then
        echo "--fault $fault is the plant's synthetic sensors going quiet: not with --sensors rendered-lidar" >&2
        exit 1
      fi
    fi

    if [[ $fault == perception-lost* ]] && (( ! map )); then
      echo "--fault $fault is for a stack that maps: --mission autocross --map" >&2
      exit 1
    fi

    # Each mission's track, and its lap plan for the stack's driver (kmslap export-dv; trackdrive's
    # kmslap export-trackdrive: ac18's centreline as a loop at the DV plans' limits, not autodrive's
    # racing line, which spun the stack's car every lap, #537)
    # Endurance (#538) is trackdrive on the mission switch (the rules have no driverless endurance
    # mission) for about 22 km (D.12.2.1: 19 laps of ac18, 22.4 km), with the energy and the pack
    # scored, starting full (D.13.2.2). No driver change: there is no driver (sim/AUTONOMY.md)
    stack_laps=1
    vcu_mission=$mission
    bms_args=()
    if [[ $mission == trackdrive || $mission == endurance ]]; then
      stack_laps=''${laps:-0}
      if (( ! stack_laps )); then
        if [[ $mission == endurance ]]; then stack_laps=19; else stack_laps=10; fi
      fi
      laps=0  # the stack's laps and the scorer's, not autodrive's
    fi
    if [[ $mission == endurance ]]; then
      vcu_mission=trackdrive
      # Scored with --check (the plant's --endurance); without it, the laps only
      [[ " ''${dv_args[*]} " != *" --check "* ]] || dv_args+=(--endurance)
      bms_args=(--soc 1.0)
    fi
    if [[ -n $mission && -z $track ]]; then
      case "$mission" in
        acceleration) track=dv_acceleration ;;
        inspection) track=dv_inspection ;;
        ebs-test) track=dv_ebs_test ;;
        skidpad) track=dv_skidpad ;;
        autocross) track=dv_autocross_1 ;;
        trackdrive|endurance) track=ac18 ;;
        *) echo "--mission: inspection, ebs-test, acceleration, skidpad, autocross, trackdrive or endurance" >&2; exit 1 ;;
      esac
    fi
    plan_name=$track
    if [[ $vcu_mission == trackdrive ]]; then
      plan_name=''${track}_trackdrive
      dv_args+=(--mission-laps "$stack_laps")
    fi
    # Endurance drives its own plan (#575, kmslap export-endurance): trackdrive's line at the speeds the
    # pack's usable energy allows over 19 laps, and the budget the stack's pacer trims the pace to
    if [[ $mission == endurance ]]; then
      plan_name=''${track}_endurance
    fi
    plan_suffix=""
    [[ $plans == conservative ]] || plan_suffix=_$plans
    share=${ksu_daq}/share
    tracks_dir=$share/tracks
    plans_dir=$share/plans
    if [[ -n $courses ]]; then tracks_dir=$courses/tracks; plans_dir=$courses/plans; fi
    if (( sensor_noise )); then
      dv_args+=(--state-noise "$share/sensors/state_sensors.toml")
    fi
    if [[ -n $track && ! -e $tracks_dir/$track.json ]]; then
      echo "--track $track: no $tracks_dir/$track.json" >&2
      exit 1
    fi
    if [[ -n $track && $mission != inspection && ! -e $plans_dir/''${plan_name}_${vehicle}$plan_suffix.json ]]; then
      echo "--plans $plans: no $plans_dir/''${plan_name}_${vehicle}$plan_suffix.json (kmslap export-dv --profile $plans -d ${vehicle})" >&2
      exit 1
    fi

    have_buses() {
      for bus in "''${buses[@]}"; do
        ip link show "$bus" &>/dev/null || return 1
      done
    }

    if (( private )) && [[ -z ''${BIG_SIM_IN_NS-} ]]; then
      # Needs the vcan module loaded (sudo modprobe vcan, or boot.kernelModules on NixOS)
      exec env BIG_SIM_IN_NS=1 unshare --user --map-root-user --net "$0" "''${args[@]}"
    fi
    if [[ -n ''${BIG_SIM_IN_NS-} ]]; then
      # A new namespace's loopback is down: the stack's transport (tcp on 127.0.0.1) needs it
      ip link set lo up
      for bus in "''${buses[@]}"; do
        ip link add dev "$bus" type vcan
        ip link set "$bus" txqueuelen 1000
        ip link set up "$bus"
      done
    elif ! have_buses; then
      echo "No ''${buses[*]}: sudo firmware/vcu/tools/sil/setup_vcan.sh, or --private" >&2
      exit 1
    fi

    # The first gamepad by id: its joystick, not its motion sensors' (a DualSense has both)
    if [[ $pad == auto ]]; then
      pad=/dev/input/js0
      for dev in /dev/input/by-id/*-joystick; do
        [[ -e $dev && $dev != *-event-joystick ]] && { pad=$(readlink -f "$dev"); break; }
      done
      echo "gamepad: $pad" >&2
    fi

    dir=''${KSU_BIG_SIM_DIR:-''${XDG_STATE_HOME:-$HOME/.local/state}/ksu-big-sim}
    mkdir -p "$dir/recordings"

    # The modules' on-board links to the MCU (#582): the CM5's SPI (the controller) and the Orin's
    # UART (the stack), Unix sockets the SIL VCU listens on (short paths: a socket's is 108 bytes)
    vcu_links=()
    control_link=()
    stack_link=()
    links_dir=""
    if (( links )); then
      links_dir=$(mktemp -d /tmp/ksu-links.XXXXXX)
      vcu_links=(--link-cm5 "$links_dir/cm5" --link-orin "$links_dir/orin")
      control_link=(--link "$links_dir/cm5")
      stack_link=(--link "$links_dir/orin")
      echo "big-sim: the on-board links in $links_dir (--no-links: CAN only)"
    fi
    if [[ -n $link_fault ]]; then
      if (( ! links )) || [[ -z $mission || $mission == inspection ]]; then
        echo "--fault $link_fault is for the on-board links on a mission that drives: not with --no-links" >&2
        exit 1
      fi
      at=2
      [[ $link_fault != *@* ]] || at=''${link_fault#*@}
      case $link_fault in
        link-dead*) stack_link+=(--link-fault "dead@$at") ;;
        link-garbage*) stack_link+=(--link-fault "garbage@$at") ;;
        link-frozen*) stack_link+=(--link-fault "frozen@$at") ;;
        can-dead*) stack_link+=(--link-fault "can-dead@$at") ;;
        links-dead*) stack_link+=(--link-fault "both-dead@$at") ;;
      esac
    fi

    # This run's own place on the stack's transport (Zenoh), so two runs side by side (CI, a
    # second terminal) don't meet: a run name in the keys (ksu/<run>/...), and a loopback port the
    # stack listens on, that the plant and the recorder connect to. No multicast discovery
    run_name=big-sim-$$-$RANDOM
    port=0
    for _ in $(seq 200); do
      # Below Linux's ephemeral range (32768-60999), so an outgoing connection can't take the
      # port between this check and the stack binding it (CI flake: CONNECTION_TO_SELF)
      p=$((20000 + RANDOM % 12000))
      # Free if nothing answers on it
      if ! (exec 3<>"/dev/tcp/127.0.0.1/$p") 2>/dev/null; then port=$p; break; fi
    done
    (( port )) || { echo "big-sim: no free port for the stack's transport" >&2; exit 1; }
    transport_stack=(--run "$run_name" --no-scout --listen "tcp/127.0.0.1:$port")
    transport_peer=(--run "$run_name" --no-scout --connect "tcp/127.0.0.1:$port")
    transport_plant=("''${transport_peer[@]}")
    echo "big-sim: the stack's transport: run $run_name on tcp/127.0.0.1:$port"

    # --fast: the plant owns the sim's clock, on the same transport (it listens, everyone else
    # connects), and the rest are its members, each stepping when it ticks
    clock_members=vcu,bms,control,logger
    vcu_clock=()
    vcu_args=()
    bms_clock=()
    control_clock=()
    logger_clock=()
    stack_clock=()
    record_clock=()
    if (( fast )); then
      transport_plant=("''${transport_stack[@]}")
      transport_stack=("''${transport_peer[@]}")
      [[ -z $mission ]] || clock_members+=,stack
      # --sensors rendered-lidar: Gazebo's OS1 (its Zenoh side) and the stack's LiDAR cone detector
      [[ $sensors != rendered-lidar ]] || clock_members+=,gz,lidar
      vcu_clock=(${ksu_autonomy}/bin/ksu_autonomy_clock_pipe --clock vcu "''${transport_peer[@]}" --)
      vcu_args=(--clock-fds 3 4)
      bms_clock=(--clock bms "''${transport_peer[@]}")
      control_clock=(--clock control "''${transport_peer[@]}")
      logger_clock=(--clock logger "''${transport_peer[@]}")
      stack_clock=(--clock stack)
      record_clock=(--sim-clock)
      echo "big-sim: --fast: the sim's clock, the plant's, with $clock_members"
    fi
    # --yaw-request: the controller takes the stack's yaw rate request on the stack's transport,
    # which it joins without --fast too
    control_yaw=()
    if (( yaw_request )); then
      control_yaw=(--yaw-request)
      (( fast )) || control_yaw+=("''${transport_peer[@]}")
    fi

    plant_args=(--inv vcan_inv --daq vcan_daq --to-vcu vcan_sim "''${tire_scale[@]}")
    if [[ -n $pad ]]; then
      plant_args+=(--gamepad "$pad")
    fi
    if (( fast )); then
      plant_args+=("''${transport_plant[@]}" --clock "$clock_members")
    fi
    if [[ -n $mission ]]; then
      (( fast )) || plant_args+=("''${transport_plant[@]}")
      plant_args+=(--mission "$vcu_mission" --track "$tracks_dir/$track.json" "''${dv_args[@]}")
      if [[ $sensors == rendered-lidar ]]; then
        # None of the plant's synthetic cone sensors: the cones are the detector's. The plant
        # sends its true pose instead, for Gazebo
        : > "$dir/no_cone_sensors.toml"
        # --clock-timeout: longer than ksu_autonomy_gz_lidar's waits for the pose and the first scan
        # (10 s and 60 s), so a slow first render isn't a member lost
        plant_args+=(--sensors "$dir/no_cone_sensors.toml" --truth-pose --clock-timeout 90)
      fi
    elif [[ -z $pad ]]; then
      plant_args+=(--autodrive)
    fi
    plant_args+=(--record "$dir/recordings/plant_$(date +%Y-%m-%d_%H-%M-%S).mcap")
    if (( laps )); then
      plant_args+=(--laps "$laps")
      [[ -z $lap_window ]] || plant_args+=(--lap-window "$lap_window")
    fi

    # Each one's output, marked with who said it
    run() {
      local name=$1
      shift
      "$@" 2>&1 | sed -u "s/^/[$name] /" &
    }

    # Everything this started, when it ends. Its own children only: not `kill 0`, whose
    # process group can hold whatever called this (a CI runner's step, a script). Ctrl-C
    # reaches them all anyway, from the terminal
    # Then a moment for them to go, the recorders to finish their files (up to 2 s)
    # The controller's summary goes to a file too: its log line dies with the sed it pipes
    # through, which gets the same SIGTERM. Shown here once the controller has written it
    rm -f "$dir/recordings/control_summary.txt" "$dir/recordings/gz.log" "$dir/recordings/lidar.log"
    trap '[[ -z $links_dir ]] || rm -rf "$links_dir"; pkill -P $$ 2>/dev/null || true; for _ in $(seq 20); do pgrep -P $$ >/dev/null || break; sleep 0.1; done; if [[ -s $dir/recordings/control_summary.txt ]]; then sed "s/^/[control summary] /" "$dir/recordings/control_summary.txt" >&2; fi; grep -hsE "scans rendered|scans, wall|  mean " "$dir/recordings/gz.log" "$dir/recordings/lidar.log" | sed "s/^/[rendered lidar] /" >&2 || true' EXIT
    # Kept in a file too: the command streams' sources it logs are checked after a link fault
    "''${vcu_clock[@]}" ${vcu-sil}/bin/vcu-sil --driver vcan_sim "''${vcu_args[@]}" "''${vcu_links[@]}" 2>&1 \
      | tee "$dir/recordings/vcu.log" | sed -u "s/^/[vcu] /" &
    run bms ${ksu_daq}/bin/ksu_daq_bms_sim -c vcan_acc -c vcan_daq --current-from vcan_inv --acu "''${bms_args[@]}" "''${bms_clock[@]}"
    run logger ${ksu_daq}/bin/ksu_daq -c vcan_daq -r "$dir/recordings" -s 0 "''${logger_clock[@]}"
    run control ${ksu_daq}/bin/ksu_daq_control -c vcan_daq -s 0 --summary "$dir/recordings/control_summary.txt" "''${controller[@]}" "''${control_clock[@]}" "''${control_yaw[@]}" "''${control_link[@]}"
    # Driverless: the autonomy stack's driver, on the DAQ bus as on the car
    if [[ -n $mission ]]; then
      # Its own pid, for --fault stack-silent to kill (the plant starts after)
      if [[ $mission == inspection ]]; then
        stack_args=(--inspection)
      else
        stack_args=(--track "$tracks_dir/$track.json" --plan "$plans_dir/''${plan_name}_${vehicle}$plan_suffix.json" --laps "$stack_laps"
          --params "$share/vehicle_params/${vehicle}.toml")
        (( ! map )) || stack_args+=(--map)
      fi
      ${ksu_autonomy}/bin/ksu_autonomy_driver --can vcan_daq "''${transport_stack[@]}" "''${stack_args[@]}" "''${raw_pose[@]}" \
        "''${stack_clock[@]}" "''${stack_link[@]}" \
        > >(sed -u "s/^/[stack] /") 2>&1 &
      [[ $fault != stack-silent* ]] || plant_args+=(--stack-pid $!)
      # The stack's state estimate, on state/estimate, recorded beside the plant's truth
      # (not through run's sed: the file only closes if it outlives it)
      # (not the LiDAR's points: 13 MB/s)
      ${ksu_autonomy}/bin/ksu_autonomy_record -o "$dir/recordings/stack_$(date +%Y-%m-%d_%H-%M-%S).mcap" \
        "''${transport_peer[@]}" "''${record_clock[@]}" --exclude perception/os1/points >/dev/null 2>&1 &
      if [[ $sensors == rendered-lidar ]]; then
        # Gazebo's OS1 on the track's world, posed from the plant's truth each scan, and the stack's
        # detector on its scans: both on the sim's clock (sim/AUTONOMY.md step 4)
        # Into files, not through run's sed: their summaries (render and detection times) come as
        # they stop, after the sed has gone; the exit shows them
        ${ksu_autonomy}/bin/ksu_autonomy_gz_lidar --clock gz "''${transport_peer[@]}" \
          --sensor "$KSU_GZ_OS1/share/os1.toml" -- "$KSU_GZ_OS1/bin/ksu-gz-os1" "$tracks_dir/$track.json" \
          --sensor "$KSU_GZ_OS1/share/os1.toml" --out "$dir/gz_world" > "$dir/recordings/gz.log" 2>&1 &
        ${ksu_autonomy}/bin/ksu_autonomy_lidar_cones --clock lidar "''${transport_peer[@]}" > "$dir/recordings/lidar.log" 2>&1 &
        echo "big-sim: Gazebo's OS1 and the LiDAR detector log to $dir/recordings/gz.log and lidar.log"
      fi
    fi

    cat >&2 <<EOF

    The big sim is running: the VCU's firmware drives the virtual car.
      ws://localhost:8770  the car, the track and its state (layout: sim/big-sim.layout.json)
      ws://localhost:8765  the logger: everything on the DAQ bus, as on the car
    Recordings: $dir/recordings. Ctrl-C stops it all.
    EOF
    if (( laps || check )); then
      # The plant decides: it stops after the laps or the run, passing or failing
      status=0
      ( set -o pipefail; ${ksu_daq}/bin/ksu_daq_plant "''${plant_args[@]}" 2>&1 | sed -u "s/^/[plant] /" ) || status=$?
      # One path lost (#582): the run passed as it would; and the VCU took the stack's commands off
      # CAN (link-dead, link-garbage) or never left the link (can-dead), as it logged
      if [[ -n $link_fault && $link_fault != links-dead* ]]; then
        switch=$(grep -m1 "dv_drive_command: on-board -> CAN" "$dir/recordings/vcu.log" || true)
        if [[ $link_fault == can-dead* ]]; then
          if [[ -n $switch ]]; then
            echo "[big-sim] FAIL: --fault $link_fault: the stack's commands left the link: $switch"
            status=1
          else
            echo "[big-sim] --fault $link_fault: the commands stayed on the on-board link"
          fi
        elif [[ -z $switch ]]; then
          echo "[big-sim] FAIL: --fault $link_fault: the VCU never took the stack's commands off CAN"
          status=1
        else
          echo "[big-sim] --fault $link_fault: the VCU took them off CAN: $switch"
        fi
      fi
      exit "$status"
    fi
    run plant ${ksu_daq}/bin/ksu_daq_plant "''${plant_args[@]}"
    if (( duration )); then
      sleep "$duration"
    else
      wait
    fi
  '';
  meta.description = "The VCU's firmware driving the virtual car, with the car computer's logger and controller";
}
