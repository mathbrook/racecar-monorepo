#pragma once

// A driver for the virtual car that laps a racing line: kmslap's PathFollower (python-data-
// analysis kmslap/driving/follower.py) following a lap plan kmslap exports (kmslap
// export-plan: plans/<track>_<vehicle>.csv and .json). The plan's steer, body slip and yaw
// rate are the feedforward; speed-scheduled LQR on the path errors corrects the steering;
// speed is the plan's acceleration plus a PI, turned into pedal and brake from the car's
// mass, drag and gearing, lifting as the rear slides. Called at 100 Hz, as kmslap does.

#include "ksu_daq/models/vehicle_params.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace ksu_daq::sim {

struct Plan {
  std::vector<double> s, x, y, heading, k, v, a_target, steer_ff, beta_ff, yaw_ff;
  // An endurance plan's (kmslap export-endurance, #575), else empty: the fastest the pace may take
  // the speeds to here (trackdrive's speed), and the plan's battery energy from the line's start to
  // here (kWh), which the stack's pacer weighs the lap by
  std::vector<double> v_max, e_cum;
  double length = 0;  // of the closed loop, or the open line
  double lap_time = 0;
  // A lap (closed), or a line from a start to a stop (open: the DV events' plans, kmslap
  // export-dv), with where along it the finish is (-1: none given)
  bool closed = true;
  double s_finish = -1;
  // follower gains (the plan's follower.gains). lateral: "lqr" (the speed-scheduled LQR below)
  // or "pid" (k_lateral, k_heading, k_yaw), each with the plan's feedforward and the integral
  std::string lateral = "lqr";
  double k_lateral = 0.08, k_heading = 1.0, k_yaw = 0.06;
  double k_lateral_i = 0.05, speed_preview = 0.3, speed_kp = 2, speed_ki = 1, accel_max = 6, brake_max = 16;
  double steer_preview = 0;  // s of travel the steer feedforward looks ahead (0: the plan's leads)
  double peak_torque = 240, max_steering_wheel = 2.0943951023931953, slide_lo = 0.12217304763960307,
         slide_hi = 0.20943951023931956;
  // the LQR's gains [speed][ay fraction][e_lat, e_lat_rate, e_head, yaw error], and the
  // lateral acceleration the tires give at each speed
  std::vector<double> lqr_speeds, lqr_fracs, ay_peak_speeds, ay_peak;
  std::vector<std::vector<std::array<double, 4>>> lqr;

  // json_path is the plan's .json; the .csv beside it has the line. with_line false: only the
  // follower's gains from the .json, the line left empty (for a stack that plans its own)
  static std::optional<Plan> load(const std::string& json_path, std::string& error, bool with_line = true);
};

struct DriverObs {
  double X, Y, psi, vx, vy, r, ay;
};

struct DriverCommand {
  double pedal = 0;           // 0..1
  double brake = 0;           // 0..1
  double steering_wheel = 0;  // rad, + left
};

class PlanFollower {
 public:
  // Nothing, and the missing names in error, unless params has the car's mass, geometry,
  // gearing, aero and brakes
  static std::optional<PlanFollower> create(Plan plan, const models::VehicleParams& params, std::string& error);

  DriverCommand operator()(double t, const DriverObs& obs);

  // Follows a new line from here on (a stack planning as it goes): the integrals carry over,
  // the nearest point is searched again from the line's start
  void set_plan(Plan plan) {
    plan_ = std::move(plan);
    i_ = 0;
    placed_ = false;
    continuity_lost_ = false;
  }
  const Plan& plan() const { return plan_; }
  size_t index() const { return i_; }
  double lateral_error() const { return e_lat_; }
  // The last step's heading error, rad: the car's heading less the plan's (its body slip taken
  // off), in -pi..pi
  double heading_error() const { return e_head_; }
  // The nearest point has jumped along the line further than the car could have gone since the
  // last step (its speed times the step, and kJumpMarginM): it has snapped to another part of the
  // course that passes near (a forward search of 200 points finds a returning section first), and
  // where the follower thinks the car is means nothing. Stays so until the next set_plan
  bool continuity_lost() const { return continuity_lost_; }
  static constexpr double kJumpMarginM = 2.0;
  // How far along the plan the car is, m: on a closed plan, its laps done and where it is on this
  // one
  double distance() const { return laps_done_ * plan_.length + (plan_.s.empty() ? 0.0 : plan_.s[i_]); }
  // From now on, slow to a stop at `distance` (as distance() counts it), braking at `decel` m/s^2:
  // the speed target is held to sqrt(2 decel (stop - distance)) and is 0 past it. A closed plan's
  // stop after its laps (trackdrive's stop zone), which the plan itself doesn't have
  void set_stop(double distance, double decel) {
    stop_at_ = distance;
    stop_decel_ = decel;
  }
  // The pace (#575, the stack's endurance pacer): the plan's speeds scaled by it (its acceleration by
  // its square), never past the plan's v_max where it has one. 1: the plan as it is
  void set_pace(double pace) { pace_ = pace; }
  double pace() const { return pace_; }
  // The speed the plan asks for at point i at this pace
  double target_speed(size_t i) const {
    const double v = pace_ * plan_.v[i];
    return plan_.v_max.empty() ? v : std::min(v, plan_.v_max[i]);
  }
  // The last step's feedforward: the road wheel angle (rad, + left) and the yaw rate (rad/s) the
  // plan has here at the car's speed. What the stack asks torque vectoring to aim for (#445)
  double steer_feedforward() const { return steer_ff_; }
  double yaw_rate_feedforward() const { return yaw_rate_ff_; }
  int laps_done() const { return laps_done_; }
  const std::vector<double>& lap_times() const { return lap_times_; }

 private:
  struct Car {
    double mass, front_weight, wheelbase, steer_ratio, tire_radius, final_drive, driveline_eff, max_brake_torque,
      rho, cda, cla, crr;
  };
  PlanFollower(Plan plan, Car car) : plan_(std::move(plan)), car_(car) {}
  size_t ahead(size_t i, double dist) const;

  Plan plan_;
  Car car_;
  size_t i_ = 0;
  double integral_ = 0, lat_integral_ = 0, e_lat_ = 0, e_head_ = 0, steer_ff_ = 0, yaw_rate_ff_ = 0;
  double stop_at_ = -1, stop_decel_ = 0;  // set_stop (stop_at_ < 0: none)
  double pace_ = 1;
  bool placed_ = false, continuity_lost_ = false;  // the nearest point found once on this plan; jumped
  std::optional<double> t_last_;
  int laps_done_ = 0;
  std::vector<double> lap_times_;
};

}  // namespace ksu_daq::sim
