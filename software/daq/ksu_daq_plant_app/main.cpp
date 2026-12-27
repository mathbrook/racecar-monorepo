// ksu_daq_plant: the car's physics for a virtual car, closing the loop over CAN. Runs
// kmslap's double-track model (ksu_daq_sim's PlantModel) in real time, 5 steps of 0.2 ms
// each millisecond:
//   - in: the VCU's command to the inverter (Cascadia M192, on the inverter bus), which the
//     shared inverter model (sim/devices CascadiaCm: state machine, enable lockout, command
//     timeout) turns into the torque delivered, or a
//     gamepad's throttle through the VCU's pedal map when there's no VCU; the driver's
//     steering and brake from the gamepad
//   - out, at 100 Hz, as the car's own boards would send them: the inverter's motor speed, DC
//     bus current and voltage and torque feedback on the inverter bus (the current also drives
//     ksu_daq_bms_sim --current-from); wheel speeds and the VectorNav's velocity,
//     acceleration, yaw rate, heading and position on the DAQ bus
//   - a Foxglove view: the track (its road, cones and start line) and the car in 3D
//     (/plant/track, /plant/car, /tf), where it is on the earth for a Map panel (/plant/fix), and
//     its state (/plant/state); sim/big-sim.layout.json lays them out
//   - with --mission, the Driverless System's hardware as stubs (ksu_daq/sim/dv_hardware.hpp):
//     the DSMS and mission switch, the remote stop, the steering actuator, the DSB and the EBS,
//     talking to the VCU's SIL (firmware/vcu docs/driverless.md). Nobody's in the car: the
//     steering is the actuator's, the brakes the DSB's or the EBS's; with --check, the run
//     scored as the officials would (ksu_daq/sim/dv_score.hpp), passing or failing; with
//     --smoke, only that the VCU goes Ready, then Driving (CI); with --fault, one fault injected
//     and the VCU checked to end in Emergency with its reason (ksu_daq/sim/dv_fault.hpp)
//   - with --clock, the sim's clock in lockstep (software/autonomy lockstep.hpp, sim/AUTONOMY.md "The
//     clock"): no sleeping, each millisecond as fast as its members (the VCU, the stack ...) step it
// The model has no sensor models: what goes out is exact, with only the frames' resolution.
#include "ksu_daq/comms/socket_can.hpp"
#include "ksu_daq/core/signals.hpp"
#include "ksu_daq/models/cascadia_cm.hpp"
#include "ksu_daq/models/vehicle_params.hpp"
#include "ksu_daq/sim/dv_fault.hpp"
#include "ksu_daq/sim/dv_hardware.hpp"
#include "ksu_daq/sim/dv_score.hpp"
#include "ksu_daq/sim/endurance_score.hpp"
#include "ksu_daq/sim/gamepad.hpp"
#include "ksu_daq/sim/pack_feed.hpp"
#include "ksu_daq/sim/plan_follower.hpp"
#include "ksu_daq/sim/plant_model.hpp"
#include "ksu_daq/sim/state_sensors.hpp"
#include "ksu_daq/sim/track.hpp"

#include "cone_publisher.hpp"
#include "ksu_autonomy/liveliness.hpp"
#include "ksu_autonomy/lockstep.hpp"
#include "ksu/autonomy/v1/supervisor.pb.h"
#include "foxglove/PoseInFrame.pb.h"
#include "ksu_can.hpp"  // the CAN codec (protocols/can)

#include <foxglove/channel.hpp>
#include <foxglove/mcap.hpp>
#include <foxglove/messages.hpp>
#include <foxglove/server.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/fmt/ranges.h>
#include <spdlog/spdlog.h>

#include <getopt.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <ctime>
#include <iostream>
#include <memory>
#include <mutex>
#include <numbers>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#ifndef KSU_VEHICLE
#define KSU_VEHICLE "unknown"
#endif
#ifndef KSU_DAQ_SHARE_DIR
#define KSU_DAQ_SHARE_DIR "."
#endif

namespace {

using ksu_daq::comms::CanFrame;
using ksu_daq::comms::SocketCanReader;
using ksu_daq::comms::SocketCanSender;
using ksu_daq::sim::DvStatus;
using ksu_daq::sim::Gamepad;
using ksu_daq::sim::PlantModel;
using ksu_daq::sim::Track;
namespace dv = ksu_daq::sim::dv;

constexpr double kPi = std::numbers::pi;
// The DTI F-MOT (analysis/datasheets/dti_fmot.toml): torque per A rms, pole pairs. The HV500's
// AC current command is in A peak (the VCU's dti_hv500.hpp), so T = kt x I / sqrt(2)
constexpr double kDtiKt = 0.492;
constexpr double kDtiPolePairs = 4;
// The brake pedal the driver holds while pressing RTD: on the hub cars past the pedal's 0.9 of
// regen-only travel, since ready to drive needs the hydraulics (the VCU's EV.10.6.2)
#ifdef KSU_CAN_HAS_inv_fl_setaccurrent
constexpr double kRtdBrake = 0.95;
#else
constexpr double kRtdBrake = 0.6;
#endif
// The brake pressure that makes the car's max_brake_torque: a stand-in until the DSB is
// designed
constexpr double kFullBrakeBar = 100;
// How long the VCU's frames to the stub hardware are trusted: its SIM_VCU_OUTPUTS (10 ms)
// and vcu_dv_actuators (its stale_after)
constexpr int64_t kVcuOutputsStaleNs = 100'000'000;
constexpr int64_t kActuatorsStaleNs = int64_t(ksu::can::vcu_dv_actuators::kStaleAfterMs) * 1'000'000;
constexpr int64_t kTickNs = 1'000'000;
constexpr int64_t kSimMonoBaseNs = 1'000'000'000'000;  // --clock: the monotonic time at the first tick
constexpr double kSmokeWithinS = 20;  // --smoke: Ready (under 1 s), Go 6 s later, Driving
constexpr double kPedalMapNm = 240;     // the VCU's pedal map without TC: pedal x MAX_TORQUE_LIMIT_NM, the EMRAX datasheet's peak
constexpr double kSteeringWheelMax = 2.0;  // rad of steering wheel at full stick

struct Options {
  std::string plant = std::string(KSU_DAQ_SHARE_DIR) + "/plant/" KSU_VEHICLE ".json";
  std::string params = std::string(KSU_DAQ_SHARE_DIR) + "/vehicle_params/" KSU_VEHICLE ".toml";
  double tire_scale = 0;  // the plant's grip scale, when given (0: the plant's own)
  std::string track = std::string(KSU_DAQ_SHARE_DIR) + "/tracks/ac18.json";
  std::string inv = "vcan_inv";
  std::string daq = "vcan_daq";
  bool torque_from_gamepad = false;
  std::string to_vcu;  // the VCU's sim inputs interface: drive it instead of the motor
  bool autodrive = false;
  std::string plan;  // default plans/<track>_<vehicle>.json
  std::string lateral;  // override the plan's: lqr or pid
  std::string gamepad;
  int steer_axis = 0, throttle_axis = 5, brake_axis = 2, reset_button = 1;
  std::string host = "0.0.0.0";
  uint16_t port = 8770;
  int laps = 0;  // with autodrive: stop after this many, passing or failing
  double lap_min = 0, lap_max = 1e9;
  std::string record;  // an MCAP of the Foxglove channels
  // Driverless: the mission (none: the driver's car), and the remote stop's scripted presses
  std::optional<dv::Mission> mission;
  double go_after = 6;  // press Go once Ready this long (0: only from the gamepad)
  double stop_at = -1;  // press Stop this long into the run (< 0: never)
  bool check = false;   // score the run, passing or failing
  int mission_laps = 10;  // trackdrive's laps, scored with --check
  bool endurance = false;  // trackdrive as endurance: the energy and the pack scored too (#538)
  bool smoke = false;   // stop once the VCU goes Ready, then Driving
  // With --mission: the cone sensors (sim/AUTONOMY.md step 3), their numbers and where they publish
  std::string sensors = std::string(KSU_DAQ_SHARE_DIR) + "/sensors/cone_sensors.toml";
  ksu_autonomy::SessionOptions transport;  // the stack's Zenoh session: --run, --connect, --listen, --no-scout
  std::optional<dv::FaultSpec> fault;  // inject it, and check the VCU ends in Emergency for it
  // Or, instead: perception goes away and the car must slow, stop, and resume (--map)
  std::optional<dv::PerceptionFaultSpec> perception_fault;
  int stack_pid = 0;    // the stack, for the fault stack-silent
  // Noise and bias on the VectorNav and the wheel speeds, from this file (none: they go out exact)
  std::string state_noise;
  int go_button = 0, stop_button = 2;
  // With --clock: the sim's clock in lockstep with these members, and how long one may not answer
  bool lockstep = false;
  std::vector<std::string> clock_members;
  double clock_timeout_s = 10;
  // With --clock: the car's true pose on sim/truth/pose, every 10 ms, for a renderer (Gazebo's OS1)
  bool truth_pose = false;
};

void usage(const char* program, std::ostream& out) {
  out << "Usage: " << program << " [options]\n"
      << "\n"
      << "      --inv IF              the inverter bus (default vcan_inv)\n"
      << "      --daq IF              the DAQ bus (default vcan_daq)\n"
      << "      --gamepad DEV         drive with a gamepad (e.g. /dev/input/js0): steering, brake\n"
      << "      --torque-from-gamepad its throttle through the VCU's pedal map, without a VCU\n"
      << "      --to-vcu IF           drive a VCU (its SIL's --driver IF, e.g. vcan_sim): the pedals\n"
      << "                            go to it, the dash's RTD button too, and the torque is its\n"
      << "                            command; the car waits for ready to drive\n"
      << "      --autodrive           lap the track on its own: kmslap's driver on its lap plan\n"
      << "      --plan FILE           the lap plan (default plans/<track>_" KSU_VEHICLE ".json)\n"
      << "      --lateral MODE        the driver's steering feedback: lqr or pid (default the plan's)\n"
      << "      --laps N              with --autodrive: stop after N laps, exit 0 if they were clean: the\n"
      << "                            VCU (with --to-vcu) ready to drive within 15 s and never dropping\n"
      << "                            out, no cones, every lap inside --lap-window\n"
      << "      --lap-window MIN:MAX  the lap times --laps accepts, s\n"
      << "      --record FILE         also write the Foxglove channels to an MCAP\n"
      << "      --mission NAME        with --to-vcu, a driverless run: the DSMS on and NAME on the\n"
      << "                            mission switch (inspection, ebs-test, acceleration, skidpad,\n"
      << "                            autocross, trackdrive), the stub actuators and remote stop\n"
      << "      --go-after SEC        press Go once the status light's been yellow and steady (Ready)\n"
      << "                            this long (default 6; 0: only the gamepad's Go button)\n"
      << "      --stop-at SEC         press Stop SEC into the run\n"
      << "      --check               with --mission on its DV track (kmslap export-dv): score the run as\n"
      << "                            the officials would (Ready in time, the time, cones, off course,\n"
      << "                            the stop, Finished), stop when it's over, exit 0 if it passed.\n"
      << "                            trackdrive: on a closed track (ac18), --mission-laps laps\n"
      << "      --mission-laps N      trackdrive's laps (default 10)\n"
      << "      --endurance           with --mission trackdrive --check: an endurance run (#538), the energy\n"
      << "                            (the pack's V x I), the Energy Meter's violations (EV.3.4.1) and the\n"
      << "                            BMS's SOC, cell temperatures and voltages scored too\n"
      << "      --smoke               with --mission: stop once the VCU's Driverless System Status goes\n"
      << "                            Ready, then Driving: exit 0 if it did within 20 s\n"
      << "      --sensors FILE        with --mission: the cone sensors' numbers (default sensors/cone_sensors.toml)\n"
      << "      --run NAME            with --mission: the stack's run name, keys ksu/NAME/... (default $KSU_RUN, else default)\n"
      << "      --connect LOC, --listen LOC  with --mission: Zenoh locators (tcp/host:port) to reach the stack; repeat\n"
      << "      --no-scout            with --mission: no multicast discovery, only the locators given\n"
      << "      --fault NAME[@SEC]    with --mission, inject a fault SEC into Driving (brake-released: into\n"
      << "                            Ready) and check the VCU ends in Emergency with the reason for it, the\n"
      << "                            EBS braking within 200 ms (DT.3.2): exit 0 if so. NAME: remote-stop,\n"
      << "                            stack-silent (needs --stack-pid), dsb-fault, steering-fault, dsms-off,\n"
      << "                            mission-changed, brake-released, ebs-triggered, off-course (the steering\n"
      << "                            runs to full lock silently: the stack must end the run, stack abort,\n"
      << "                            within 6 s: 3 s after the 3 s hold), links-dead (the stack cuts its\n"
      << "                            on-board link and CAN commands itself: big-sim). Or perception-lost (the\n"
      << "                            sensors silent 2.5 s) or perception-lost-long (their nodes dead 10 s),\n"
      << "                            for a stack that maps (big-sim --map): the car must slow, for the long\n"
      << "                            one stop, and resume, with no Emergency\n"
      << "      --stack-pid PID       the stack to kill for stack-silent\n"
      << "      --clock NAMES         run on the sim's clock in lockstep (sim/AUTONOMY.md \"The clock\"): as fast as\n"
      << "                            the members NAMES (comma separated: vcu,bms,... or none) step it, the\n"
      << "                            clock on the stack's transport (--run, --connect, --listen, --no-scout)\n"
      << "      --clock-timeout SEC   a member that hasn't answered a tick in SEC is dropped (default 10); one\n"
      << "                            that exits leaves at once\n"
      << "      --truth-pose          with --clock: the car's true pose on sim/truth/pose (foxglove.PoseInFrame) every\n"
      << "                            10 ms, counted on the clock's ticks, for a renderer (sim/gazebo's OS1). Never\n"
      << "                            for the stack\n"
      << "      --state-noise FILE    add the VectorNav's and the wheel speeds' noise and bias, the numbers from\n"
      << "                            FILE (sensors/state_sensors.toml); without it they go out exact\n"
      << "      --go-button N         (default 0)   --stop-button N (default 2): the remote stop\n"
      << "      --steer-axis N        (default 0)   --throttle-axis N (default 5)\n"
      << "      --brake-axis N        (default 2)   --reset-button N  (default 1: back to the start)\n"
      << "      --plant FILE          the plant layout (default the " KSU_VEHICLE " build's)\n"
      << "      --params FILE         vehicle parameters (steering ratio, brakes)\n"
      << "      --tire-scale X        the plant's grip scale on the tyre table (its own: 0.6 on the EMRAX car); lower\n"
      << "                            to see traction control work (a test knob, not the car's)\n"
      << "      --track FILE          (default ac18)\n"
      << "      --host ADDR           Foxglove server address (default 0.0.0.0)\n"
      << "  -p, --port PORT           Foxglove server port (default 8770)\n"
      << "  -h, --help                show this help\n";
}

template <typename T>
bool parse(const char* text, T& out) {
  const std::string_view view(text);
  const auto [end, err] = std::from_chars(view.data(), view.data() + view.size(), out);
  return err == std::errc() && end == view.data() + view.size();
}

enum Long { Inv = 1000, Daq, Pad, TorquePad, ToVcu, Autodrive, PlanOpt, Lateral, SteerAxis, ThrottleAxis, BrakeAxis, ResetButton, Plant, Params, TrackOpt,
            Host, LapsOpt, MissionLaps, LapWindow, Record, MissionOpt, GoAfter, StopAt, GoButton, StopButton, Check, Smoke, SensorsOpt, RunOpt, ConnectOpt, ListenOpt, NoScoutOpt,
            FaultOpt, StackPid, StateNoise, TireScale, ClockOpt, ClockTimeout, EnduranceOpt, TruthPose };

std::optional<Options> parse_options(int argc, char** argv, int& exit_code) {
  static const option options[] = {
    {"inv", required_argument, nullptr, Inv},
    {"daq", required_argument, nullptr, Daq},
    {"gamepad", required_argument, nullptr, Pad},
    {"torque-from-gamepad", no_argument, nullptr, TorquePad},
    {"to-vcu", required_argument, nullptr, ToVcu},
    {"autodrive", no_argument, nullptr, Autodrive},
    {"plan", required_argument, nullptr, PlanOpt},
    {"lateral", required_argument, nullptr, Lateral},
    {"steer-axis", required_argument, nullptr, SteerAxis},
    {"throttle-axis", required_argument, nullptr, ThrottleAxis},
    {"brake-axis", required_argument, nullptr, BrakeAxis},
    {"reset-button", required_argument, nullptr, ResetButton},
    {"plant", required_argument, nullptr, Plant},
    {"params", required_argument, nullptr, Params},
    {"tire-scale", required_argument, nullptr, TireScale},
    {"track", required_argument, nullptr, TrackOpt},
    {"host", required_argument, nullptr, Host},
    {"port", required_argument, nullptr, 'p'},
    {"laps", required_argument, nullptr, LapsOpt},
    {"mission-laps", required_argument, nullptr, MissionLaps},
    {"endurance", no_argument, nullptr, EnduranceOpt},
    {"lap-window", required_argument, nullptr, LapWindow},
    {"record", required_argument, nullptr, Record},
    {"mission", required_argument, nullptr, MissionOpt},
    {"go-after", required_argument, nullptr, GoAfter},
    {"stop-at", required_argument, nullptr, StopAt},
    {"check", no_argument, nullptr, Check},
    {"smoke", no_argument, nullptr, Smoke},
    {"sensors", required_argument, nullptr, SensorsOpt},
    {"run", required_argument, nullptr, RunOpt},
    {"connect", required_argument, nullptr, ConnectOpt},
    {"listen", required_argument, nullptr, ListenOpt},
    {"no-scout", no_argument, nullptr, NoScoutOpt},
    {"fault", required_argument, nullptr, FaultOpt},
    {"stack-pid", required_argument, nullptr, StackPid},
    {"state-noise", required_argument, nullptr, StateNoise},
    {"clock", required_argument, nullptr, ClockOpt},
    {"clock-timeout", required_argument, nullptr, ClockTimeout},
    {"truth-pose", no_argument, nullptr, TruthPose},
    {"go-button", required_argument, nullptr, GoButton},
    {"stop-button", required_argument, nullptr, StopButton},
    {"help", no_argument, nullptr, 'h'},
    {nullptr, 0, nullptr, 0},
  };
  Options o;
  if (const char* run = std::getenv("KSU_RUN"); run != nullptr && *run != '\0') {
    o.transport.run = run;
  }
  int opt = 0;
  while ((opt = getopt_long(argc, argv, "p:h", options, nullptr)) != -1) {
    bool ok = true;
    switch (opt) {
      case Inv: o.inv = optarg; break;
      case Daq: o.daq = optarg; break;
      case Pad: o.gamepad = optarg; break;
      case TorquePad: o.torque_from_gamepad = true; break;
      case ToVcu: o.to_vcu = optarg; break;
      case Autodrive: o.autodrive = true; break;
      case PlanOpt: o.plan = optarg; break;
      case Lateral:
        o.lateral = optarg;
        ok = o.lateral == "lqr" || o.lateral == "pid";
        break;
      case SteerAxis: ok = parse(optarg, o.steer_axis); break;
      case ThrottleAxis: ok = parse(optarg, o.throttle_axis); break;
      case BrakeAxis: ok = parse(optarg, o.brake_axis); break;
      case ResetButton: ok = parse(optarg, o.reset_button); break;
      case Plant: o.plant = optarg; break;
      case Params: o.params = optarg; break;
      case TireScale: ok = parse(optarg, o.tire_scale) && o.tire_scale > 0; break;
      case TrackOpt: o.track = optarg; break;
      case Host: o.host = optarg; break;
      case LapsOpt: ok = parse(optarg, o.laps) && o.laps > 0; break;
      case MissionLaps: ok = parse(optarg, o.mission_laps) && o.mission_laps > 0; break;
      case EnduranceOpt: o.endurance = true; break;
      case LapWindow: {
        const std::string_view w(optarg);
        const auto colon = w.find(':');
        ok = colon != std::string_view::npos && parse(std::string(w.substr(0, colon)).c_str(), o.lap_min) &&
             parse(std::string(w.substr(colon + 1)).c_str(), o.lap_max) && o.lap_min < o.lap_max;
        break;
      }
      case Record: o.record = optarg; break;
      case MissionOpt:
        o.mission = dv::mission_from_name(optarg);
        ok = o.mission.has_value() && *o.mission != dv::Mission::kManual;
        break;
      case GoAfter: ok = parse(optarg, o.go_after) && o.go_after >= 0; break;
      case StopAt: ok = parse(optarg, o.stop_at) && o.stop_at >= 0; break;
      case Check: o.check = true; break;
      case Smoke: o.smoke = true; break;
      case SensorsOpt: o.sensors = optarg; break;
      case RunOpt: o.transport.run = optarg; break;
      case ConnectOpt: o.transport.connect.push_back(optarg); break;
      case ListenOpt: o.transport.listen.push_back(optarg); break;
      case NoScoutOpt: o.transport.scout = false; break;
      case FaultOpt:
        o.fault = dv::parse_fault(optarg);
        if (!o.fault) {
          o.perception_fault = dv::parse_perception_fault(optarg);
        }
        ok = o.fault.has_value() || o.perception_fault.has_value();
        break;
      case StackPid: ok = parse(optarg, o.stack_pid) && o.stack_pid > 0; break;
      case StateNoise: o.state_noise = optarg; break;
      case ClockOpt: {
        o.lockstep = true;
        o.clock_members.clear();
        std::string_view rest(optarg);
        while (!rest.empty()) {
          const size_t comma = rest.find(',');
          const auto name = rest.substr(0, comma);
          if (!name.empty() && name != "none") {
            o.clock_members.emplace_back(name);
          }
          rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
        }
        break;
      }
      case ClockTimeout: ok = parse(optarg, o.clock_timeout_s) && o.clock_timeout_s > 0; break;
      case TruthPose: o.truth_pose = true; break;
      case GoButton: ok = parse(optarg, o.go_button); break;
      case StopButton: ok = parse(optarg, o.stop_button); break;
      case 'p': ok = parse(optarg, o.port); break;
      case 'h':
        usage(argv[0], std::cout);
        exit_code = 0;
        return std::nullopt;
      default:
        usage(argv[0], std::cerr);
        exit_code = 2;
        return std::nullopt;
    }
    if (!ok) {
      std::cerr << argv[0] << ": bad value for " << argv[optind - 1] << "\n";
      exit_code = 2;
      return std::nullopt;
    }
  }
  if (optind < argc || (o.torque_from_gamepad && (o.gamepad.empty() || !o.to_vcu.empty()))) {
    std::cerr << argv[0] << ": "
              << (optind < argc         ? "unexpected arguments"
                  : o.gamepad.empty()   ? "--torque-from-gamepad needs --gamepad"
                                        : "--torque-from-gamepad is for no VCU: not with --to-vcu")
              << "\n";
    exit_code = 2;
    return std::nullopt;
  }
  if (o.laps > 0 && !o.autodrive) {
    std::cerr << argv[0] << ": --laps needs --autodrive\n";
    exit_code = 2;
    return std::nullopt;
  }
  if (o.mission && (o.to_vcu.empty() || o.autodrive)) {
    std::cerr << argv[0] << ": --mission needs --to-vcu, and nobody drives: not with --autodrive\n";
    exit_code = 2;
    return std::nullopt;
  }
  if ((o.check || o.smoke) && !o.mission) {
    std::cerr << argv[0] << ": --check and --smoke need --mission\n";
    exit_code = 2;
    return std::nullopt;
  }
  if (o.endurance && (!o.check || !o.mission || *o.mission != dv::Mission::kTrackdrive)) {
    std::cerr << argv[0] << ": --endurance needs --mission trackdrive --check\n";
    exit_code = 2;
    return std::nullopt;
  }
  if ((o.fault || o.perception_fault) &&
      (!o.mission || o.check || o.smoke ||
       (o.fault && o.fault->kind == dv::FaultKind::kStackSilent && o.stack_pid == 0))) {
    std::cerr << argv[0] << ": --fault needs --mission, not --check or --smoke, and --stack-pid for stack-silent\n";
    exit_code = 2;
    return std::nullopt;
  }
  return o;
}

int64_t monotonic_ns() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return int64_t{ts.tv_sec} * 1'000'000'000 + ts.tv_nsec;
}

uint64_t realtime_ns() {
  timespec ts{};
  clock_gettime(CLOCK_REALTIME, &ts);
  return uint64_t(ts.tv_sec) * 1'000'000'000u + uint64_t(ts.tv_nsec);
}

// The VCU SIL's driver frame (kms-vcu lib/vcu_sim/sim_inputs.hpp, SIM_DRIVER_INPUTS): throttle
// and brake 0..10000 of their travel, steering in raw counts, the BSPD bit, little endian.
// Steering sits at the middle: the VCU only reports it, and it isn't calibrated
constexpr uint32_t kSimDriverInputs = 0x700;
constexpr uint16_t kSteeringRawCenter = 2048;

std::array<uint8_t, 8> sim_driver_inputs(double throttle, double brake) {
  const auto travel = [](double t) { return uint16_t(std::lround(std::clamp(t, 0.0, 1.0) * 10000)); };
  const uint16_t words[3] = {travel(throttle), travel(brake), kSteeringRawCenter};
  std::array<uint8_t, 8> out{};
  for (int i = 0; i < 3; ++i) {
    out[size_t(2 * i)] = uint8_t(words[i]);
    out[size_t(2 * i + 1)] = uint8_t(words[i] >> 8);
  }
  return out;
}

// A message of the CAN codec (ksu_can.hpp). The codec rounds and saturates to each field
template <class M>
void send(SocketCanSender& out, const M& m) {
  uint8_t data[8];
  const uint8_t len = m.encode(data);
  out.send(M::kId, M::kExtended, data, len);
}

// The plant's state and outputs by name, looked up once
struct Signals {
  int X, Y, psi, vx, vy, r, bus_v, soc, pack_temp, omega[4], kappa[4];
  int ax, ay, motor_torque, motor_rpm, bus_i, fz[4];
  int torque_cmd, steer, brake_torque, drs;
  // The hub motors' (the plant has them for every vehicle; a variant without ignores them)
  int hub_cmd[4], hub_torque[4], hub_ratio;
  // Where the energy goes: the hub motors' and the drivetrain's power, and the drag force
  int hub_power, drive_power, drag;

  explicit Signals(const PlantModel& m) {
    const auto need = [](int i, const char* name) {
      if (i < 0) {
        throw std::runtime_error(std::string("the plant has no ") + name);
      }
      return i;
    };
    X = need(m.state_index("X"), "X");
    Y = need(m.state_index("Y"), "Y");
    psi = need(m.state_index("psi"), "psi");
    vx = need(m.state_index("vx"), "vx");
    vy = need(m.state_index("vy"), "vy");
    r = need(m.state_index("r"), "r");
    bus_v = need(m.state_index("bus_v"), "bus_v");
    soc = need(m.state_index("soc"), "soc");
    pack_temp = need(m.state_index("pack_temp"), "pack_temp");
    const char* wheels[] = {"fl", "fr", "rl", "rr"};
    for (int w = 0; w < 4; ++w) {
      omega[w] = need(m.state_index(std::string("omega_") + wheels[w]), "omega");
      kappa[w] = need(m.state_index(std::string("kappa_") + wheels[w]), "kappa");
      fz[w] = need(m.output_index(std::string("fz_") + wheels[w]), "fz");
      hub_cmd[w] = need(m.input_index(std::string("hub_cmd_") + wheels[w]), "hub_cmd");
      hub_torque[w] = need(m.output_index(std::string("hub_torque_") + wheels[w]), "hub_torque");
    }
    hub_ratio = need(m.param_index("hub_ratio"), "hub_ratio");
    hub_power = need(m.output_index("hub_power"), "hub_power");
    drive_power = need(m.output_index("drive_power"), "drive_power");
    drag = need(m.output_index("drag"), "drag");
    ax = need(m.output_index("ax"), "ax");
    ay = need(m.output_index("ay"), "ay");
    motor_torque = need(m.output_index("motor_torque"), "motor_torque");
    motor_rpm = need(m.output_index("motor_rpm"), "motor_rpm");
    bus_i = need(m.output_index("bus_i"), "bus_i");
    torque_cmd = need(m.input_index("torque_cmd"), "torque_cmd");
    steer = need(m.input_index("steer"), "steer");
    brake_torque = need(m.input_index("brake_torque"), "brake_torque");
    drs = need(m.input_index("drs"), "drs");
  }
};

class CanOut {
 public:
  CanOut(const std::string& inv, const std::string& daq) : inv_(inv), daq_(daq) {}

  // With this, the wheel speeds and the VectorNav go out with its noise and bias
  void set_noise(ksu_daq::sim::StateSensorNoise noise) { noise_.emplace(std::move(noise)); }

  void send(const PlantModel& m, const Signals& s, const Track& track, const ksu_daq::models::CmOutputs& cm) {
    const auto& x = m.state();
    const auto& y = m.outputs();

#ifdef KSU_CAN_HAS_M165_Motor_Position_Info
    ksu::can::M165_Motor_Position_Info m165;
    m165.INV_Motor_Speed = static_cast<int16_t>(std::clamp(std::round(y[s.motor_rpm]), -32768.0, 32767.0));
    ::send(inv_, m165);
    ksu::can::M166_Current_Info m166;
    m166.INV_DC_Bus_Current = y[s.bus_i];
    ::send(inv_, m166);
    ksu::can::M167_Voltage_Info m167;
    m167.INV_DC_Bus_Voltage = x[s.bus_v];
    ::send(inv_, m167);
    ksu::can::M172_Torque_And_Timer_Info m172;
    m172.INV_Torque_Feedback = y[s.motor_torque];
    ::send(inv_, m172);
    // The inverter's own state: the model's (the VSM, the enable lockout, its faults)
    ksu::can::M170_Internal_States m170;
    m170.INV_VSM_State = static_cast<uint8_t>(cm.vsm_state);
    m170.INV_Inverter_State = cm.inverter_state;
    m170.INV_Inverter_Enable_State = cm.enable_state;
    m170.INV_Inverter_Enable_Lockout = cm.enable_lockout;
    m170.INV_Direction_Command = cm.direction;
    ::send(inv_, m170);
    ksu::can::M171_Fault_Codes m171;
    m171.INV_Run_Fault_Lo = cm.run_fault_lo;
    m171.INV_Run_Fault_Hi = cm.run_fault_hi;
    m171.INV_Post_Fault_Lo = cm.post_fault_lo;
    m171.INV_Post_Fault_Hi = cm.post_fault_hi;
    ::send(inv_, m171);
#endif
#ifdef KSU_CAN_HAS_inv_fl_erpm_duty_voltage
    // The four DTI HV500s (the hub cars): what the VCU reads of each, as its own sim sends it
    // (kms-vcu lib/vcu_sim sim_car.cpp hub_feedback): electrical rpm and the DC input voltage,
    // and the DC current, the pack's shared out by each hub's mechanical power
    double power[4], total = 0;
    for (int w = 0; w < 4; ++w) {
      power[w] = std::abs(y[s.hub_torque[w]] * x[s.omega[w]] * m.params()[size_t(s.hub_ratio)]);
      total += power[w];
    }
    const auto erpm = [&](int w) {
      const double rpm = x[s.omega[w]] * m.params()[size_t(s.hub_ratio)] * 60 / (2 * kPi);
      return static_cast<int32_t>(std::lround(std::clamp(rpm * kDtiPolePairs, -2.0e9, 2.0e9)));
    };
    const auto dc = [&](int w) { return y[s.bus_i] * (total > 1 ? power[w] / total : 0.25); };
    // The AC current (A peak) for the torque each hub makes, the inverse of the command's
    // (kDtiKt: N m per A rms), which the VCU reads back as the motor's torque (DtiHv500::on_frame)
    const auto ac = [&](int w) { return y[s.hub_torque[w]] * std::sqrt(2.0) / kDtiKt; };
    const auto volts = static_cast<int16_t>(std::lround(x[s.bus_v]));
#define KSU_DTI_FEEDBACK(w, pos)                \
  {                                             \
    ksu::can::inv_##pos##_erpm_duty_voltage e;  \
    e.Actual_ERPM = erpm(w);                    \
    e.Actual_InputVoltage = volts;              \
    ::send(inv_, e);                            \
    ksu::can::inv_##pos##_ac_dc_current c;      \
    c.Actual_ACCurrent = ac(w);                 \
    c.Actual_DCCurrent = dc(w);                 \
    ::send(inv_, c);                            \
  }
    KSU_DTI_FEEDBACK(0, fl)
    KSU_DTI_FEEDBACK(1, fr)
#ifdef KSU_CAN_HAS_inv_rl_erpm_duty_voltage  // awd_emrax_dti: DTIs on the front axle only
    KSU_DTI_FEEDBACK(2, rl)
    KSU_DTI_FEEDBACK(3, rr)
#endif
#undef KSU_DTI_FEEDBACK
#endif

    // Wheel speeds, rpm: the four frames share a layout
    const auto rpm = [&](int w) {
      const double truth = std::abs(x[s.omega[w]]) * 60 / (2 * kPi);
      return static_cast<uint16_t>(std::clamp(noise_ ? noise_->wheel_rpm(truth) : truth, 0.0, 65535.0));
    };
    ksu::can::an1_fl_wheelspeed fl;
    fl.wheel_rpm = rpm(0);
    ::send(daq_, fl);
    ksu::can::an1_fr_wheelspeed fr;
    fr.wheel_rpm = rpm(1);
    ::send(daq_, fr);
    ksu::can::an1_rl_wheelspeed rl;
    rl.wheel_rpm = rpm(2);
    ::send(daq_, rl);
    ksu::can::an1_rr_wheelspeed rr;
    rr.wheel_rpm = rpm(3);
    ::send(daq_, rr);

    // The VectorNav: NED velocity, body accelerations and rates (x forward, y right, z down),
    // heading clockwise from north. The plant's frame is x east, y north, psi counter-clockwise
    // from east, y left
    const double psi = x[s.psi];
    const double east = x[s.vx] * std::cos(psi) - x[s.vy] * std::sin(psi);
    const double north = x[s.vx] * std::sin(psi) + x[s.vy] * std::cos(psi);
    ksu_daq::sim::VectorNavReading vn;
    vn.v_north = north;
    vn.v_east = east;
    vn.accel_x = y[s.ax];
    vn.accel_y = -y[s.ay];
    vn.wz = -x[s.r];
    vn.yaw_deg = std::remainder(90 - psi * 180 / kPi, 360);
    track.to_lat_lon(x[s.X], x[s.Y], vn.lat_deg, vn.lon_deg);
    if (noise_) {
      vn = noise_->vectornav(vn);
    }
    ksu::can::vectornav_velocity vel;
    vel.vn_v_n = vn.v_north;
    vel.vn_v_e = vn.v_east;
    ::send(daq_, vel);
    ksu::can::vectornav_acceleration acc;
    acc.vn_accel_x = vn.accel_x;
    acc.vn_accel_y = vn.accel_y;
    acc.vn_accel_z = -9.81;
    ::send(daq_, acc);
    ksu::can::vectornav_gyro gyro;
    gyro.vn_W_z = vn.wz;
    ::send(daq_, gyro);
    ksu::can::vectornav_attitude att;
    att.vn_yaw = vn.yaw_deg;
    ::send(daq_, att);
    ksu::can::vectornav_position pos;
    pos.vn_latitude = vn.lat_deg;
    pos.vn_longitude = vn.lon_deg;
    ::send(daq_, pos);
  }

  uint64_t failed() const { return inv_.failed() + daq_.failed(); }
  const SocketCanSender& inv() const { return inv_; }
  const SocketCanSender& daq() const { return daq_; }

 private:
  SocketCanSender inv_, daq_;
  std::optional<ksu_daq::sim::StateSensorNoise> noise_;
};

foxglove::messages::Quaternion yaw_quaternion(double yaw) {
  return foxglove::messages::Quaternion{0, 0, std::sin(yaw / 2), std::cos(yaw / 2)};
}

// The track, and the racing line a lap plan drives (if there is one)
foxglove::messages::SceneUpdate track_scene(const Track& track, const ksu_daq::sim::Plan* plan) {
  foxglove::messages::SceneEntity e;
  e.frame_id = "world";
  e.id = "track";

  // The ground: grass a good way past the track all round, just under the road
  double x_lo = 1e9, x_hi = -1e9, y_lo = 1e9, y_hi = -1e9;
  for (size_t i = 0; i < track.x.size(); ++i) {
    x_lo = std::min(x_lo, track.x[i]);
    x_hi = std::max(x_hi, track.x[i]);
    y_lo = std::min(y_lo, track.y[i]);
    y_hi = std::max(y_hi, track.y[i]);
  }
  constexpr double kGrassMargin = 60;
  foxglove::messages::CubePrimitive ground;
  ground.pose = foxglove::messages::Pose{foxglove::messages::Vector3{(x_lo + x_hi) / 2, (y_lo + y_hi) / 2, -0.06},
                                         foxglove::messages::Quaternion{0, 0, 0, 1}};
  ground.size = foxglove::messages::Vector3{x_hi - x_lo + 2 * kGrassMargin, y_hi - y_lo + 2 * kGrassMargin, 0.1};
  ground.color = foxglove::messages::Color{0.22, 0.42, 0.2, 1};
  e.cubes.push_back(ground);

  // The road between the edges: two triangles a segment, round the loop if it's closed
  const size_t n = track.left_x.size();
  if (n >= 2 && track.right_x.size() == n) {
    foxglove::messages::TriangleListPrimitive road;
    road.color = foxglove::messages::Color{0.3, 0.3, 0.32, 1};
    for (size_t i = 0; i < n; ++i) {
      road.points.push_back(foxglove::messages::Point3{track.left_x[i], track.left_y[i], 0});
      road.points.push_back(foxglove::messages::Point3{track.right_x[i], track.right_y[i], 0});
    }
    const size_t segments = track.closed ? n : n - 1;
    for (size_t i = 0; i < segments; ++i) {
      const auto l0 = uint32_t(2 * i), r0 = l0 + 1, l1 = uint32_t(2 * ((i + 1) % n)), r1 = l1 + 1;
      road.indices.insert(road.indices.end(), {l0, r0, l1, r0, r1, l1});
    }
    e.triangles.push_back(std::move(road));

    // The start/finish line, across the road where the centerline starts
    foxglove::messages::LinePrimitive start;
    start.type = foxglove::messages::LinePrimitive::LineType::LINE_STRIP;
    start.thickness = 0.4;
    start.color = foxglove::messages::Color{1, 1, 1, 1};
    start.points = {foxglove::messages::Point3{track.left_x[0], track.left_y[0], 0.01},
                    foxglove::messages::Point3{track.right_x[0], track.right_y[0], 0.01}};
    e.lines.push_back(std::move(start));
  }

  for (const auto& c : track.cones) {
    // A DV track's cones are coloured as the rules have them (DD.1.1), the large orange ones
    // bigger (285 x 505 mm against 228 x 325). FSAE Michigan's are all orange; blue left and
    // yellow right read better here
    const std::string color = !c.color.empty() ? c.color : c.role != "course" ? "orange" : c.side == "left" ? "blue" : "yellow";
    const bool large = color == "orange_large";
    const double base = large ? 0.285 : 2 * track.cone_radius, height = large ? 0.505 : 0.32;
    foxglove::messages::CylinderPrimitive cone;
    cone.pose = foxglove::messages::Pose{foxglove::messages::Vector3{c.x, c.y, height / 2}, foxglove::messages::Quaternion{0, 0, 0, 1}};
    cone.size = foxglove::messages::Vector3{base, base, height};
    cone.bottom_scale = 1;
    cone.top_scale = 0.15;
    cone.color = color == "blue"     ? foxglove::messages::Color{0.1, 0.3, 1, 1}
                 : color == "yellow" ? foxglove::messages::Color{1, 0.85, 0, 1}
                                     : foxglove::messages::Color{1, 0.45, 0, 1};
    e.cylinders.push_back(cone);
  }
  foxglove::messages::LinePrimitive line;
  line.type = foxglove::messages::LinePrimitive::LineType::LINE_LOOP;
  line.thickness = 0.05;
  line.color = foxglove::messages::Color{1, 1, 1, 0.35};
  for (size_t i = 0; i < track.x.size(); ++i) {
    line.points.push_back(foxglove::messages::Point3{track.x[i], track.y[i], 0.01});
  }
  e.lines.push_back(line);
  if (plan != nullptr) {
    foxglove::messages::LinePrimitive racing;
    racing.type = foxglove::messages::LinePrimitive::LineType::LINE_LOOP;
    racing.thickness = 0.08;
    racing.color = foxglove::messages::Color{0.1, 0.9, 0.3, 0.8};
    for (size_t i = 0; i < plan->x.size(); ++i) {
      racing.points.push_back(foxglove::messages::Point3{plan->x[i], plan->y[i], 0.02});
    }
    e.lines.push_back(std::move(racing));
  }
  foxglove::messages::SceneUpdate u;
  u.entities.push_back(std::move(e));
  return u;
}

foxglove::messages::SceneUpdate car_scene(const PlantModel& m, const Signals& s, double wheelbase, double track_width) {
  foxglove::messages::SceneEntity e;
  e.frame_id = "car";
  e.id = "car";
  e.frame_locked = true;
  foxglove::messages::CubePrimitive body;
  body.pose = foxglove::messages::Pose{foxglove::messages::Vector3{0, 0, 0.35}, foxglove::messages::Quaternion{0, 0, 0, 1}};
  body.size = foxglove::messages::Vector3{wheelbase + 1.2, 0.8, 0.5};
  body.color = foxglove::messages::Color{0.55, 0.0, 0.85, 1};  // KSU purple
  e.cubes.push_back(body);
  const double steer = m.inputs()[size_t(s.steer)];
  for (int w = 0; w < 4; ++w) {
    const double x = w < 2 ? wheelbase / 2 : -wheelbase / 2;
    const double y = w % 2 == 0 ? track_width / 2 : -track_width / 2;
    // A cylinder's axis is z: lay it on y, then steer the fronts
    const double yaw = w < 2 ? steer : 0;
    foxglove::messages::CylinderPrimitive wheel;
    wheel.pose = foxglove::messages::Pose{
      foxglove::messages::Vector3{x, y, 0.229},
      foxglove::messages::Quaternion{std::cos(yaw / 2) * std::sin(kPi / 4), std::sin(yaw / 2) * std::sin(kPi / 4),
                           std::sin(yaw / 2) * std::cos(kPi / 4), std::cos(yaw / 2) * std::cos(kPi / 4)}};
    wheel.size = foxglove::messages::Vector3{0.458, 0.458, 0.2};
    wheel.bottom_scale = wheel.top_scale = 1;
    wheel.color = foxglove::messages::Color{0.08, 0.08, 0.08, 1};
    e.cylinders.push_back(wheel);
  }
  foxglove::messages::SceneUpdate u;
  u.entities.push_back(std::move(e));
  return u;
}

}  // namespace

int main(int argc, char** argv) {
  ksu_daq::core::block_shutdown_signals();
  int exit_code = 0;
  const auto options = parse_options(argc, argv, exit_code);
  if (!options) {
    return exit_code;
  }
  const Options o = *options;

  std::string error;
  auto plant = PlantModel::load(o.plant, error);
  const auto track = Track::load(o.track, error);
  const auto params = ksu_daq::models::VehicleParams::load(o.params, error);
  if (!plant || !track || !params) {
    spdlog::critical("{}", error);
    return 1;
  }
  if (o.tire_scale > 0) {
    const int i = plant->param_index("tire_scale");
    if (i < 0) {
      spdlog::critical("{}: no tire_scale to set", o.plant);
      return 1;
    }
    plant->params()[size_t(i)] = o.tire_scale;
    spdlog::info("tyre grip scale {}", o.tire_scale);
  }
  const auto car = [&](const char* name, double fallback) {
    const auto* p = params->find(name);
    return p != nullptr ? p->value : fallback;
  };
  const double steer_ratio = car("steer_ratio", 4.5);
  const double max_brake = car("max_brake_torque", 1500);
  const double wheelbase = car("wheelbase", 1.6);
  const double track_width = car("track_front", 1.2);
  std::optional<Signals> s;
  try {
    s.emplace(*plant);
  } catch (const std::exception& e) {
    spdlog::critical("{}: {}", o.plant, e.what());
    return 1;
  }

  // With --autodrive, kmslap's driver on its lap plan for this track
  std::optional<ksu_daq::sim::Plan> plan;
  std::optional<ksu_daq::sim::PlanFollower> driver;
  if (o.autodrive) {
    const std::string plan_path =
      !o.plan.empty() ? o.plan
                      : std::string(KSU_DAQ_SHARE_DIR) + "/plans/" + std::filesystem::path(o.track).stem().string() + "_" +
                          plant->vehicle() + ".json";
    plan = ksu_daq::sim::Plan::load(plan_path, error);
    if (!plan) {
      spdlog::critical("{}", error);
      return 1;
    }
    if (!o.lateral.empty()) {
      plan->lateral = o.lateral;
    }
    spdlog::info("autodrive: {} (plan {:.2f} s, {} steering)", plan_path, plan->lap_time, plan->lateral);
  }

  // The car at the start of the track, along it; with a plan, rolling at its first point and
  // speed
  const double tire_radius = car("tire_radius", 0.229);
  const auto start = [&] {
    if (plan) {
      driver = ksu_daq::sim::PlanFollower::create(*plan, *params, error);
      if (!driver) {
        throw std::runtime_error(error);
      }
      auto& x = plant->state();
      x = plant->initial_state();
      x[size_t(s->X)] = plan->x[0];
      x[size_t(s->Y)] = plan->y[0];
      x[size_t(s->psi)] = plan->heading[0] - plan->beta_ff[0];
      x[size_t(s->vx)] = plan->v[0];
      for (const int w : s->omega) {
        x[size_t(w)] = plan->v[0] / tire_radius;
      }
      return;
    }
    plant->state() = plant->initial_state();
    plant->state()[size_t(s->X)] = track->x.front();
    plant->state()[size_t(s->Y)] = track->y.front();
    plant->state()[size_t(s->psi)] = track->heading.empty() ? std::atan2(track->y[1] - track->y[0], track->x[1] - track->x[0])
                                                            : track->heading.front();
  };
  try {
    start();
  } catch (const std::exception& e) {
    spdlog::critical("autodrive: {}", e.what());
    return 1;
  }
  // The inspection (DO.1.3) has the wheels off the ground: the body is held where it was staged,
  // and the wheels and drivetrain turn as they do
  const bool on_stands = o.mission && *o.mission == dv::Mission::kInspection;
  const auto staged = plant->state();
  // With --check, the run scored on the mission's own DV track; with --smoke, only watched.
  // Either from the VCU's status
  std::optional<ksu_daq::sim::DvScore> score;
  // The time, for what the readers hear and what goes out: the wall clock, or with --clock the
  // sim's, a millisecond a tick from the run's start (mono_ns from an offset, so nothing heard
  // before the first tick looks fresh; wall_ns from the wall clock at the start, for the stamps)
  std::atomic<int64_t> sim_mono_ns{kSimMonoBaseNs};
  const uint64_t sim_epoch_ns = realtime_ns() / 1'000'000 * 1'000'000;
  const auto mono_ns = [&]() -> int64_t { return o.lockstep ? sim_mono_ns.load() : monotonic_ns(); };
  const auto wall_ns = [&]() -> uint64_t {
    return o.lockstep ? sim_epoch_ns + uint64_t(sim_mono_ns.load() - kSimMonoBaseNs) : realtime_ns();
  };
  // A reader on its own thread, or with --clock drained by the loop on the clock's ticks
  const auto start_reader = [&](SocketCanReader& r) {
    if (o.lockstep) {
      r.open();
    } else {
      r.start();
    }
  };
  std::atomic<int> dv_status{0}, dv_reason{0}, dv_abort_reason{0};
  std::unique_ptr<SocketCanReader> dv_status_reader;
  std::optional<ksu_daq::sim::dv::FaultCheck> fault_check;
  if (o.fault) {
    fault_check.emplace(*o.fault);
  }
  std::optional<ksu_daq::sim::dv::PerceptionLossCheck> perception_check;
  if (o.perception_fault) {
    perception_check.emplace(*o.perception_fault);
  }
  int supervisor_mode = 0;  // the driver's supervisor, as it last said (0: not heard)
  bool supervisor_reason = false, sensors_alive = true;
  // The EBS test on its own track decides when to press Stop, so it follows the run too
  const bool ebs_test = o.mission && *o.mission == dv::Mission::kEbsTest && track->kind == "ebs-test" && o.stop_at < 0;
  // Trackdrive is laps of a closed track (ac18, an endurance course: there's no DV trackdrive track)
  const bool trackdrive = o.mission && *o.mission == dv::Mission::kTrackdrive;
  if (o.check) {
    if (trackdrive ? !track->closed
                   : track->kind.empty() || track->kind != dv::mission_name(*o.mission)) {
      spdlog::critical("--check: {} isn't a {} track ({})", track->name, dv::mission_name(*o.mission),
                       trackdrive ? "a closed one" : "kmslap export-dv");
      return 1;
    }
  }
  if (o.check || ebs_test) {
    score.emplace(*track);
    if (trackdrive) {
      score->set_laps(o.mission_laps);
      spdlog::info("trackdrive: {} laps of {}, scored", o.mission_laps, track->name);
    }
  }
  if (o.check || o.smoke || o.fault || o.perception_fault || ebs_test) {
    dv_status_reader = std::make_unique<SocketCanReader>(o.daq, [&](const CanFrame& f) {
      if (ksu::can::vcu_dv_status m; !f.extended && f.id == m.kId && m.decode(f.data.data(), f.len)) {
        dv_status.store(m.vcu_dv_state);
        dv_reason.store(m.vcu_dv_reason);
        dv_abort_reason.store(m.vcu_dv_abort_reason);
      }
    });
    start_reader(*dv_status_reader);
  }
  // --endurance (#538): the energy and the pack scored beside the laps. The cells must stay below
  // the lower of the datasheet's continuous discharge maximum and 60 C (EV.8.5.2: the lower of the
  // datasheet's and 60 C; the continuous figure, the conservative reading of a datasheet that gives
  // an intermittent one too) and above its minimum voltage (EV.8.4.2); 80 kW (EV.3.3.1)
  std::optional<ksu_daq::sim::EnduranceScore> endurance;
  ksu_daq::sim::BmsWatch bms_watch;
  if (o.endurance) {
    ksu_daq::sim::EnduranceLimits limits;
    if (const auto* p = params->find("pack", "temp_max_discharge_continuous_c")) {
      limits.cell_temp_max_c = std::min(60.0, p->value);
    } else {
      limits.cell_temp_max_c = 60;
    }
    if (const auto* p = params->find("pack", "v_cell_min")) {
      limits.cell_v_min = p->value;
    }
    endurance.emplace(limits);
    spdlog::info("endurance: {} laps of {} ({:.1f} km); the cells under {:.1f} C and over {:.2f} V, {:.0f} kW",
                 o.mission_laps, track->name, o.mission_laps * score->lap_length() / 1e3, limits.cell_temp_max_c,
                 limits.cell_v_min, limits.power_max_w / 1e3);
  }
  // The pack is the BMS sim's: its voltage, charge and temperature as the Orion reports them on
  // the DAQ bus, in place of the plant's own pack until the BMS is heard
  ksu_daq::sim::PackFeed pack_feed;
  SocketCanReader pack_reader(o.daq, [&](const CanFrame& f) {
    if (f.extended) {
      return;
    }
    if (ksu::can::MSGID_0X6B1 m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      pack_feed.on_voltage(m.Pack_Inst_Voltage);
    } else if (ksu::can::MSGID_0X6B2 m2; f.id == m2.kId && m2.decode(f.data.data(), f.len)) {
      pack_feed.on_temp(m2.Average_Temperature);
      bms_watch.on_low_cell_v(m2.Low_Cell_Voltage);
    } else if (ksu::can::MSGID_0X6B3 m3; f.id == m3.kId && m3.decode(f.data.data(), f.len)) {
      pack_feed.on_soc(m3.Pack_SOC / 100.0);
      bms_watch.on_soc(m3.Pack_SOC / 100.0);
    } else if (ksu::can::bms_cell_temps m6; f.id == m6.kId && m6.decode(f.data.data(), f.len)) {
      // Every sensor's, 0.5 C; 0xFF (87.5 C decoded) is no sensor
      for (const double c : {m6.bms_cell_temp_a, m6.bms_cell_temp_b, m6.bms_cell_temp_c, m6.bms_cell_temp_d,
                             m6.bms_cell_temp_e, m6.bms_cell_temp_f, m6.bms_cell_temp_g}) {
        if (c < 87.25) {
          bms_watch.on_cell_temp(c);
        }
      }
    }
  });
  start_reader(pack_reader);
  spdlog::info("ksu_daq_plant: {} ({}) on {}, {} cones; CAN {} and {}; Foxglove {}:{}", plant->vehicle(),
               plant->generated_by(), track->name, track->cones.size(), o.inv, o.daq, o.host, o.port);

  // The inverter: the shared CM200DX model (sim/devices). The reader's thread hands it each M192
  // the VCU sends; the loop steps it and takes the torque it delivers (0 until it's running)
  ksu_daq::models::CascadiaCm cm;
  std::mutex cm_mutex;
  std::optional<ksu_daq::models::CmCommand> cm_pending;
  std::atomic<bool> cm_clear_faults{false};  // M193: parameter 0x14 (Clear Faults) written 0
  double vcu_torque = 0;
  std::atomic<uint64_t> vcu_frames{0};
  // Its state machine from vcu_status (sent on every bus), -1 until heard
  std::atomic<int> vcu_state{-1};
  // Its commands to the Driverless System's actuators: each good vcu_dv_actuators (its CRC and
  // counter checked, as an actuator would) and when it came
  ksu::can::Rx<ksu::can::vcu_dv_actuators> actuators_rx;  // the reader's thread only
  std::atomic<bool> act_steer_enable{false};
  std::atomic<double> act_steer_deg{0}, act_brake_bar{0};
  std::atomic<int64_t> act_heard_ns{0};
  // The hub cars' four DTI HV500s: the VCU's AC current command (A peak) and drive enable for
  // each, which the plant's hub motors take as torque (kDtiKt). No command timeout modelled:
  // the VCU sends 0 A and disables them when it isn't driving
  std::array<std::atomic<double>, 4> dti_amps{};
  std::array<std::atomic<bool>, 4> dti_enable{};
  SocketCanReader reader(o.inv, [&](const CanFrame& f) {
#ifdef KSU_CAN_HAS_inv_fl_setaccurrent
    if (f.extended) {
#define KSU_DTI_COMMAND(w, pos)                                                         \
  if (ksu::can::inv_##pos##_setaccurrent m; f.id == m.kId && m.decode(f.data.data(), f.len)) { \
    dti_amps[w].store(m.CMD_TargetAcCurrent);                                           \
    vcu_frames.fetch_add(1);                                                            \
  }                                                                                     \
  if (ksu::can::inv_##pos##_setdriveenable m; f.id == m.kId && m.decode(f.data.data(), f.len)) { \
    dti_enable[w].store(m.CMD_DriveEnable != 0);                                        \
  }
      KSU_DTI_COMMAND(0, fl)
      KSU_DTI_COMMAND(1, fr)
#ifdef KSU_CAN_HAS_inv_rl_setaccurrent  // awd_emrax_dti: DTIs on the front axle only
      KSU_DTI_COMMAND(2, rl)
      KSU_DTI_COMMAND(3, rr)
#endif
#undef KSU_DTI_COMMAND
    }
#endif
    if (ksu::can::vcu_status m; !f.extended && f.id == m.kId && m.decode(f.data.data(), f.len)) {
      vcu_state.store(m.vcu_statemachine_state);
    }
    if (!f.extended && f.id == ksu::can::vcu_dv_actuators::kId &&
        actuators_rx.on_frame(f.data.data(), f.len, uint32_t(mono_ns() / 1'000'000)) ==
            ksu::can::Rx<ksu::can::vcu_dv_actuators>::OK) {
      const auto& m = actuators_rx.msg;
      act_steer_enable.store(m.vcu_dv_steering_enable);
      act_steer_deg.store(m.vcu_dv_steering_target);
      act_brake_bar.store(m.vcu_dv_brake_target);
      act_heard_ns.store(mono_ns());
    }
#ifdef KSU_CAN_HAS_M192_Command_Message
    if (ksu::can::M192_Command_Message m; !f.extended && f.id == m.kId && m.decode(f.data.data(), f.len)) {
      ksu_daq::models::CmCommand c;
      c.torque_nm = m.VCU_INV_Torque_Command;
      c.torque_limit_nm = m.VCU_INV_Torque_Limit_Command;
      c.enable = m.VCU_INV_Inverter_Enable;
      c.direction = m.VCU_INV_Direction_Command;
      c.counter = static_cast<uint8_t>(m.VCU_INV_Rolling_Counter);
      {
        const std::lock_guard lock(cm_mutex);
        cm_pending = c;  // the latest one: a step takes one message
      }
      vcu_frames.fetch_add(1);
    }
    // The VCU's Clear Faults (5.6.2): parameter 0x14 written 0, on entering TS enabled
    if (ksu::can::M193_Read_Write_Param_Command m;
        !f.extended && f.id == m.kId && m.decode(f.data.data(), f.len) && m.VCU_INV_Parameter_Address == 0x14 &&
        m.VCU_INV_Parameter_RW_Command == 1 && m.VCU_INV_Parameter_Data == 0) {
      cm_clear_faults.store(true);
    }
#else
    (void)f;
#endif
  });
  start_reader(reader);

  // With --mission: the stub hardware, and what the VCU's pins tell it (SIM_VCU_OUTPUTS, from
  // its SIL on the --to-vcu interface)
  std::optional<dv::DvHardware> dv_hw;
  std::atomic<uint8_t> vcu_out0{0}, vcu_out1{0};
  std::atomic<int64_t> vcu_out_heard_ns{0};
  std::unique_ptr<SocketCanReader> vcu_out_reader;
  if (o.mission) {
    dv_hw.emplace();
    dv_hw->select(*o.mission);
    dv_hw->set_dsms(true);
    vcu_out_reader = std::make_unique<SocketCanReader>(o.to_vcu, [&](const CanFrame& f) {
      if (!f.extended && f.id == dv::kSimVcuOutputs && f.len == 8) {
        vcu_out0.store(f.data[0]);
        vcu_out1.store(f.data[1]);
        vcu_out_heard_ns.store(mono_ns());
      }
    });
    start_reader(*vcu_out_reader);
    spdlog::info("driverless: {} selected, the DSMS on; Go {}{}", dv::mission_name(*o.mission),
                 o.go_after > 0 ? fmt::format("{:.0f} s after Ready", o.go_after) : "from the gamepad",
                 o.stop_at >= 0 ? fmt::format(", Stop at {:.0f} s", o.stop_at) : "");
  }
  // With --mission: the cone sensors, on the stack's transport. The stack is told only what a
  // detector would say; a failure here costs the stack its eyes, not the run its checks
  std::unique_ptr<ksu_autonomy::Session> stack_session;
  std::unique_ptr<ksu_daq::plant::ConePublisher> cone_sensors;
  // With --clock: the sim's clock, on the same transport, nothing on it dropped
  std::unique_ptr<ksu_autonomy::lockstep::Clock> sim_clock;
  if (o.lockstep) {
    auto transport = o.transport;
    transport.lossless = true;
    try {
      stack_session = std::make_unique<ksu_autonomy::Session>(transport);
      sim_clock = std::make_unique<ksu_autonomy::lockstep::Clock>(
          *stack_session, o.clock_members, std::chrono::milliseconds(std::lround(o.clock_timeout_s * 1000)));
    } catch (const std::exception& e) {
      spdlog::critical("the sim's clock: can't run it under run {}: {}", o.transport.run, e.what());
      return 1;
    }
  }
  // --truth-pose: the car's true pose, for the sim's renderer (sim/gazebo), counted on the clock's ticks
  std::unique_ptr<ksu_autonomy::Publisher> truth_pose;
  uint64_t truth_poses = 0;
  if (o.truth_pose) {
    if (!sim_clock) {
      spdlog::critical("--truth-pose is for --clock: a renderer steps on the sim's clock");
      return 1;
    }
    truth_pose = std::make_unique<ksu_autonomy::Publisher>(*stack_session);
  }
  if (o.mission) {
    std::string sensors_error;
    if (const auto configs = ksu_daq::sim::load_cone_sensors(o.sensors, sensors_error)) {
      try {
        if (!stack_session) {
          stack_session = std::make_unique<ksu_autonomy::Session>(o.transport);
        }
        cone_sensors = std::make_unique<ksu_daq::plant::ConePublisher>(*stack_session, *configs, 1);
        spdlog::info("cone sensors: {} under {}", cone_sensors->sensors(), stack_session->prefix());
      } catch (const std::exception& e) {
        spdlog::error("cone sensors: can't publish under run {}: {}", o.transport.run, e.what());
      }
    } else {
      spdlog::error("cone sensors: {}", sensors_error);
    }
  }
  // The plant is a node of the stack too (ksu/<run>/@alive/plant, its sensors' tokens beside it)
  std::unique_ptr<ksu_autonomy::Alive> plant_alive;
  // --fault perception-lost: what the driver's supervisor says of itself (supervisor/status)
  std::unique_ptr<ksu_autonomy::Subscriber> supervisor_status;
  if (stack_session) {
    plant_alive = std::make_unique<ksu_autonomy::Alive>(*stack_session, "plant");
  }
  if (perception_check) {
    if (!cone_sensors || cone_sensors->sensors() == 0) {
      spdlog::critical("--fault {}: there are no cone sensors to lose", o.perception_fault->node_dies ? "perception-lost-long" : "perception-lost");
      return 1;
    }
    supervisor_status = std::make_unique<ksu_autonomy::Subscriber>(*stack_session, std::vector<std::string>{"supervisor/status"});
  }
#if !defined(KSU_CAN_HAS_M192_Command_Message) && !defined(KSU_CAN_HAS_inv_fl_setaccurrent)
  if (!o.torque_from_gamepad && !driver) {
    spdlog::warn("ksu_daq_plant: {} has neither the Cascadia's M192 nor the DTIs' commands; its inverters "
                 "(AMK) aren't wired yet",
                 KSU_VEHICLE);
  }
#endif

  CanOut can_out(o.inv, o.daq);
  if (!o.state_noise.empty()) {
    std::string noise_error;
    const auto noise = ksu_daq::sim::load_state_sensors(o.state_noise, noise_error);
    if (!noise) {
      spdlog::critical("{}", noise_error);
      return 1;
    }
    can_out.set_noise(ksu_daq::sim::StateSensorNoise(*noise, 2));
    spdlog::info("state sensors: noise and bias from {}", o.state_noise);
  }
  // With --to-vcu, the driver's side of a VCU: its sim inputs, and the dash on the inverter bus
  std::unique_ptr<SocketCanSender> vcu_inputs, dash;
  if (!o.to_vcu.empty()) {
    vcu_inputs = std::make_unique<SocketCanSender>(o.to_vcu);
    dash = std::make_unique<SocketCanSender>(o.inv);
    spdlog::info("driving the VCU: its inputs on {}, the dash on {}", o.to_vcu, o.inv);
  }
  bool vcu_ready = false, ever_ready = false;
  std::unique_ptr<Gamepad> pad;
  if (!o.gamepad.empty()) {
    pad = std::make_unique<Gamepad>(o.gamepad);
    spdlog::info("gamepad {}: steering axis {}, brake axis {}{}", o.gamepad, o.steer_axis, o.brake_axis,
                 o.torque_from_gamepad ? fmt::format(", throttle axis {} (no VCU)", o.throttle_axis) : "");
  }

  // Foxglove
  foxglove::WebSocketServerOptions server_options;
  server_options.name = "ksu_daq_plant";
  server_options.host = o.host;
  server_options.port = o.port;
  auto server = foxglove::WebSocketServer::create(std::move(server_options));
  if (!server.has_value()) {
    spdlog::critical("Foxglove server on {}:{}: {}", o.host, o.port, foxglove::strerror(server.error()));
    return 1;
  }
  // The same channels into an MCAP, to watch a run again (or a CI run) in Foxglove
  std::optional<foxglove::McapWriter> recording;
  if (!o.record.empty()) {
    foxglove::McapWriterOptions mcap_options;
    mcap_options.path = o.record;
    auto writer = foxglove::McapWriter::create(mcap_options);
    if (!writer.has_value()) {
      spdlog::critical("{}: {}", o.record, foxglove::strerror(writer.error()));
      return 1;
    }
    recording.emplace(std::move(*writer));
    spdlog::info("recording to {}", o.record);
  }
  auto track_channel = foxglove::messages::SceneUpdateChannel::create("/plant/track");
  auto car_channel = foxglove::messages::SceneUpdateChannel::create("/plant/car");
  auto tf_channel = foxglove::messages::FrameTransformChannel::create("/tf");
  // Where the car is on the earth, for a Map panel: the track's frame is placed on it
  auto fix_channel = foxglove::messages::LocationFixChannel::create("/plant/fix");
  foxglove::Schema state_schema;
  state_schema.name = "ksu_daq.PlantState";
  state_schema.encoding = "jsonschema";
  static const std::string kStateSchema = R"({"type":"object"})";
  state_schema.data = reinterpret_cast<const std::byte*>(kStateSchema.data());
  state_schema.data_len = kStateSchema.size();
  auto state_channel = foxglove::RawChannel::create("/plant/state", "json", std::move(state_schema));
  if (!track_channel.has_value() || !car_channel.has_value() || !tf_channel.has_value() || !fix_channel.has_value() || !state_channel.has_value()) {
    spdlog::critical("can't make the Foxglove channels");
    return 1;
  }
  const auto track_update = track_scene(*track, plan ? &*plan : nullptr);

  const int substeps = std::max(1, int(std::lround(1e-3 / plant->dt())));
  // With --clock: the readers the loop drains, every frame sent so far by the plant on each bus,
  // and the members, all there before the first tick
  std::vector<SocketCanReader*> readers{&pack_reader, &reader};
  for (auto* r : {dv_status_reader.get(), vcu_out_reader.get()}) {
    if (r != nullptr) {
      readers.push_back(r);
    }
  }
  const auto own_sent = [&] {
    ksu_autonomy::lockstep::FrameCounts sent;
    if (truth_poses > 0) {
      sent["sim/truth/pose"] = truth_poses;  // not a bus: the poses a renderer waits for
    }
    sent[can_out.inv().interface()] += can_out.inv().sent();
    sent[can_out.daq().interface()] += can_out.daq().sent();
    for (const auto* out : {vcu_inputs.get(), dash.get()}) {
      if (out != nullptr) {
        sent[out->interface()] += out->sent();
      }
    }
    return sent;
  };
  if (sim_clock) {
    spdlog::info("the sim's clock: lockstep under {}, with {}", stack_session->prefix(),
                 o.clock_members.empty() ? std::string("no members") : fmt::format("{}", fmt::join(o.clock_members, ", ")));
    if (const auto missing = sim_clock->wait_for_members(std::chrono::seconds(60)); !missing.empty()) {
      spdlog::critical("the sim's clock: never joined in 60 s: {}", fmt::join(missing, ", "));
      return 1;
    }
  }
  std::vector<std::string> clock_failures;  // --clock: members lost, which fails the run
  int64_t next = monotonic_ns();
  uint64_t tick = 0, late = 0;
  double sim_time = 0;
  bool reset_held = false;
  ksu_daq::sim::DriverCommand cmd;
  int laps_seen = 0;
  double lap_start = 0;
  std::set<size_t> cones_hit;
  // With --laps: what was wrong with the run, and whether it's over
  constexpr uint64_t kReadyWithinTicks = 15'000;
  std::vector<std::string> failures;
  bool finished = false;
  // Driverless: when the light went steady yellow (-1: it isn't), the buttons held, what was
  // last logged
  double ready_since = -1;
  bool go_held = false, stop_held = false, stop_sent = false;
  dv::VcuOutputs dv_last_pins;
  dv::Ebs dv_last_ebs = dv::Ebs::kUnavailable;
  DvStatus dv_last_status = DvStatus::kOff;
  bool smoke_ready = false, smoke_passed = false;
  // The rear tyres' slip ratio while the car is under power, for the summary
  struct RearSlip {
    double peak = 0, sum = 0;
    uint64_t ticks = 0;
  } rear_slip;
  int sig = 0;
  while (!finished && (sig = ksu_daq::core::wait_for_shutdown_signal(std::chrono::milliseconds(0))) == 0) {
    if (sim_clock) {
      // Lockstep: the members done with the last tick (or gone), then every frame sent before
      // this one heard, at this tick's time
      if (tick > 0) {
        // A member gone is a failed run (it isn't the run it would have been), but for the stack
        // killed on purpose (--fault stack-silent), which leaves as its process goes
        const auto waited = sim_clock->wait();
        for (const auto& name : waited.left) {
          spdlog::warn("t {:.3f} s: {} left the sim's clock", double(tick) * 1e-3, name);
          if (!(name == "stack" && o.fault && o.fault->kind == dv::FaultKind::kStackSilent)) {
            clock_failures.push_back(fmt::format("{} exited at {:.3f} s", name, double(tick) * 1e-3));
          }
        }
        for (const auto& name : waited.timed_out) {
          clock_failures.push_back(
              fmt::format("{} didn't answer the tick at {:.3f} s in {:.0f} s", name, double(tick) * 1e-3, o.clock_timeout_s));
        }
        if (!clock_failures.empty()) {
          break;
        }
      }
      sim_mono_ns.store(kSimMonoBaseNs + int64_t(tick) * kTickNs);
      const auto frames = sim_clock->frames(own_sent());
      for (auto* r : readers) {
        const auto it = frames.find(r->interface());
        r->drain(it == frames.end() ? 0 : it->second);
      }
    } else {
      next += kTickNs;
      const timespec wake{time_t(next / 1'000'000'000), long(next % 1'000'000'000)};
      clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, nullptr);
      if (monotonic_ns() - next > 10 * kTickNs) {
        ++late;
        next = monotonic_ns();  // behind by more than 10 ms: don't try to catch up
      }
    }

    // The inverter, a millisecond on: the command that came in, the bus it sees
    {
      std::optional<ksu_daq::models::CmCommand> command;
      {
        const std::lock_guard lock(cm_mutex);
        command.swap(cm_pending);
      }
      ksu_daq::models::CmInputs cm_in;
      cm_in.command = command ? &*command : nullptr;
      cm_in.dc_bus_v = plant->state()[size_t(s->bus_v)];
      cm_in.clear_faults = cm_clear_faults.exchange(false);
      vcu_torque = cm.step(1e-3, cm_in).torque_nm;
    }

    // Inputs, held through the tick's steps
    auto& in = plant->inputs();
    double steer = 0, brake = 0, throttle = 0;
    if (pad && pad->poll()) {
      // Driverless, nobody drives: the gamepad is only the remote stop's buttons (below)
      if (!dv_hw) {
        steer = -pad->axis(o.steer_axis);                   // stick left (negative) steers left (+)
        brake = (pad->axis(o.brake_axis) + 1) / 2;          // triggers rest at -1
        throttle = (pad->axis(o.throttle_axis) + 1) / 2;
      }
      const bool reset = pad->button(o.reset_button);
      if (reset && !reset_held) {
        start();
        laps_seen = 0;
        lap_start = sim_time;
        cones_hit.clear();
        spdlog::info("back to the start");
      }
      reset_held = reset;
    }
    if (driver) {
      // kmslap's driver at 100 Hz, as in its sim; its pedal through the VCU's pedal map
      if (tick % 10 == 0) {
        const auto& x = plant->state();
        cmd = (*driver)(sim_time, {x[size_t(s->X)], x[size_t(s->Y)], x[size_t(s->psi)], x[size_t(s->vx)],
                                   x[size_t(s->vy)], x[size_t(s->r)], plant->outputs()[size_t(s->ay)]});
      }
      in[size_t(s->steer)] = cmd.steering_wheel / steer_ratio;
      in[size_t(s->brake_torque)] = cmd.brake * max_brake;
      in[size_t(s->torque_cmd)] = cmd.pedal * plan->peak_torque;
      throttle = cmd.pedal;
      brake = cmd.brake;
    } else {
      in[size_t(s->steer)] = steer * kSteeringWheelMax / steer_ratio;
      in[size_t(s->brake_torque)] = brake * max_brake;
      in[size_t(s->torque_cmd)] = o.torque_from_gamepad ? throttle * kPedalMapNm : vcu_torque;
    }

    // Driving a VCU: the pedals go to it and the motor gets its torque. Until it's ready to
    // drive (and whenever it drops out), the driver holds the brake and presses RTD
    // (a driverless run has no driver: Go does it, in the VCU)
    if (vcu_inputs) {
      const bool ready = vcu_state.load() == 4;  // READY_TO_DRIVE
      if (ready != vcu_ready) {
        spdlog::info("t {:.2f} s: the VCU {} ready to drive (state {})", sim_time, ready ? "is" : "is no longer",
                     vcu_state.load());
        if (!ready && ever_ready) {
          failures.push_back(fmt::format("the VCU dropped out of ready to drive at {:.2f} s (state {})", sim_time,
                                         vcu_state.load()));
        }
        vcu_ready = ready;
        ever_ready = ever_ready || ready;
      }
      if (o.laps > 0 && !ever_ready && tick >= kReadyWithinTicks) {
        failures.push_back(fmt::format("the VCU wasn't ready to drive within {} s (state {})",
                                       kReadyWithinTicks / 1000, vcu_state.load()));
        finished = true;
      }
      if (!ready) {
        throttle = 0;
        // Nobody's in the car in a driverless run (DT.1.1.4): no brake pedal for the VCU to see
        brake = dv_hw ? 0 : kRtdBrake;
        in[size_t(s->brake_torque)] = ever_ready ? max_brake : 0;
      }
      in[size_t(s->torque_cmd)] = vcu_torque;
      if (tick % 10 == 0) {
        vcu_inputs->send(kSimDriverInputs, false, sim_driver_inputs(throttle, brake).data(), 8);
      }
      if (tick % 100 == 0) {
        ksu::can::dash_buttons d;
        d.dash_button5status = !ready && !dv_hw;  // a driverless run has no RTD: Go does it
        send(*dash, d);
      }
    }

    // A driverless run: the stub hardware takes the VCU's latest commands, the DSO and the
    // remote stop press their buttons, and the hardware tells the VCU what it sees. Nobody's in
    // the car, so the steering is the actuator's (or straight ahead) and the brakes the DSB's
    // or the EBS's. (Ready to drive comes from the VCU on Go: no RTD button)
    if (dv_hw) {
      const int64_t now_ns = mono_ns();
      const double run_s = double(tick) * 1e-3;
      const uint8_t out[8] = {vcu_out0.load(), vcu_out1.load(), 0, 0, 0, 0, 0, 0};
      const dv::VcuOutputs pins =
          now_ns - vcu_out_heard_ns.load() < kVcuOutputsStaleNs ? dv::decode_vcu_outputs(out) : dv::VcuOutputs{};
      dv::VcuCommands c;
      c.relay_closed = pins.relay_closed;
      c.actuators_fresh = now_ns - act_heard_ns.load() <= kActuatorsStaleNs;
      c.steering_enable = act_steer_enable.load();
      c.steering_target_deg = act_steer_deg.load();
      c.brake_target_bar = act_brake_bar.load();

      // The DSO presses Go once the light's been yellow and steady (Ready) for --go-after, and
      // again after as long if it's still Ready. Stop at --stop-at. Or the gamepad's buttons
      const bool steady_yellow = pins.light == dv::Light::kYellow && pins.light_lit;
      if (!steady_yellow) {
        ready_since = -1;
      } else if (ready_since < 0) {
        ready_since = run_s;
      }
      if (o.go_after > 0 && ready_since >= 0 && run_s - ready_since >= o.go_after) {
        spdlog::info("t {:.2f} s: remote stop: Go", run_s);
        dv_hw->press_go();
        if (score) {
          score->go_pressed(run_s);
        }
        ready_since = run_s;
      }
      if (o.stop_at >= 0 && !stop_sent && run_s >= o.stop_at) {
        spdlog::info("t {:.2f} s: remote stop: Stop", run_s);
        dv_hw->press_stop();
        stop_sent = true;
        if (score) {
          score->stop_pressed();
        }
      }
      // The EBS test: Stop once it's reached 40 km/h, past the 20 m, as the scored run decides
      if (score && !stop_sent && score->ebs_stop_due()) {
        spdlog::info("t {:.2f} s: remote stop: Stop, 40 km/h {:.1f} m along the line", run_s, score->along());
        dv_hw->press_stop();
        stop_sent = true;
        score->stop_pressed();
      }
      if (pad && pad->connected()) {
        const bool go = pad->button(o.go_button), stop = pad->button(o.stop_button);
        if (go && !go_held) {
          spdlog::info("t {:.2f} s: remote stop: Go (gamepad)", run_s);
          dv_hw->press_go();
          if (score) {
            score->go_pressed(run_s);
          }
        }
        if (stop && !stop_held) {
          spdlog::info("t {:.2f} s: remote stop: Stop (gamepad)", run_s);
          dv_hw->press_stop();
          if (score) {
            score->stop_pressed();
          }
        }
        go_held = go;
        stop_held = stop;
      }

      dv_hw->step(1e-3, c);
      if (tick % 10 == 0) {
        vcu_inputs->send(dv::kSimDvInputs, false, dv_hw->vcu_inputs().data(), 8);
      }

      // What changed, for the log: the DV relay, the EBS, the status light's colour
      if (pins.relay_closed != dv_last_pins.relay_closed) {
        spdlog::info("t {:.2f} s: the DV relay {}", run_s, pins.relay_closed ? "closed" : "open");
      }
      if (pins.light != dv_last_pins.light) {
        static constexpr const char* kLights[] = {"off", "yellow", "blue"};
        spdlog::info("t {:.2f} s: the status light {}", run_s, kLights[size_t(pins.light)]);
      }
      if (dv_hw->ebs() != dv_last_ebs) {
        static constexpr const char* kEbs[] = {"unavailable", "armed", "activated"};
        spdlog::info("t {:.2f} s: the EBS {}", run_s, kEbs[size_t(dv_hw->ebs())]);
        dv_last_ebs = dv_hw->ebs();
      }
      dv_last_pins = pins;

      // --fault: in at its time, then the run watched until Emergency and the brakes are known
      if (fault_check) {
        const ksu_daq::sim::dv::FaultCheck::Tick k{run_s, DvStatus(dv_status.load()), uint8_t(dv_reason.load()),
                                                   dv_hw->shutdown_closed(), dv_hw->ebs() == dv::Ebs::kActivated,
                                                   dv_hw->brakes_engaged(), uint8_t(dv_abort_reason.load())};
        if (fault_check->inject_now(k)) {
          spdlog::info("t {:.2f} s: fault {} ({})", run_s, dv::info(o.fault->kind).name, dv::info(o.fault->kind).rule);
          if (!dv::inject(o.fault->kind, *dv_hw, o.stack_pid)) {
            spdlog::error("couldn't inject {}", dv::info(o.fault->kind).name);
            return 1;
          }
        }
        fault_check->step(k);
        finished = fault_check->done();
      }
      // --fault perception-lost: the sensors silent (and their tokens gone, for a dying node) for
      // a while, the car watched slowing, stopping and resuming (the driver's supervisor)
      if (perception_check) {
        while (auto e = supervisor_status->receive(std::chrono::milliseconds(0))) {
          ksu::autonomy::v1::SupervisorStatus m;
          if (m.ParseFromString(e->bytes) && int(m.mode()) != supervisor_mode) {
            supervisor_mode = int(m.mode());
            spdlog::info("t {:.2f} s: the supervisor: {}{}", run_s, m.Mode_Name(m.mode()),
                         m.reason().empty() ? "" : " (" + m.reason() + ")");
          }
          supervisor_reason = !m.reason().empty();
        }
        const bool was_cut = perception_check->cut();
        perception_check->step({run_s, DvStatus(dv_status.load()), plant->state()[size_t(s->vx)], supervisor_mode,
                              supervisor_reason});
        if (perception_check->cut() != was_cut) {
          spdlog::info("t {:.2f} s: perception {}", run_s, perception_check->cut() ? "lost" : "back");
        }
        if (perception_check->tokens_gone() == sensors_alive) {
          sensors_alive = !sensors_alive;
          cone_sensors->set_alive(sensors_alive);
        }
        finished = perception_check->done();
      }

      in[size_t(s->steer)] = dv_hw->steering_engaged() ? dv_hw->steering_deg() * kPi / 180 : 0.0;
      in[size_t(s->brake_torque)] = std::max(in[size_t(s->brake_torque)],
                                             std::min(1.0, dv_hw->brake_bar() / kFullBrakeBar) * max_brake);
    }

    pack_feed.apply(plant->state(), s->bus_v, s->soc, s->pack_temp);
#ifdef KSU_CAN_HAS_inv_fl_setaccurrent
    // The hub motors: what the VCU commands each DTI (the plant lags it by torque_tau)
    for (int w = 0; w < 4; ++w) {
      in[size_t(s->hub_cmd[w])] = dti_enable[size_t(w)].load() ? dti_amps[size_t(w)].load() * kDtiKt / std::sqrt(2.0) : 0.0;
    }
#endif

    // Driving a VCU, the car holds where it starts until the VCU first lets it go
    if (!vcu_inputs || ever_ready) {
      for (int i = 0; i < substeps; ++i) {
        if (!plant->step()) {
          spdlog::critical("the plant's step failed");
          return 1;
        }
      }
      sim_time += substeps * plant->dt();
      if (in[size_t(s->torque_cmd)] > 20 && plant->state()[size_t(s->vx)] > 1) {
        const double kappa = 0.5 * (plant->state()[size_t(s->kappa[2])] + plant->state()[size_t(s->kappa[3])]);
        rear_slip.peak = std::max(rear_slip.peak, kappa);
        rear_slip.sum += kappa;
        ++rear_slip.ticks;
      }
      if (on_stands) {
        auto& body = plant->state();
        for (const int i : {s->X, s->Y, s->psi, s->vy, s->r}) {
          body[size_t(i)] = staged[size_t(i)];
        }
        // ...with no ground under the tires: no slip, so no force on the wheels but the
        // drivetrain's. The body's speed follows the rear wheels' rim speed
        body[size_t(s->vx)] = (body[size_t(s->omega[2])] + body[size_t(s->omega[3])]) / 2 * tire_radius;
      }
    }

    const auto& x = plant->state();
    const auto& y = plant->outputs();
    if (endurance) {
      // The Energy Meter: the pack's terminal voltage (the BMS's) times the current the inverters draw
      endurance->step(double(tick) * 1e-3, x[size_t(s->bus_v)], y[size_t(s->bus_i)], double(kTickNs) * 1e-9);
    }
    if (tick % 10 == 0) {
      can_out.send(*plant, *s, *track, cm.out());
      for (const size_t c : track->cones_touching(x[size_t(s->X)], x[size_t(s->Y)], x[size_t(s->psi)], 1.4, 0.7)) {
        cones_hit.insert(c);
      }
      if (dv_status_reader) {
        const DvStatus status = DvStatus(dv_status.load());
        if (status != dv_last_status) {
          static constexpr const char* kStatus[] = {"Off", "Ready", "Driving", "Emergency", "Finished"};
          const int reason = dv_reason.load();
          spdlog::info("t {:.2f} s: {}{}{}", double(tick) * 1e-3, size_t(status) < 5 ? kStatus[size_t(status)] : "?",
                       status == DvStatus::kEmergency
                           ? fmt::format(" ({}{})", ksu_daq::sim::DvScore::reason_name(reason),
                                         reason == ksu_daq::sim::DvScore::kStackAbort
                                             ? fmt::format(": {}", ksu_daq::sim::DvScore::abort_reason_name(
                                                                       dv_abort_reason.load()))
                                             : "")
                           : "",
                       score ? fmt::format(", {:.1f} m along the line", score->along()) : "");
          dv_last_status = status;
        }
        if (score) {
          if (track->kind == "inspection") {
            const double wheels = (std::abs(x[size_t(s->omega[2])]) + std::abs(x[size_t(s->omega[3])])) / 2 * tire_radius;
            score->observe(dv_hw && dv_hw->steering_engaged() ? dv_hw->steering_deg() : 0.0, wheels);
          }
          score->observe_reason(dv_reason.load(), dv_abort_reason.load());
          const int laps_before = score->laps_done();
          score->step(double(tick) * 1e-3, x[size_t(s->X)], x[size_t(s->Y)], x[size_t(s->psi)], x[size_t(s->vx)],
                      status);
          if (endurance) {
            const auto seen = bms_watch.take();
            endurance->observe_bms(seen.soc, seen.hottest_c, seen.lowest_v, double(tick) * 1e-3);
          }
          if (score->laps_done() > laps_before) {
            if (endurance) {
              endurance->lap(double(tick) * 1e-3);
              const auto e = endurance->result();
              spdlog::info("t {:.2f} s: lap {} of {}, {} cones; {:.3f} kWh this lap ({:.3f} back by regen), SOC {}, "
                           "the hottest cell yet {}",
                           double(tick) * 1e-3, score->laps_done(), score->laps(), cones_hit.size(),
                           e.lap_energy_kwh.back(), e.lap_regen_kwh.back(), e.soc_end ? fmt::format("{:.1f} %", 100 * *e.soc_end) : "-",
                           e.cell_temp_peak_c ? fmt::format("{:.1f} C", *e.cell_temp_peak_c) : "-");
            } else {
              spdlog::info("t {:.2f} s: lap {} of {}, {} cones", double(tick) * 1e-3, score->laps_done(), score->laps(),
                           cones_hit.size());
            }
          }
          finished = o.check && score->done();
        }
        // --smoke: Ready, then Driving, within kSmokeWithinS
        smoke_ready = smoke_ready || status == DvStatus::kReady;
        if (o.smoke && ((smoke_ready && status == DvStatus::kDriving) || double(tick) * 1e-3 > kSmokeWithinS)) {
          smoke_passed = smoke_ready && status == DvStatus::kDriving;
          finished = true;
        }
      }
      if (driver && driver->laps_done() > laps_seen) {
        laps_seen = driver->laps_done();
        const double crossed = driver->lap_times().back();
        const double lap_time = crossed - lap_start;
        spdlog::info("lap {}: {:.2f} s, {} cones", laps_seen, lap_time, cones_hit.size());
        if (o.laps > 0) {
          if (!cones_hit.empty()) {
            failures.push_back(fmt::format("lap {}: {} cones", laps_seen, cones_hit.size()));
          }
          if (lap_time < o.lap_min || lap_time > o.lap_max) {
            failures.push_back(fmt::format("lap {}: {:.2f} s, outside {:.2f}-{:.2f} s", laps_seen, lap_time,
                                           o.lap_min, o.lap_max));
          }
          finished = laps_seen >= o.laps;
        }
        lap_start = crossed;
        cones_hit.clear();
      }
      const uint64_t now = wall_ns();
      foxglove::messages::FrameTransform tf;
      tf.parent_frame_id = "world";
      tf.child_frame_id = "car";
      tf.translation = foxglove::messages::Vector3{x[size_t(s->X)], x[size_t(s->Y)], 0};
      tf.rotation = yaw_quaternion(x[size_t(s->psi)]);
      tf_channel->log(tf, now);
      foxglove::messages::LocationFix fix;
      fix.frame_id = "car";
      track->to_lat_lon(x[size_t(s->X)], x[size_t(s->Y)], fix.latitude, fix.longitude);
      fix_channel->log(fix, now);
      nlohmann::json st = {
        {"t", sim_time}, {"X", x[size_t(s->X)]}, {"Y", x[size_t(s->Y)]}, {"psi", x[size_t(s->psi)]},
        {"vx", x[size_t(s->vx)]}, {"vy", x[size_t(s->vy)]}, {"r", x[size_t(s->r)]}, {"ax", y[size_t(s->ax)]},
        {"ay", y[size_t(s->ay)]}, {"torque_cmd", in[size_t(s->torque_cmd)]}, {"steer", in[size_t(s->steer)]},
        {"brake_torque", in[size_t(s->brake_torque)]}, {"motor_torque", y[size_t(s->motor_torque)]},
        {"motor_rpm", y[size_t(s->motor_rpm)]}, {"bus_v", x[size_t(s->bus_v)]}, {"bus_i", y[size_t(s->bus_i)]},
        {"soc", x[size_t(s->soc)]}, {"pack_temp", x[size_t(s->pack_temp)]},
        {"omega", {x[size_t(s->omega[0])], x[size_t(s->omega[1])], x[size_t(s->omega[2])], x[size_t(s->omega[3])]}},
        {"kappa", {x[size_t(s->kappa[0])], x[size_t(s->kappa[1])], x[size_t(s->kappa[2])], x[size_t(s->kappa[3])]}},
        {"fz", {y[size_t(s->fz[0])], y[size_t(s->fz[1])], y[size_t(s->fz[2])], y[size_t(s->fz[3])]}},
        // The hub motors' torque (motor side, N m, after the inverters' lag) and the powers (W)
        {"hub_torque", {y[size_t(s->hub_torque[0])], y[size_t(s->hub_torque[1])], y[size_t(s->hub_torque[2])],
                        y[size_t(s->hub_torque[3])]}},
        {"hub_power", y[size_t(s->hub_power)]}, {"drive_power", y[size_t(s->drive_power)]},
        {"drag", y[size_t(s->drag)]},
        {"vcu_frames", vcu_frames.load()}, {"cones_this_lap", cones_hit.size()}};
      // The pedals as the car got them (through the VCU when it drives one), and its state
      st["pedals"] = {{"throttle", throttle}, {"brake", brake}};
      if (vcu_inputs) {
        st["vcu_state"] = vcu_state.load();
      }
      if (dv_hw) {
        st["dv"] = {{"mission", dv::mission_name(dv_hw->mission())},
                    {"relay_closed", dv_last_pins.relay_closed},
                    {"light", int(dv_last_pins.light)},
                    {"light_lit", dv_last_pins.light_lit},
                    {"alert_sound", dv_last_pins.alert_sound},
                    {"ebs", int(dv_hw->ebs())},
                    {"shutdown_closed", dv_hw->shutdown_closed()},
                    {"stopped", dv_hw->stopped()},
                    {"steering_engaged", dv_hw->steering_engaged()},
                    {"steering_deg", dv_hw->steering_deg()},
                    {"brake_bar", dv_hw->brake_bar()}};
      }
      if (driver) {
        st["driver"] = {{"pedal", cmd.pedal}, {"brake", cmd.brake}, {"steering_wheel", cmd.steering_wheel},
                        {"lateral_error", driver->lateral_error()}, {"laps", driver->laps_done()},
                        {"lap_time", sim_time - lap_start}};
      }
      const std::string text = st.dump();
      state_channel->log(reinterpret_cast<const std::byte*>(text.data()), text.size(), now);
    }
    if (cone_sensors && !(perception_check && perception_check->cut())) {
      cone_sensors->step(wall_ns(), track->cones, {x[size_t(s->X)], x[size_t(s->Y)], x[size_t(s->psi)]});
    }
    if (tick % 33 == 0) {
      car_channel->log(car_scene(*plant, *s, wheelbase, track_width), wall_ns());
    }
    if (tick % 1000 == 0) {
      track_channel->log(track_update, wall_ns());
    }
    if (tick % 5000 == 0) {
      spdlog::info("t {:.0f} s: at ({:.1f}, {:.1f}) m, {:.1f} m/s, {:.0f} N m, {:.0f} V {:.0f} A, SOC {:.3f}{}{}{}",
                   sim_time, x[size_t(s->X)], x[size_t(s->Y)], x[size_t(s->vx)], y[size_t(s->motor_torque)],
                   x[size_t(s->bus_v)], y[size_t(s->bus_i)], x[size_t(s->soc)],
                   !o.torque_from_gamepad && !driver && vcu_frames.load() == 0 ? "; no torque command from a VCU yet" : "",
                   late > 0 ? fmt::format("; {} times behind", late) : "",
                   can_out.failed() > 0 ? fmt::format("; {} frames not sent", can_out.failed()) : "");
    }
    // The true pose every 10 ms, before the tick it belongs to: a renderer waits for it by its count
    if (truth_pose && tick % 10 == 0) {
      const uint64_t t = sim_epoch_ns + tick * uint64_t(kTickNs);
      foxglove::PoseInFrame p;
      p.mutable_timestamp()->set_seconds(int64_t(t / 1'000'000'000));
      p.mutable_timestamp()->set_nanos(int32_t(t % 1'000'000'000));
      p.set_frame_id("map");
      p.mutable_pose()->mutable_position()->set_x(x[size_t(s->X)]);
      p.mutable_pose()->mutable_position()->set_y(x[size_t(s->Y)]);
      const double psi = x[size_t(s->psi)];
      p.mutable_pose()->mutable_orientation()->set_z(std::sin(psi / 2));
      p.mutable_pose()->mutable_orientation()->set_w(std::cos(psi / 2));
      truth_pose->publish("sim/truth/pose", p);
      ++truth_poses;
    }
    // Lockstep: the members' turn at this tick, with every frame the plant has sent
    if (sim_clock) {
      sim_clock->tick(tick, sim_epoch_ns + tick * uint64_t(kTickNs), own_sent());
    }
    ++tick;
  }

  if ((score || o.smoke || fault_check || perception_check) && finished) {
    spdlog::info("the run's over");
  } else if (finished) {
    spdlog::info("stopping after {} laps", laps_seen);
  } else if (!clock_failures.empty()) {
    spdlog::info("the sim's clock lost a member: stopping");
  } else {
    spdlog::info("{}: stopping", strsignal(sig));
  }
  if (rear_slip.ticks > 0) {
    spdlog::info("rear slip under power (torque over 20 N m): peak {:.3f}, mean {:.3f}, over {:.1f} s", rear_slip.peak,
                 rear_slip.sum / double(rear_slip.ticks), double(rear_slip.ticks) * substeps * plant->dt());
  }
  pack_reader.stop();
  reader.stop();
  if (dv_status_reader) {
    dv_status_reader->stop();
  }
  server->stop();
  if (recording) {
    recording->close();
  }
  if (!clock_failures.empty()) {
    for (const auto& f : clock_failures) {
      spdlog::error("FAIL: the sim's clock: {}", f);
    }
    return 1;
  }
  if (fault_check) {
    const auto opt = [](const std::optional<double>& v) {
      return v ? fmt::format("{:.0f} ms", *v * 1e3) : std::string("-");
    };
    spdlog::info("{}: Emergency {} after the fault, the brakes {} after the EBS", dv::info(o.fault->kind).name,
                 opt(fault_check->to_emergency_s()), opt(fault_check->to_brakes_s()));
    for (const auto& f : fault_check->failures()) {
      spdlog::error("FAIL: {}: {}", dv::info(o.fault->kind).name, f);
    }
    if (!finished && fault_check->failures().empty()) {
      spdlog::error("FAIL: {}: stopped before the run was over", dv::info(o.fault->kind).name);
      return 1;
    }
    if (fault_check->passed()) {
      spdlog::info("PASS: {}", dv::info(o.fault->kind).name);
    }
    return fault_check->passed() ? 0 : 1;
  }
  if (perception_check) {
    const char* name = o.perception_fault->node_dies ? "perception-lost-long" : "perception-lost";
    spdlog::info("{}: {}", name, perception_check->summary());
    for (const auto& f : perception_check->failures()) {
      spdlog::error("FAIL: {}: {}", name, f);
    }
    if (!finished && perception_check->failures().empty()) {
      spdlog::error("FAIL: {}: stopped before the run was over", name);
      return 1;
    }
    if (perception_check->passed()) {
      spdlog::info("PASS: {}", name);
    }
    return perception_check->passed() ? 0 : 1;
  }
  if (o.smoke && !score) {
    if (smoke_passed) {
      spdlog::info("PASS: {}: Ready, then Driving", dv::mission_name(*o.mission));
    } else {
      spdlog::error("FAIL: {}: {} within {:.0f} s", dv::mission_name(*o.mission),
                    smoke_ready ? "Ready, but not Driving" : "not Ready", kSmokeWithinS);
    }
    return smoke_passed ? 0 : 1;
  }
  if (score && o.check) {
    const auto r = score->result();
    const auto opt = [](const std::optional<double>& v, const char* unit) {
      return v ? fmt::format("{:.2f} {}", *v, unit) : std::string("-");
    };
    if (track->kind == "ebs-test") {
      spdlog::info("{}: Ready after {}, 40 km/h at {}, Stop at {}, stopped {} after it, {} cones", track->name,
                   opt(r.ready_after_s, "s"), opt(r.reached_ebs_speed_at_m, "m"), opt(r.stop_pressed_at_m, "m"),
                   opt(r.stopped_at_m, "m"), r.cones.size());
    } else if (track->kind == "inspection") {
      spdlog::info("{}: Ready after {}, Finished {} after Go, steering {:.1f} to {:.1f} deg ({} crossings), wheels up to "
                   "{:.2f} m/s, moved {:.2f} m",
                   track->name, opt(r.ready_after_s, "s"), opt(r.go_to_finished_s, "s"), r.steer_min_deg,
                   r.steer_max_deg, r.steer_crossings, r.wheel_speed_peak_ms, r.moved_m);
    } else {
      spdlog::info("{}: Ready after {}, {}time {}{}, {} cones, stopped {} past the finish, Finished {} after",
                   track->name, opt(r.ready_after_s, "s"),
                   trackdrive ? fmt::format("{} of {} laps, ", r.laps_done, score->laps()) : "",
                   opt(r.run_time_s, "s"),
                   r.lap_times_s.empty() ? "" : fmt::format(" (laps {:.2f})", fmt::join(r.lap_times_s, ", ")),
                   r.cones.size(), opt(r.stopped_at_m, "m"), opt(r.finished_after_stop_s, "s"));
    }
    for (const size_t c : r.cones) {
      const auto& cone = track->cones[c];
      spdlog::info("cone {} down or out: {} {} at ({:.2f}, {:.2f})", c, cone.color, cone.role, cone.x, cone.y);
    }
    auto failures_all = r.failures;
    if (endurance) {
      // The endurance's own lines (#538): the energy, the pack, the Energy Meter, the corrected time
      // (D.12.13.1: 2 s a cone; EV.3.5.2: 60 s a violation), and efficiency's ceiling (D.13.4.5)
      const auto e = endurance->result();
      const double km = r.laps_done * score->lap_length() / 1e3;
      const auto pct = [](const std::optional<double>& v) { return v ? fmt::format("{:.1f} %", 100 * *v) : "-"; };
      const auto num = [](const std::optional<double>& v, int digits) {
        return v ? fmt::format("{:.{}f}", *v, digits) : std::string("-");
      };
      spdlog::info("endurance: {:.2f} km, {:.3f} kWh from the pack, net ({:.3f} kWh put back by regen, in full: "
                   "D.13.4.2; peak {:.1f} kW in), {:.1f} kWh / 100 km (efficiency's ceiling {:.1f}, D.13.4.5), SOC {} to {}",
                   km, e.energy_kwh, e.regen_kwh, e.peak_regen_kw, km > 0 ? 100 * e.energy_kwh / km : 0.0,
                   ksu_daq::sim::EnduranceScore::kEfficiencyMaxKwhPer100Km, pct(e.soc_start), pct(e.soc_end));
      spdlog::info("endurance: the hottest cell {} C (at {} s; {} C at the start, the limit {:.1f} C), the lowest cell "
                   "{} V (the limit {:.2f} V), peak power {:.1f} kW, {} Energy Meter violations (EV.3.4.1)",
                   num(e.cell_temp_peak_c, 1), num(e.cell_temp_peak_at_s, 0),
                   num(e.cell_temp_start_c, 1), endurance->limits().cell_temp_max_c, num(e.cell_v_min, 3),
                   endurance->limits().cell_v_min, e.peak_power_kw, e.power_violations);
      spdlog::info("endurance: each lap's energy, kWh: {:.3f}", fmt::join(e.lap_energy_kwh, ", "));
      spdlog::info("endurance: each lap's regen, kWh: {:.3f}", fmt::join(e.lap_regen_kwh, ", "));
      if (r.run_time_s) {
        spdlog::info("endurance: corrected time {:.2f} s (D.12.13.1: the time, 2 s a cone; 60 s a violation, EV.3.5.2)",
                     *r.run_time_s + 2.0 * double(r.cones.size()) +
                         ksu_daq::sim::EnduranceScore::kViolationPenaltyS * e.power_violations);
      }
      failures_all.insert(failures_all.end(), e.failures.begin(), e.failures.end());
    }
    for (const auto& f : failures_all) {
      spdlog::error("FAIL: {}", f);
    }
    if (failures_all.empty()) {
      spdlog::info("PASS: {}", endurance ? "endurance" : dv::mission_name(*o.mission));
    }
    return failures_all.empty() ? 0 : 1;
  }
  if (o.laps == 0) {
    return 0;
  }
  if (!finished) {
    failures.push_back(fmt::format("stopped after {} of {} laps", laps_seen, o.laps));
  }
  for (const auto& f : failures) {
    spdlog::error("FAIL: {}", f);
  }
  if (failures.empty()) {
    spdlog::info("PASS: {} laps, clean", laps_seen);
  }
  return failures.empty() ? 0 : 1;
}
