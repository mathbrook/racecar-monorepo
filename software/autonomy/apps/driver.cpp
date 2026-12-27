// ksu_autonomy_driver: the stack's first driver, on the DAQ bus (sim/AUTONOMY.md, step 2).
// Reads the VectorNav, the wheel speeds and the VCU's vcu_dv_status; estimates its own state from
// the first two (sim/AUTONOMY.md, step 3) and publishes it on state/estimate; sends
// dv_drive_command at 100 Hz, always, so the VCU knows the stack's alive; drives, on its
// estimate, only while the VCU lets it (stack_drives). With --clock NAME it runs on the sim's clock in
// lockstep (lockstep.hpp, sim/AUTONOMY.md "The clock"): the bus read on each tick, at its time, and its
// 100 Hz loop and its estimator on the sim's time, not the wall clock.
#include "ksu_autonomy/driver.hpp"

#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <thread>

#include "ksu/autonomy/v1/cones.pb.h"
#include "ksu/autonomy/v1/control.pb.h"
#include "ksu/autonomy/v1/path.pb.h"
#include "ksu/autonomy/v1/state.pb.h"
#include "ksu/autonomy/v1/supervisor.pb.h"
#include "ksu_autonomy/app.hpp"
#include "ksu_autonomy/clock.hpp"
#include "ksu_autonomy/liveliness.hpp"
#include "ksu_autonomy/lockstep.hpp"
#include "ksu_autonomy/pacer.hpp"
#include "ksu_autonomy/regen_blend.hpp"
#include "ksu_autonomy/state_estimator.hpp"
#include "ksu_autonomy/supervisor.hpp"
#include "ksu_autonomy/transport.hpp"
#include "ksu_can.hpp"  // the CAN codec (protocols/can)
#include "ksu_daq/comms/onboard_link.hpp"
#include "ksu_daq/comms/socket_can.hpp"
#include "ksu_daq/models/vehicle_params.hpp"
#include "ksu_daq/sim/track.hpp"

#ifndef KSU_AUTONOMY_DATA_DIR
#define KSU_AUTONOMY_DATA_DIR "."
#endif
#ifndef KSU_VEHICLE
#define KSU_VEHICLE "rwd_emrax"
#endif

namespace {

constexpr const char* kUsage = R"(Usage: ksu_autonomy_driver [--can IF] [--track FILE] [--plan FILE]
                           [--params FILE] [--laps N] [--for SEC] [--inspection]
                           [--raw-pose] [--map] [--clock NAME] [--creep-mps V] [--lost-after SEC]
                           [--creep-budget-s SEC] [--creep-budget-m M]
                           [--run NAME] [--connect LOC] [--listen LOC] [--no-scout]
                           [--link PATH] [--can-mirror N] [--link-fault KIND@SEC]

  --can IF       the DAQ bus (default vcan_daq)
  --link PATH    the Orin's on-board link to the MCU (#582, firmware/vcu/docs/onboard-link.md): its
                 UART, here a Unix socket the SIL VCU listens on. The commands go there first and on
                 CAN too, the backup; the VCU's status comes back on it. Without it: CAN only
  --can-mirror N with --link, 1 (default): every command frame also on CAN, the backup; 0: none
                 (no backup). Nothing between: a mirror with gaps is no backup
  --link-fault KIND@SEC  the sim's link faults, SEC after the VCU first reports Driving: dead (the
                 link), garbage (every packet's CRC broken), frozen (its last packet, valid, over and
                 over), can-dead (the CAN mirror stops),
                 both-dead (both: a silent stack, the EBS)
  --map          drive a track it hasn't been given: map the cones the sensors report, plan the
                 line as it goes, stop past the finish line it maps (autocross). --plan then
                 gives only the follower's gains
  --inspection   the inspection mission (DO.1.3): sweep the steering and turn the drivetrain
                 slowly; no track, plan or parameters
  --track FILE   the track (default ac18): where its frame sits on the earth
  --plan FILE    the lap plan (default plans/<track>_)" KSU_VEHICLE R"(.json)
  --params FILE  the car's parameters (default vehicle_params/)" KSU_VEHICLE R"(.toml)
  --laps N       laps before the mission's done (default 1)
  --for SEC      stop after SEC seconds
  --clock NAME   step on the sim's clock in lockstep as member NAME (sim/AUTONOMY.md "The clock"),
                 not the wall clock

With --map, the supervisor (supervisor.hpp) holds the driver to a creep when perception is gone:
its nodes' liveliness tokens (ksu/RUN/@alive/perception/...) or no cones for --lost-after, then a
stop once the budget is spent; it reports on supervisor/status. On any run it stops the car for
good once the line is lost for 0.1 s (a spin, off the course): on a given line, 3 m off it, 60 deg
from its heading, or the follower's place on it jumping; with --map, 1.5 m past the mapped blue or
yellow cones or 60 deg from the way through them (not judged where the map has no gate).
A run it can't go on with it ends (#539): the line lost, perception lost for 20 s without a break
while driving, or no pose for 1 s while the VCU lets it drive; dv_drive_command then carries
dv_abort and its reason in every frame, and the VCU goes to Emergency.
  --creep-mps V       the speed held to without perception (default 2)
  --lost-after SEC    no cones for this long is perception lost (default 0.5)
  --creep-budget-s SEC, --creep-budget-m M
                      the creep ends in a stop after this long or this far (default 4 s, 30 m)
)";

using Clock = std::chrono::steady_clock;

// How long a frame from the car is trusted
constexpr auto kStale = std::chrono::milliseconds(100);
// How long the estimate may go without a position frame and still be driven on, s
constexpr double kCoast = 0.5;
// The VCU letting the stack drive and no pose to drive on for this long is the stack's own fault:
// the run ends (#539)
constexpr double kNoPoseAbortS = 1.0;

constexpr const char* kConeTopics[] = {"perception/zed2i/cones", "perception/os1/cones"};

ksu_autonomy::Colour to_colour(ksu::autonomy::v1::ConeColor c, bool& known) {
  known = true;
  switch (c) {
    case ksu::autonomy::v1::CONE_COLOR_BLUE:
      return ksu_autonomy::Colour::kBlue;
    case ksu::autonomy::v1::CONE_COLOR_YELLOW:
      return ksu_autonomy::Colour::kYellow;
    case ksu::autonomy::v1::CONE_COLOR_ORANGE:
      return ksu_autonomy::Colour::kOrange;
    case ksu::autonomy::v1::CONE_COLOR_ORANGE_LARGE:
      return ksu_autonomy::Colour::kOrangeLarge;
    default:
      known = false;
      return ksu_autonomy::Colour::kBlue;
  }
}

ksu::autonomy::v1::ConeColor to_proto(ksu_autonomy::Colour c) {
  switch (c) {
    case ksu_autonomy::Colour::kBlue:
      return ksu::autonomy::v1::CONE_COLOR_BLUE;
    case ksu_autonomy::Colour::kYellow:
      return ksu::autonomy::v1::CONE_COLOR_YELLOW;
    case ksu_autonomy::Colour::kOrange:
      return ksu::autonomy::v1::CONE_COLOR_ORANGE;
    case ksu_autonomy::Colour::kOrangeLarge:
      return ksu::autonomy::v1::CONE_COLOR_ORANGE_LARGE;
  }
  return ksu::autonomy::v1::CONE_COLOR_UNSPECIFIED;
}

ksu::autonomy::v1::ConeMap to_message(const std::vector<ksu_autonomy::MapCone>& cones, uint32_t seq) {
  ksu::autonomy::v1::ConeMap m;
  m.mutable_header()->set_stamp_ns(ksu_autonomy::now_ns());
  m.mutable_header()->set_seq(seq);
  m.mutable_header()->set_frame_id("map");
  for (const auto& c : cones) {
    auto* out = m.add_cones();
    out->mutable_cone()->set_x(c.x);
    out->mutable_cone()->set_y(c.y);
    out->mutable_cone()->set_color(to_proto(c.colour));
    out->mutable_cone()->set_confidence(float(c.colour_share));
    out->set_observations(uint32_t(c.hits));
    out->set_std_m(c.std_m);
  }
  return m;
}

ksu::autonomy::v1::PlannedPath to_message(const ksu_autonomy::PlannedLine& line, uint32_t seq) {
  ksu::autonomy::v1::PlannedPath m;
  m.mutable_header()->set_stamp_ns(ksu_autonomy::now_ns());
  m.mutable_header()->set_seq(seq);
  m.mutable_header()->set_frame_id("map");
  for (size_t i = 0; i < line.x.size(); ++i) {
    auto* p = m.add_points();
    p->set_x(line.x[i]);
    p->set_y(line.y[i]);
    p->set_heading(line.heading[i]);
    p->set_curvature(line.curvature[i]);
    p->set_speed(line.speed[i]);
  }
  m.set_s_finish(line.s_finish);
  m.set_s_stop(line.s_stop);
  return m;
}

ksu::autonomy::v1::StateEstimate to_message(const ksu_autonomy::StateEstimate& e, uint32_t seq) {
  ksu::autonomy::v1::StateEstimate m;
  m.mutable_header()->set_stamp_ns(ksu_autonomy::now_ns());
  m.mutable_header()->set_seq(seq);
  m.mutable_header()->set_frame_id("map");
  m.set_x(e.x);
  m.set_y(e.y);
  m.set_yaw(e.yaw);
  m.set_vx(e.vx);
  m.set_vy(e.vy);
  m.set_yaw_rate(e.yaw_rate);
  m.set_accel_x(e.accel_x);
  m.set_accel_y(e.accel_y);
  m.set_gyro_bias(e.gyro_bias);
  m.set_x_std(e.x_std);
  m.set_y_std(e.y_std);
  m.set_yaw_std(e.yaw_std);
  m.set_vx_std(e.vx_std);
  m.set_vy_std(e.vy_std);
  m.set_yaw_rate_std(e.yaw_rate_std);
  return m;
}

ksu::autonomy::v1::SupervisorStatus to_message(const ksu_autonomy::SupervisorStatus& s, uint32_t seq) {
  ksu::autonomy::v1::SupervisorStatus m;
  m.mutable_header()->set_stamp_ns(ksu_autonomy::now_ns());
  m.mutable_header()->set_seq(seq);
  m.set_mode(ksu::autonomy::v1::SupervisorStatus::Mode(int(s.mode)));
  m.set_reason(s.reason);
  m.set_perception_age_s(s.perception_age_s);
  m.set_perception_nodes(uint32_t(s.perception_nodes));
  m.set_degraded_s(s.degraded_s);
  m.set_degraded_m(s.degraded_m);
  m.set_speed_limit_mps(s.speed_limit_mps);
  m.set_abort(ksu::autonomy::v1::SupervisorStatus::Abort(int(s.abort)));
  return m;
}

ksu::autonomy::v1::PacerStatus to_message(const ksu_autonomy::Pacer& pacer, double volts, double amps,
                                          uint32_t seq) {
  const auto& s = pacer.state();
  ksu::autonomy::v1::PacerStatus m;
  m.mutable_header()->set_stamp_ns(ksu_autonomy::now_ns());
  m.mutable_header()->set_seq(seq);
  m.set_pace(s.pace);
  m.set_pace_target(s.pace_target);
  m.set_laps_done(s.laps_done);
  m.set_laps(pacer.config().laps);
  m.set_energy_vi_kwh(s.energy_vi_kwh);
  m.set_energy_used_kwh(s.energy_used_kwh);
  m.set_energy_soc_kwh(s.energy_soc_kwh);
  m.set_remaining_kwh(s.remaining_kwh);
  m.set_need_lap_kwh(s.need_lap_kwh);
  m.set_lap_kwh_as_planned(s.lap_kwh_at_1);
  m.set_end_margin_kwh(s.end_margin_kwh);
  m.set_soc(s.soc);
  m.set_soc_end(pacer.config().soc_end);
  m.set_pack_voltage(volts);
  m.set_pack_current(amps);
  m.set_updates(uint32_t(s.updates));
  m.set_gap(s.gap);
  return m;
}

// What the car last said, from the reader's thread
struct Heard {
  std::mutex mutex;
  ksu_autonomy::VectorNav vn;
  std::chrono::steady_clock::time_point vn_at{}, status_at{};
  bool stack_drives = false;
  int status = 0;
  double rl_rpm = 0, rr_rpm = 0;  // the rear wheels (an1_rl_wheelspeed, _rr_), for the inspection
  // What the VCU commands each hub motor (vcu_motor_torque_commands; + drive, - regen): the regen
  // it gives of the stack's (#557), so the hydraulics take the rest
  std::array<double, 4> vcu_motor_nm{};
  std::chrono::steady_clock::time_point motor_at{};
  // The last good packet on the on-board link: while it's recent, the VCU's status is taken from
  // there and CAN's copies are left (the same frames, the link first)
  std::chrono::steady_clock::time_point link_at{};
  // The stack's own state, from what's on the bus
  std::unique_ptr<ksu_autonomy::StateEstimator> estimator;
  double wheel_mps[2] = {0, 0};  // the front wheels (the rear ones drive, and slip)
  double wheel_radius = 0.229;
  Clock::time_point origin;  // the estimator's t = 0
  double t(Clock::time_point now) const { return std::chrono::duration<double>(now - origin).count(); }
  // The endurance pacer (an endurance plan's, #575) and the BMS's pack as last heard (0x6B1)
  std::unique_ptr<ksu_autonomy::Pacer> pacer;
  double pack_v = 0, pack_i = 0;
};

}  // namespace

int main(int argc, char** argv) {
  using namespace ksu_autonomy;
  const std::string data = KSU_AUTONOMY_DATA_DIR;
  std::string can_if, track_path, plan_path, params_path;
  int laps = 1;
  double duration = 0;
  bool inspection = false;
  SessionOptions session_opts;
  std::string clock_name;
  bool raw_pose = false, map = false;
  SupervisorConfig supervision;
  // The on-board link (#582): where, how often CAN mirrors it, and the sim's fault on it
  std::string link_path, link_fault;
  int can_mirror = 1;
  double link_fault_at_s = 0;
  try {
    Args args(argc, argv,
              {"can", "track", "plan", "params", "laps", "for", "clock", "creep-mps", "lost-after",
               "creep-budget-s", "creep-budget-m", "link", "can-mirror", "link-fault"},
              {"help", "inspection", "raw-pose", "map"});
    supervision.creep_mps = args.get_number("creep-mps", supervision.creep_mps);
    supervision.lost_after_s = args.get_number("lost-after", supervision.lost_after_s);
    supervision.creep_budget_s = args.get_number("creep-budget-s", supervision.creep_budget_s);
    supervision.creep_budget_m = args.get_number("creep-budget-m", supervision.creep_budget_m);
    if (supervision.creep_mps < 0 || supervision.lost_after_s <= 0 || supervision.creep_budget_s <= 0 ||
        supervision.creep_budget_m <= 0) {
      throw std::invalid_argument("the creep's speed, budgets and --lost-after must be positive");
    }
    map = args.has("map");
    inspection = args.has("inspection");
    if (args.has("help") || !args.positional().empty()) {
      std::cerr << kUsage << kSessionUsage;
      return args.has("help") ? 0 : 1;
    }
    can_if = args.get("can", "vcan_daq");
    track_path = args.get("track", data + "/tracks/ac18.json");
    plan_path = args.get("plan", data + "/plans/ac18_" KSU_VEHICLE ".json");
    params_path = args.get("params", data + "/vehicle_params/" KSU_VEHICLE ".toml");
    laps = int(args.get_number("laps", 1));
    duration = args.get_number("for", 0);
    session_opts = session_options(args);
    clock_name = args.get("clock");
    session_opts.lossless = !clock_name.empty();
    raw_pose = args.has("raw-pose");
    link_path = args.get("link");
    can_mirror = int(args.get_number("can-mirror", 1));
    if (can_mirror != 0 && can_mirror != 1) {
      // Every Nth frame would leave gaps in the counter the VCU's backup needs whole
      throw std::invalid_argument("--can-mirror is 1 (every frame, the backup) or 0 (none)");
    }
    if (const std::string f = args.get("link-fault"); !f.empty()) {
      const auto at = f.find('@');
      link_fault = f.substr(0, at);
      link_fault_at_s = at == std::string::npos ? 2.0 : std::stod(f.substr(at + 1));
      if (link_fault != "dead" && link_fault != "garbage" && link_fault != "frozen" &&
          link_fault != "can-dead" && link_fault != "both-dead") {
        throw std::invalid_argument("--link-fault: dead, garbage, frozen, can-dead or both-dead");
      }
      if (link_path.empty() && link_fault != "can-dead") {
        throw std::invalid_argument("--link-fault " + link_fault + " needs --link");
      }
    }
    if (map && raw_pose) {
      throw std::invalid_argument("--map maps from the stack's own estimate: not with --raw-pose");
    }
  } catch (const std::invalid_argument& e) {
    std::cerr << e.what() << "\n" << kUsage << kSessionUsage;
    return 1;
  }

  std::string error;
  std::optional<ksu_daq::sim::Track> track;
  std::optional<Driver> driver;
  std::optional<MappedDriver> mapped;
  InspectionDriver inspector;
  std::optional<PacerConfig> pacer_config;
  double tire_radius = 0.229;
  // The stack's braking, regen first (#557): the car's brakes and hub motors
  std::optional<RegenCar> regen_car;
  if (!inspection) {
    // Where the frame sits on the earth comes from the track's file; its cones aren't used
    track = ksu_daq::sim::Track::load(track_path, error);
    auto plan = ksu_daq::sim::Plan::load(plan_path, error, !map);
    const auto params = ksu_daq::models::VehicleParams::load(params_path, error);
    if (!track || !plan || !params) {
      spdlog::critical("{}", error);
      return 1;
    }
    const auto* ratio = params->find("steer_ratio");
    const auto* tire = params->find("tire_radius");
    if (ratio == nullptr || tire == nullptr) {
      spdlog::critical("the car's parameters have no {}", ratio == nullptr ? "steer_ratio" : "tire_radius");
      return 1;
    }
    tire_radius = tire->value;
    regen_car = RegenCar::from(*params, error);
    if (!regen_car) {
      spdlog::critical("{}", error);
      return 1;
    }
    spdlog::info("braking: {}",
                 regen_car->any_hub() ? "regen first on the hub motors, the hydraulics the rest"
                 : regen_car->rear_axle
                     ? "regen first at the rear axle (its balance share), the hydraulics the rest"
                     : "hydraulic only (no motor regenerates)");
    if (map) {
      // A plan may carry the planner's limits (kmslap export-dv --profile fast); else its own
      PlannerConfig planner;
      if (!planner_limits_from_plan(plan_path, planner, error)) {
        spdlog::critical("{}", error);
        return 1;
      }
      spdlog::info(
          "the planner's limits: {:.1f} m/s, {:.1f} m/s^2 lateral, {:.1f} accelerating, {:.1f} braking",
          planner.speed_max, planner.lateral_accel, planner.accel, planner.brake);
      mapped = MappedDriver::create(std::move(*plan), *params, error, planner);
      if (!mapped) {
        spdlog::critical("{}", error);
        return 1;
      }
    } else {
      auto follower = ksu_daq::sim::PlanFollower::create(std::move(*plan), *params, error);
      if (!follower) {
        spdlog::critical("{}", error);
        return 1;
      }
      driver.emplace(std::move(*follower), ratio->value, laps);
      // An endurance plan (kmslap export-endurance) carries its pacer's budget: the stack paces itself
      // from the BMS (#575). Its laps are the plan's, whatever --laps stops after (CI's two laps are
      // the event's first two)
      PacerConfig config;
      bool has = false;
      if (!pacer_config_from_plan(plan_path, config, has, error)) {
        spdlog::critical("{}", error);
        return 1;
      }
      if (has) {
        spdlog::info(
            "the pacer: {} laps to {:.0f} % SOC, {:.2f} kWh, {:.3f} kWh a lap; the pace {:.2f}-{:.2f}",
            config.laps, 100 * config.soc_end, config.usable_kwh, config.lap_kwh, config.pace_min,
            config.pace_max);
        pacer_config = config;
      }
    }
  }

  install_stop_handlers();
  // The time: the wall clock, or with --clock the sim's, its tick's time
  const bool stepped = !clock_name.empty();
  std::atomic<int64_t> sim_ns{0};
  const auto now_fn = [&]() -> Clock::time_point {
    return stepped ? Clock::time_point(std::chrono::nanoseconds(sim_ns.load())) : Clock::now();
  };
  Heard heard;
  heard.wheel_radius = tire_radius;
  heard.origin = Clock::now();
  StateEstimatorConfig estimator_config;
  if (track) {
    estimator_config.origin_lat_deg = track->origin_lat;
    estimator_config.origin_lon_deg = track->origin_lon;
  }
  heard.estimator = std::make_unique<StateEstimator>(estimator_config);
  auto& estimator = *heard.estimator;
  if (pacer_config) {
    heard.pacer = std::make_unique<Pacer>(*pacer_config);
  }
  // A frame from the car: the DAQ bus's, or the on-board link's (from_link)
  const auto on_frame = [&](const ksu_daq::comms::CanFrame& f, bool from_link) {
    if (f.extended) {
      return;
    }
    const auto now = now_fn();
    std::lock_guard lock(heard.mutex);
    if (from_link) {
      heard.link_at = now;
    } else if (!link_path.empty() && now - heard.link_at < std::chrono::milliseconds(50) &&
               (f.id == ksu::can::vcu_dv_status::kId || f.id == ksu::can::vcu_motor_torque_commands::kId)) {
      return;  // the link's copy is the one taken
    }
    if (ksu::can::vectornav_position m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.vn.lat_deg = m.vn_latitude;
      heard.vn.lon_deg = m.vn_longitude;
      heard.vn_at = now;
      estimator.on_position(heard.t(now), m.vn_latitude, m.vn_longitude);
    } else if (ksu::can::vectornav_velocity m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.vn.v_north = m.vn_v_n;
      heard.vn.v_east = m.vn_v_e;
      estimator.on_velocity(heard.t(now), m.vn_v_n, m.vn_v_e);
    } else if (ksu::can::vectornav_attitude m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.vn.yaw_deg = m.vn_yaw;
      estimator.on_yaw(heard.t(now), m.vn_yaw);
    } else if (ksu::can::vectornav_gyro m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.vn.yaw_rate = m.vn_W_z;
      estimator.on_yaw_rate(heard.t(now), m.vn_W_z);
    } else if (ksu::can::vectornav_acceleration m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.vn.accel_y = m.vn_accel_y;
      estimator.on_accel(heard.t(now), m.vn_accel_x, m.vn_accel_y);
    } else if (ksu::can::an1_rl_wheelspeed m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.rl_rpm = m.wheel_rpm;
    } else if (ksu::can::an1_rr_wheelspeed m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.rr_rpm = m.wheel_rpm;
    } else if (ksu::can::an1_fl_wheelspeed m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.wheel_mps[0] = m.wheel_rpm * 2 * std::numbers::pi / 60 * heard.wheel_radius;
    } else if (ksu::can::an1_fr_wheelspeed m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.wheel_mps[1] = m.wheel_rpm * 2 * std::numbers::pi / 60 * heard.wheel_radius;
      // The wheel sensors send together: the two fronts' mean, when the right one's in
      estimator.on_wheel_speed(heard.t(now), (heard.wheel_mps[0] + heard.wheel_mps[1]) / 2);
    } else if (ksu::can::vcu_motor_torque_commands m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.vcu_motor_nm = {m.vcu_motor_torque_fl, m.vcu_motor_torque_fr, m.vcu_motor_torque_rl,
                            m.vcu_motor_torque_rr};
      heard.motor_at = now;
    } else if (ksu::can::vcu_dv_status m; f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.stack_drives = m.vcu_dv_stack_drives;
      heard.status = m.vcu_dv_state;
      heard.status_at = now;
    } else if (ksu::can::MSGID_0X6B1 m; heard.pacer && f.id == m.kId && m.decode(f.data.data(), f.len)) {
      // The BMS's pack (the Orion's 0x6B1: current + discharging) and SOC (0x6B3), for the pacer
      heard.pack_v = m.Pack_Inst_Voltage;
      heard.pack_i = m.Pack_Current;
      heard.pacer->on_power(heard.t(now), m.Pack_Inst_Voltage, m.Pack_Current);
    } else if (ksu::can::MSGID_0X6B3 m; heard.pacer && f.id == m.kId && m.decode(f.data.data(), f.len)) {
      heard.pacer->on_soc(heard.t(now), m.Pack_SOC / 100.0);
    }
  };
  ksu_daq::comms::SocketCanReader reader(can_if,
                                         [&](const ksu_daq::comms::CanFrame& f) { on_frame(f, false); });
  const auto link_frame = [&](const ksu_daq::comms::CanFrame& f) { on_frame(f, true); };
  if (stepped) {
    reader.open();
  } else {
    reader.start();
  }
  ksu_daq::comms::SocketCanSender sender(can_if);
  // The Orin's UART to the MCU: the commands' first path (#582)
  std::unique_ptr<ksu_daq::comms::OnboardLink> link;
  if (!link_path.empty()) {
    link = std::make_unique<ksu_daq::comms::OnboardLink>(
        link_path, ksu_daq::comms::OnboardLink::Transport::kUart, "link_orin");
    if (!link->connect(std::chrono::seconds(10))) {
      return 1;
    }
    spdlog::info("the commands on the on-board link {} first, {} on {}", link_path,
                 can_mirror == 0 ? "none mirrored" : "each mirrored", can_if);
  }
  bool can_dead = false;  // --link-fault can-dead, both-dead
  std::optional<double> driving_since;
  bool link_fault_in = false;
  // A command frame out: on the link if there is one, and on CAN (every one, unless --can-mirror 0)
  const auto send_command = [&](uint32_t id, const uint8_t* data, uint8_t len) {
    if (link) {
      link->add(id, data, len);
    }
    const bool mirror = !link || can_mirror == 1;
    if (mirror && !can_dead) {
      sender.send(id, false, data, len);
    }
  };
  ksu::can::Tx<ksu::can::dv_drive_command> tx;
  ksu::can::Tx<ksu::can::dv_regen_command> regen_tx;
  if (inspection) {
    spdlog::info("ksu_autonomy_driver on {}: the inspection's sweep", can_if);
  } else {
    spdlog::info("ksu_autonomy_driver on {}: {}, {}; the car's pose from {}, the estimate under run {}",
                 can_if,
                 map ? std::string("mapping the cones the sensors report and planning as it goes")
                     : plan_path + " (" + std::to_string(laps) + " laps)",
                 track->name, raw_pose ? "the VectorNav as it is" : "its own estimate", session_opts.run);
  }

  static constexpr const char* kStatus[] = {"off",      "ready", "driving", "emergency",
                                            "finished", "?",     "?",       "?"};
  Session session(session_opts);
  Publisher publisher(session);
  std::optional<lockstep::Member> member;
  std::optional<lockstep::Tick> tick;
  bool first_tick = true;
  if (stepped) {
    member.emplace(session, clock_name);
    member->join();
    spdlog::info("on the sim's clock under {}, as {}", session.prefix(), clock_name);
  }
  // The node's token (ksu/<run>/@alive/driver): the stack's other nodes, the plant's sensors and
  // a graph tool see it as long as this runs
  Alive alive(session, "driver");
  std::optional<Subscriber> perception;
  std::optional<NodeWatch> nodes;
  std::optional<Supervisor> supervisor;
  if (mapped) {
    perception.emplace(session, std::vector<std::string>(std::begin(kConeTopics), std::end(kConeTopics)));
    nodes.emplace(session);
  }
  // On every line it drives, mapped or given: the line lost stops the car for good (#537); with
  // --map, perception gone too
  if (!inspection) {
    supervisor.emplace(supervision);
  }
  // The supervisor's say on what the driver asks, every step it drives a line: the line lost, the
  // mode's limit. dv_drive_command goes out as always, so the VCU's stack-alive check (DD.3.2.2)
  // hears the same stack in every mode. Once the run is aborted (#539) its limit holds whether
  // the VCU lets the stack drive or not: the abort in every frame, and the brakes held, belt and
  // braces, until the VCU's Emergency (and after: the VCU no longer takes them). The line is
  // checked only while the VCU lets the stack drive, so off course is a Driving abort.
  // A given line is judged by the follower's errors on it; a mapped one by the cones' corridor (the
  // line is laid again from the car's pose every 0.1 s: a drift moves it with the car)
  const auto supervise = [&](double t, bool drives, const ksu_daq::sim::PlanFollower& follower,
                             const ksu_daq::sim::DriverObs& obs, const ConeMapper* map, DriveCommand cmd) {
    bool changed = false;
    if (!drives || cmd.mission_finished || follower.plan().s.empty()) {
      supervisor->line_unchecked();
    } else if (map != nullptr) {
      changed = supervisor->on_corridor(t, map->cones(), obs.X, obs.Y, obs.psi);
    } else {
      changed = supervisor->on_line(t, follower.lateral_error(), follower.heading_error(),
                                    !follower.continuity_lost());
    }
    if (changed) {
      spdlog::warn("t {:.2f} s: supervisor: {}: {}", t, mode_name(supervisor->mode()),
                   supervisor->status().reason);
    }
    return drives || supervisor->aborted() ? supervisor->limit(cmd, obs.vx, t) : cmd;
  };
  double no_pose_since = -1;  // the VCU letting the stack drive with no pose to drive on, since
  bool abort_sent = false, emergency_seen = false;
  uint32_t supervisor_seq = 0;
  SupervisorMode last_supervisor_mode = SupervisorMode::kNominal;
  Clock::time_point next_supervisor_at{}, next_pacer_at{};
  uint32_t pacer_seq = 0;
  PoseHistory history;
  auto next_map_at = Clock::now();
  uint32_t seq = 0, map_seq = 0, path_seq = 0, yaw_seq = 0;
  bool was_requesting = false;
  auto start = Clock::now();
  auto next = start;
  int last_status = -1;
  bool was_finished = false;
  uint64_t status_ticks = 0;
  while (!g_stop) {
    if (member) {
      // Lockstep: the last tick done, then the next; the bus read to the frames sent before it, at
      // its time; and on with the loop when its 10 ms are up
      if (tick) {
        lockstep::FrameCounts sent{{can_if, sender.sent()}};
        if (link) {
          sent[link->name()] = link->sent();
        }
        member->ack(*tick, tick->t_ns + lockstep::kStepNs, sent);
        tick.reset();
      }
      tick = member->next(std::chrono::milliseconds(100));
      if (!tick) {
        continue;
      }
      sim_ns.store(int64_t(tick->t_ns));
      set_sim_now(tick->t_ns);
      if (first_tick) {
        std::lock_guard lock(heard.mutex);
        heard.origin = now_fn();
      }
      const auto it = tick->frames.find(can_if);
      reader.drain(it == tick->frames.end() ? 0 : it->second);
      if (link) {
        // The link's packets as the bus's frames: those the VCU sent before this tick
        const auto l = tick->frames.find(link->name());
        link->drain(l == tick->frames.end() ? 0 : l->second - link->sent(), link_frame);
      }
      // The cones another member of the clock (the LiDAR's detector, #555) sent before this tick, by
      // their counts as the bus's frames are; the plant's own cones come before its tick on its link
      if (perception) {
        for (const char* topic : kConeTopics) {
          const auto sent = tick->frames.find(topic);
          if (sent != tick->frames.end() &&
              !perception->wait_received(topic, sent->second, std::chrono::seconds(10))) {
            spdlog::critical("{} {} on {} never came: the sim's clock can't go on", sent->second,
                             "cone messages", topic);
            return 3;
          }
        }
      }
      if (first_tick) {
        start = next = next_map_at = now_fn();
        first_tick = false;
      } else if (now_fn() < next) {
        continue;
      }
    }
    const auto now = now_fn();
    if (duration > 0 && now - start >= std::chrono::duration<double>(duration)) {
      break;
    }
    if (link && !member) {
      link->poll(link_frame);
    }
    VectorNav vn;
    double rear_rpm = 0;
    StateEstimate estimate;
    bool drives = false, ready = false, vcu_lets_drive = false;
    int status = -1;
    std::optional<std::array<double, 4>> vcu_motor_nm;
    {
      std::lock_guard lock(heard.mutex);
      vn = heard.vn;
      rear_rpm = (heard.rl_rpm + heard.rr_rpm) / 2;
      const double te = heard.t(now);
      estimator.predict_to(te);
      ready = estimator.ready();
      estimate = estimator.estimate();
      const bool vn_fresh = now - heard.vn_at < kStale;
      const bool status_fresh = now - heard.status_at < kStale;
      // Drive only knowing where the car is, and that the VCU says to. On the estimate that
      // is its own: it may coast through a short gap in the VectorNav's position
      const bool pose_fresh =
          inspection || (raw_pose ? vn_fresh : ready && estimator.position_age(te) < kCoast);
      vcu_lets_drive = status_fresh && heard.stack_drives;
      drives = pose_fresh && vcu_lets_drive;
      status = status_fresh ? heard.status : -1;
      // The VCU's report of what it gives, fresh within its stale_after-ish 30 ms (it's 100 Hz)
      if (now - heard.motor_at < std::chrono::milliseconds(30)) {
        vcu_motor_nm = heard.vcu_motor_nm;
      }
    }
    if (status != last_status) {
      spdlog::info("the VCU's Driverless System: {}", status < 0 ? "not heard" : kStatus[status & 7]);
      last_status = status;
    }

    const double t = std::chrono::duration<double>(now - start).count();
    // The sim's link fault (#582), so long after the VCU first says Driving
    if (!link_fault.empty() && !link_fault_in) {
      if (!driving_since && status == 2) {
        driving_since = t;
      }
      if (driving_since && t - *driving_since >= link_fault_at_s) {
        using F = ksu_daq::comms::OnboardLink::Fault;
        if (link_fault == "dead" || link_fault == "both-dead") {
          link->set_fault(F::kDead);
        } else if (link_fault == "garbage") {
          link->set_fault(F::kGarbage);
        } else if (link_fault == "frozen") {
          link->set_fault(F::kFrozen);
        }
        can_dead = link_fault == "can-dead" || link_fault == "both-dead";
        spdlog::warn("t {:.2f} s: --link-fault {}: {}", t, link_fault,
                     link_fault == "dead"       ? "the on-board link is dead"
                     : link_fault == "garbage"  ? "the on-board link's packets are garbage"
                     : link_fault == "can-dead" ? "the commands' CAN mirror is dead"
                                                : "the link and the CAN mirror are dead");
        link_fault_in = true;
      }
    }
    // The stack's own fault (#539): the VCU lets it drive and it has no pose to drive on. A short
    // gap is the estimate's to coast through (kCoast); past kNoPoseAbortS the run ends
    if (supervisor) {
      if (vcu_lets_drive && !drives) {
        if (no_pose_since < 0) {
          no_pose_since = t;
        } else if (t - no_pose_since >= kNoPoseAbortS &&
                   supervisor->fault(t, fmt::format("no pose for {:.1f} s while the VCU lets it drive",
                                                    t - no_pose_since))) {
          spdlog::warn("t {:.2f} s: supervisor: {}: {}", t, mode_name(supervisor->mode()),
                       supervisor->status().reason);
        }
      } else {
        no_pose_since = -1;
      }
    }
    DriveCommand cmd;
    if (inspection) {
      cmd = inspector.step(t, drives, rear_rpm);
      if (inspector.finished() && !was_finished) {
        spdlog::info("the inspection's drive is done: Finished asked for");
        was_finished = true;
      }
      if (drives && ++status_ticks % 200 == 0) {
        spdlog::info("sweeping: {:.1f} N m at {:.0f} rpm, {:.1f} deg", cmd.torque_nm, rear_rpm,
                     cmd.steer_deg);
      }
    } else if (mapped) {
      const auto obs = raw_pose ? to_track_frame(vn, track->origin_lat, track->origin_lon) : to_obs(estimate);
      if (ready) {
        publisher.publish("state/estimate", to_message(estimate, seq++));
        history.add(now_ns(),
                    {estimate.x, estimate.y, estimate.yaw, estimate.x_std, estimate.y_std, estimate.yaw_std});
      }
      // Every scan the sensors have sent, put where the car was when it was made. Drained before
      // the estimate is ready too, so a backlog from then isn't mapped at the oldest pose after
      for (int n = 0; n < 100; ++n) {
        const auto envelope = perception->receive(std::chrono::milliseconds(0));
        if (!envelope) {
          break;
        }
        supervisor->on_message(t);
        ksu::autonomy::v1::ConeArray scan;
        Pose pose;
        // A scan from before the pose history has no pose: it would land at the oldest
        if (!ready || !scan.ParseFromString(envelope->bytes) || !history.has(scan.header().stamp_ns()) ||
            !history.at(scan.header().stamp_ns(), pose)) {
          continue;
        }
        std::vector<Detection> detections;
        for (const auto& c : scan.cones()) {
          bool known = false;
          const Colour colour = to_colour(c.color(), known);
          if (known) {
            detections.push_back({c.x(), c.y(), colour, c.confidence()});
          }
        }
        mapped->mapper().update(scan.header().stamp_ns(), pose, detections);
      }
      cmd = mapped->step(t, drives, obs);
      // Supervision: perception gone holds the speed to a creep and then stops the car; it only
      // lowers what the line asks for. dv_drive_command below goes out as always, so the VCU's
      // stack-alive check (DD.3.2.2) hears the same stack in every mode
      if (supervisor->update(t, int(nodes->count_under("perception")), obs.vx, vcu_lets_drive)) {
        const auto& s = supervisor->status();
        if (s.mode == SupervisorMode::kNominal) {
          spdlog::info("t {:.2f} s: perception is back: driving as planned", t);
        } else {
          spdlog::warn("t {:.2f} s: supervisor: {}: {}", t, mode_name(s.mode), s.reason);
        }
      }
      cmd = supervise(t, drives, mapped->follower(), obs, &mapped->mapper(), cmd);
      if (supervisor->mode() != last_supervisor_mode || now >= next_supervisor_at) {
        last_supervisor_mode = supervisor->mode();
        next_supervisor_at = now + std::chrono::seconds(1);
        publisher.publish("supervisor/status", to_message(supervisor->status(), supervisor_seq++));
      }
      if (mapped->replanned()) {
        publisher.publish("planner/path", to_message(mapped->line(), path_seq++));
      }
      if (ready && now >= next_map_at) {
        next_map_at = now + std::chrono::milliseconds(500);
        publisher.publish("map/cones", to_message(mapped->mapper().cones(), map_seq++));
      }
      if (mapped->finished() && !was_finished) {
        spdlog::info("past the finish and stopped: the mission's done");
        was_finished = true;
      }
      if (drives && ++status_ticks % 200 == 0 && !mapped->follower().plan().v.empty()) {
        const auto& f = mapped->follower();
        const auto& line = mapped->line();
        spdlog::info(
            "{} cones mapped, line {:.0f} m to {}, {:.1f} m/s (plan {:.1f}), off the line {:.2f} m: {:.0f} N "
            "m, "
            "{:.1f} deg, {:.0f} bar",
            mapped->mapper().cones().size(), line.s.empty() ? 0.0 : line.s.back(),
            line.s_finish >= 0 ? "the finish" : "its end", obs.vx, f.plan().v[f.index()], f.lateral_error(),
            cmd.torque_nm, cmd.steer_deg, cmd.brake_bar);
      }
    } else {
      const auto obs = raw_pose ? to_track_frame(vn, track->origin_lat, track->origin_lon) : to_obs(estimate);
      if (ready) {
        publisher.publish("state/estimate", to_message(estimate, seq++));
      }
      // The endurance pacer (#575): each sector of the plan's energy it trims the pace from what the BMS
      // says was spent; the follower drives the plan's speeds at that pace. Its state on control/pacer
      if (heard.pacer && drives && !driver->finished()) {
        std::lock_guard lock(heard.mutex);
        Pacer& pacer = *heard.pacer;
        const auto& f = driver->follower();
        const double done =
            energy_laps(f.laps_done(), f.index(), f.plan().e_cum, f.plan().s, f.plan().length);
        const bool trimmed = pacer.update(heard.t(now), done);
        if (trimmed) {
          driver->set_pace(pacer.pace());
          const auto& s = pacer.state();
          spdlog::info(
              "t {:.1f} s: pacer: {:.2f} of {} laps, {:.3f} kWh spent (V x I {:.3f}, SOC {:.1f} % says "
              "{:.3f}), "
              "{:.3f} left to {:.0f} %: {:.3f} kWh a lap allowed, {:.3f} at the plan's speeds; pace {:.3f} "
              "(target {:.3f}){}",
              t, s.laps_done, pacer.config().laps, s.energy_used_kwh, s.energy_vi_kwh, 100 * s.soc,
              s.energy_soc_kwh, s.remaining_kwh, 100 * pacer.config().soc_end, s.need_lap_kwh, s.lap_kwh_at_1,
              s.pace, s.pace_target, s.gap ? "; after a gap in the current: the SOC's energy taken" : "");
        }
        if (trimmed || now >= next_pacer_at) {
          next_pacer_at = now + std::chrono::seconds(1);
          publisher.publish("control/pacer", to_message(pacer, heard.pack_v, heard.pack_i, pacer_seq++));
        }
      }
      cmd = driver->step(t, drives, obs);
      supervisor->update(t, 0, obs.vx, vcu_lets_drive);  // no perception to watch: the line only
      cmd = supervise(t, drives, driver->follower(), obs, nullptr, cmd);
      if (supervisor->mode() != last_supervisor_mode || now >= next_supervisor_at) {
        last_supervisor_mode = supervisor->mode();
        next_supervisor_at = now + std::chrono::seconds(1);
        publisher.publish("supervisor/status", to_message(supervisor->status(), supervisor_seq++));
      }
      if (driver->finished() && !was_finished) {
        if (driver->follower().plan().closed) {
          spdlog::info("{} laps: the mission's done", driver->laps_done());
        } else {
          spdlog::info("past the finish and stopped: the mission's done");
        }
        was_finished = true;
      }
      // Every 2 s while driving: where it is on the plan, and what it asks for
      if (drives && ++status_ticks % 200 == 0) {
        const auto& f = driver->follower();
        spdlog::info(
            "s {:.0f} m, {:.1f} m/s (plan {:.1f}), off the line {:.2f} m: {:.0f} N m, {:.1f} deg, {:.0f} bar",
            f.plan().s[f.index()], obs.vx, f.target_speed(f.index()), f.lateral_error(), cmd.torque_nm,
            cmd.steer_deg, cmd.brake_bar);
      }
    }

    // The yaw rate request for the car computer's torque vectoring (#445), every period it drives
    // a plan or as it stops (active false: the controller's own target at once). A request: the
    // controller takes it only fresh and in order, and the VCU bounds the motors whatever it does
    if (!inspection) {
      const bool active = drives && cmd.yaw_request && !cmd.mission_finished;
      if (active || was_requesting) {
        ksu::autonomy::v1::YawRequest request;
        request.mutable_header()->set_stamp_ns(now_ns());
        request.mutable_header()->set_seq(yaw_seq++);
        request.mutable_header()->set_frame_id("base_link");
        request.set_active(active);
        request.set_steer_rad(active ? cmd.yaw_request_steer_rad : 0.0);
        request.set_yaw_rate_rad_s(active ? cmd.yaw_request_rate : 0.0);
        publisher.publish("control/yaw_request", request);
      }
      was_requesting = active;
    }

    // The brakes, regen first (#557): only while it drives, not once it aborts or as it holds the
    // car for Finished (those are hydraulic, as the EBS); the VCU bounds the regen and says what it
    // gives, and the hydraulics take the rest
    BrakeSplit brakes;
    brakes.brake_bar = cmd.brake_bar;
    if (regen_car) {
      brakes = blend_brakes(*regen_car, cmd.brake_bar, vcu_motor_nm,
                            drives && !cmd.abort && !cmd.mission_finished);
    }
    auto& m = tx.msg;
    m.dv_torque_request = cmd.torque_nm;
    m.dv_steering_angle = cmd.steer_deg;
    m.dv_brake_pressure = brakes.brake_bar;
    m.dv_mission_finished = cmd.mission_finished;
    m.dv_abort = cmd.abort;
    m.dv_abort_reason = uint8_t(cmd.abort_reason);
    if (cmd.abort && !abort_sent) {
      spdlog::warn("t {:.2f} s: the run ends: dv_abort ({}) to the VCU, the brakes held until its Emergency",
                   t, abort_name(supervisor->abort_reason()));
      abort_sent = true;
    }
    if (abort_sent && !emergency_seen && status == 3) {
      spdlog::info("t {:.2f} s: the VCU confirms Emergency", t);
      emergency_seen = true;
    }
    uint8_t data_out[8];
    const uint8_t len = tx.encode(data_out);
    send_command(ksu::can::dv_drive_command::kId, data_out, len);
    if (regen_car && regen_car->any_regen()) {
      auto& r = regen_tx.msg;
      r.dv_regen_fl = brakes.regen_motor_nm[0];
      r.dv_regen_fr = brakes.regen_motor_nm[1];
      r.dv_regen_rl = brakes.regen_motor_nm[2];
      r.dv_regen_rr = brakes.regen_motor_nm[3];
      const uint8_t regen_len = regen_tx.encode(data_out);
      send_command(ksu::can::dv_regen_command::kId, data_out, regen_len);
    }
    if (link) {
      link->send();  // this period's commands, one packet
    }

    next += std::chrono::milliseconds(10);
    if (!member) {
      std::this_thread::sleep_until(next);
    }
  }
  reader.stop();
  return 0;
}
