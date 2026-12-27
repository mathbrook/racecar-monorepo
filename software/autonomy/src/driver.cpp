#include "ksu_autonomy/driver.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>
#include <numbers>

namespace ksu_autonomy {

namespace {

constexpr double kEarthRadius = 6'371'008.8;  // kmslap/events/track.py, as Track::to_lat_lon
constexpr double kDeg = 180.0 / std::numbers::pi;
constexpr double kStopped = 0.3;  // m/s: at a standstill, as far as finishing goes

}  // namespace

ksu_daq::sim::DriverObs to_track_frame(const VectorNav& vn, double origin_lat_deg, double origin_lon_deg) {
  ksu_daq::sim::DriverObs obs{};
  obs.X = (vn.lon_deg - origin_lon_deg) / kDeg * (kEarthRadius * std::cos(origin_lat_deg / kDeg));
  obs.Y = (vn.lat_deg - origin_lat_deg) / kDeg * kEarthRadius;
  obs.psi = (90 - vn.yaw_deg) / kDeg;
  const double c = std::cos(obs.psi), s = std::sin(obs.psi);
  obs.vx = vn.v_east * c + vn.v_north * s;
  obs.vy = -vn.v_east * s + vn.v_north * c;
  obs.r = -vn.yaw_rate;
  obs.ay = -vn.accel_y;
  return obs;
}

ksu_daq::sim::DriverObs to_obs(const StateEstimate& e) {
  return {e.x, e.y, e.yaw, e.vx, e.vy, e.yaw_rate, e.accel_y};
}

DriveCommand Driver::step(double t, bool driving, const ksu_daq::sim::DriverObs& obs) {
  DriveCommand out;
  if (finished_) {
    // Done: no torque, brakes on, until the VCU has stopped the car and finished
    out.brake_bar = kFullBrakeBar / 2;
    out.mission_finished = true;
    return out;
  }
  if (!driving) {
    return out;
  }
  const auto& plan = follower_.plan();
  if (plan.closed && !stop_set_) {
    // A lap plan has no stop of its own: after the laps, a stop kStopPastM past the line
    follower_.set_stop(laps_ * plan.length + kStopPastM, kStopDecel);
    stop_set_ = true;
  }
  const ksu_daq::sim::DriverCommand cmd = follower_(t, obs);
  // Done: a lap plan's after its laps and stopped past the line (or well past the stop, still
  // rolling: the brakes then); a DV event's line (open) once past the finish and stopped, the
  // plan having braked it to a stop in the event's stop zone, or at the line's end
  const size_t i = follower_.index();
  const bool stopped = std::hypot(obs.vx, obs.vy) < kStopped;
  const bool done = plan.closed ? follower_.laps_done() >= laps_ &&
                                      (stopped || follower_.distance() > laps_ * plan.length + 2 * kStopPastM)
                                : (plan.s[i] >= plan.s_finish && stopped) || i + 1 >= plan.s.size();
  if (done) {
    finished_ = true;
    return step(t, driving, obs);
  }
  out.torque_nm = cmd.pedal * follower_.plan().peak_torque;
  out.steer_deg = cmd.steering_wheel / steer_ratio_ * kDeg;
  out.brake_bar = cmd.brake * kFullBrakeBar;
  out.yaw_request = true;
  out.yaw_request_steer_rad = follower_.steer_feedforward();
  out.yaw_request_rate = follower_.yaw_rate_feedforward();
  return out;
}

bool planner_limits_from_plan(const std::string& plan_json_path, PlannerConfig& config, std::string& error) {
  std::ifstream file(plan_json_path);
  if (!file) {
    error = plan_json_path + ": can't read it";
    return false;
  }
  const nlohmann::json doc = nlohmann::json::parse(file, nullptr, false);
  if (doc.is_discarded()) {
    error = plan_json_path + ": not JSON";
    return false;
  }
  const auto plan = doc.find("plan");
  if (plan == doc.end() || !plan->is_object() || !plan->contains("mapped")) {
    return true;  // the planner's own limits
  }
  const nlohmann::json& mapped = plan->at("mapped");
  PlannerConfig out = config;
  const std::pair<const char*, double*> limits[] = {{"speed_max", &out.speed_max},
                                                    {"lateral_accel", &out.lateral_accel},
                                                    {"accel", &out.accel},
                                                    {"brake", &out.brake}};
  for (const auto& [name, value] : limits) {
    const auto it = mapped.find(name);
    if (it == mapped.end()) {
      continue;
    }
    if (!it->is_number() || !(it->get<double>() > 0) || !std::isfinite(it->get<double>())) {
      error = plan_json_path + ": plan.mapped." + name + " must be a positive number";
      return false;
    }
    *value = it->get<double>();
  }
  config = out;
  return true;
}

std::optional<MappedDriver> MappedDriver::create(ksu_daq::sim::Plan gains,
                                                 const ksu_daq::models::VehicleParams& params,
                                                 std::string& error, PlannerConfig planner,
                                                 MapperConfig mapper) {
  const auto* wheelbase = params.find("wheelbase");
  const auto* front_weight = params.find("front_weight");
  const auto* ratio = params.find("steer_ratio");
  if (wheelbase == nullptr || front_weight == nullptr || ratio == nullptr) {
    error = "the car's parameters lack wheelbase, front_weight or steer_ratio";
    return std::nullopt;
  }
  ksu_daq::sim::Plan line = gains;
  line.closed = false;
  auto follower = ksu_daq::sim::PlanFollower::create(std::move(line), params, error);
  if (!follower) {
    return std::nullopt;
  }
  return MappedDriver(std::move(*follower), std::move(gains), wheelbase->value,
                      front_weight->value * wheelbase->value, ratio->value, planner, mapper);
}

DriveCommand MappedDriver::step(double t, bool driving, const ksu_daq::sim::DriverObs& obs) {
  DriveCommand out;
  replanned_ = false;
  if (t - replanned_at_ >= kReplanS) {
    replanned_at_ = t;
    PlannedLine line = planner_.plan(mapper_.cones(), {obs.X, obs.Y, obs.psi, obs.vx, t});
    if (!line.empty()) {
      line_ = std::move(line);
      ksu_daq::sim::Plan plan = gains_;
      plan.closed = false;
      plan.s = line_.s;
      plan.x = line_.x;
      plan.y = line_.y;
      plan.heading = line_.heading;
      plan.k = line_.curvature;
      plan.v = line_.speed;
      plan.a_target = line_.a_target;
      // Kinematic feedforward, as the DV plans' (the steering corrects the rest)
      for (size_t i = 0; i < plan.s.size(); ++i) {
        plan.steer_ff.push_back(std::atan(wheelbase_ * plan.k[i]));
        plan.beta_ff.push_back(lr_ * plan.k[i]);
        plan.yaw_ff.push_back(plan.v[i] * plan.k[i]);
      }
      plan.length = plan.s.back();
      plan.s_finish = line_.s_finish;
      follower_.set_plan(std::move(plan));
      have_line_ = replanned_ = true;
    }
  }
  if (finished_ ||
      (driving && have_line_ && planner_.finished_line() && std::hypot(obs.vx, obs.vy) < kStopped)) {
    // Done: no torque, brakes on, until the VCU has stopped the car and finished
    finished_ = true;
    out.brake_bar = kFullBrakeBar / 2;
    out.mission_finished = true;
    return out;
  }
  if (!driving || !have_line_) {
    return out;
  }
  const ksu_daq::sim::DriverCommand cmd = follower_(t, obs);
  out.torque_nm = cmd.pedal * gains_.peak_torque;
  out.steer_deg = cmd.steering_wheel / steer_ratio_ * kDeg;
  out.brake_bar = cmd.brake * kFullBrakeBar;
  out.yaw_request = true;
  out.yaw_request_steer_rad = follower_.steer_feedforward();
  out.yaw_request_rate = follower_.yaw_rate_feedforward();
  return out;
}

DriveCommand InspectionDriver::step(double t, bool driving, double rear_rpm) {
  DriveCommand out;
  if (finished_ || (started_ >= 0 && t - started_ >= kDriveS)) {
    // Done (#543): no torque, the steering straight, the brakes on, and Finished asked for until
    // the VCU has it
    finished_ = true;
    out.brake_bar = kFullBrakeBar / 2;
    out.mission_finished = true;
    return out;
  }
  if (!driving) {
    return out;
  }
  if (started_ < 0) {
    started_ = t;
  }
  // A linear chirp: the phase is the integral of the frequency, f0 + (f1 - f0) t / T, and on
  // at the last frequency after it
  const double u = std::min(t - started_, kSweepS), late = std::max(t - started_ - kSweepS, 0.0);
  const double cycles =
      kSweepFromHz * u + (kSweepToHz - kSweepFromHz) * u * u / (2 * kSweepS) + kSweepToHz * late;
  const double phase = 2 * std::numbers::pi * cycles;
  out.torque_nm = std::clamp(kTorqueGain * (kWheelRpm - rear_rpm), 0.0, kTorqueMaxNm);
  out.steer_deg = kSteerDeg * std::sin(phase);
  return out;
}

}  // namespace ksu_autonomy
