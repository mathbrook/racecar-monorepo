#include "ksu_autonomy/driver.hpp"

#include <cmath>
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
  const ksu_daq::sim::DriverCommand cmd = follower_(t, obs);
  // Done: a lap's after its laps; a DV event's line (open) once past the finish and stopped,
  // the plan having braked it to a stop in the event's stop zone, or at the line's end
  const auto& plan = follower_.plan();
  const size_t i = follower_.index();
  const bool done = plan.closed ? follower_.laps_done() >= laps_
                                : (plan.s[i] >= plan.s_finish && std::hypot(obs.vx, obs.vy) < kStopped) ||
                                      i + 1 >= plan.s.size();
  if (done) {
    finished_ = true;
    return step(t, driving, obs);
  }
  out.torque_nm = cmd.pedal * follower_.plan().peak_torque;
  out.steer_deg = cmd.steering_wheel / steer_ratio_ * kDeg;
  out.brake_bar = cmd.brake * kFullBrakeBar;
  return out;
}

}  // namespace ksu_autonomy
