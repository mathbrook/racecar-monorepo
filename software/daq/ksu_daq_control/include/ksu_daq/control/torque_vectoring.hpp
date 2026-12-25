#pragma once

// Torque vectoring for the hub motor cars: each hub motor's torque, for the VCU's
// pi_motor_torque_command (0x011). A port of kmslap's TorqueController
// (analysis/kmslap/vcu/torque_control.py), its two vectoring modes, checked against it by
// vectors it makes (codegen/gen_torque_control.py, tests/vectors/torque_control_<mode>_<vehicle>.csv):
//
//   yaw  the driver's torque split front / rear by axle load, then a yaw moment by left / right
//        differences on each hub axle: a PI on the yaw rate error, against a target from the
//        steer and speed (steady-state bicycle model, capped at mu_yaw g / v). Then each motor's
//        limit at its speed, and a per-wheel slip limit (a scale on each wheel)
//   qp   every motor's torque at once from a small QP each period (after HyTech's drivebrain):
//        track the driver's torque and the yaw PI's moment, keep each wheel's slip off its peak,
//        change smoothly, keep each wheel's share of the total by grip; within each wheel's
//        grip (the tyre's peak against the wheel's load, estimated from the IMU and speed), the
//        motors' limits and the electrical power limit. The yaw target capped at the lateral
//        acceleration the tyres give
//
// The yaw rate target can come from a plan instead (Inputs::plan: the stack's, #445): its yaw
// rate, plus the steer's away from its steer.
//
// Only the hub motor cars without a central motor (4wd_*): the frame carries hub motors only.
// The port leaves out kmslap's central motor, regen (the VCU's own, docs/regen.md), its
// friction circle and torque recovery options (off by default there too).

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "ksu_daq/models/vehicle_params.hpp"

namespace ksu_daq::control {

// The car, from vehicle_params/<vehicle>.toml and its torque control calibration,
// vehicle_params/torque_control/<vehicle>.toml (the hub motor and the tyre's peaks)
struct TorqueCar {
  double mass = 0, cg_height = 0, wheelbase = 0, front_weight = 0, track_front = 0, track_rear = 0;
  double roll_stiffness_front = 0, rho = 0, cla = 0, aero_front = 0, tire_radius = 0;
  double hub_ratio = 0, hub_gear_eff = 0, power_limit = 0;
  double pitch_tau = 0, roll_tau = 0;  // the lags on the accelerations, as the load transfer has them
  std::array<bool, 4> hub{};           // a hub motor at fl, fr, rl, rr

  struct Motor {
    double peak_torque = 0, peak_power = 0, max_rpm = 0, inverter_eff = 0, kt = 0;
    double torque_scale = 1, speed_scale = 1, power_scale = 1;
    std::vector<double> iron_rpm, iron_w, copper_arms, copper_w;
    // N m at the shaft at most at this speed (either way): peak torque, then constant power, 0 past max_rpm
    double max_torque(double rpm) const;
    // shaft power / electrical, motor x inverter, 0.3 to 1
    double efficiency(double rpm, double torque) const;
  } motor;

  // Against wheel load: the peak's slip, grip and the linear tyre's stiffness to it
  std::vector<double> tire_fz, tire_kappa_peak, tire_mu_peak, tire_c_kappa;

  // Nothing, and why in error, if a value is missing or the car isn't one this controls
  static std::optional<TorqueCar> from(const models::VehicleParams& params, const models::VehicleParams& calibration,
                                       std::string& error);
  // N m at the wheel the motor at wheel w gives at most, at this wheel speed (rad/s)
  double wheel_cap(int w, double omega) const;
};

// kmslap's defaults (TorqueController.__init__)
struct TorqueTuning {
  double k_us = 0;  // rad/(m/s^2): the handling to aim for (0: neutral)
  double mu_yaw = 1.3;
  double yaw_kp = 4000, yaw_ki = 4000;  // N m of yaw moment per rad/s of error, and of its integral
  double yaw_v_ref = 10;                // m/s above which the gains grow with speed (0: never)
  double slip_target = 0.10, slip_band = 0.10, slip_tau = 0.02;  // yaw: the per-wheel slip limit
  std::array<double, 4> qp_weights{1.0, 4.0, 0.05, 0.2};          // driver torque, yaw moment, change, split
  double qp_slip_weight = 20;
  double mu_frac = 1;
  double inside_regen = 5;  // N m at a motor an inside wheel may brake while driving and turning
  double ay_margin = 1.05;
  double launch_speed = 3;
};

class TorqueVectoring {
 public:
  enum class Mode { kYaw, kQp };

  struct Plan {
    double steer = 0;     // the plan's road wheel angle here, rad
    double yaw_rate = 0;  // its yaw rate, rad/s
  };

  struct Inputs {
    double ask = 0;    // N m at the wheels, all together: the driver's; under 0 taken as 0
    double steer = 0;  // road wheel angle, rad, + left. NaN: not known (the target is the plan's, or none)
    std::array<double, 4> omega{};  // wheel speeds fl, fr, rl, rr, rad/s
    double vx = 0;                  // m/s
    double yaw_rate = 0;            // rad/s, + left
    double ax = 0, ay = 0;          // m/s^2, + forward, + left (lagged, as the load transfer)
    std::optional<Plan> plan;
  };

  struct Outputs {
    std::array<double, 4> motor_nm{};  // at each motor's shaft; 0 where there's none
    double yaw_ref = 0;                // rad/s: the target (the yaw rate itself without one)
    double yaw_moment = 0;             // N m asked of the vectoring
    bool has_target = false;           // a yaw rate target (a steer or a plan)
    std::array<double, 4> slip{};      // each wheel's slip ratio, as the controller measures it
    int qp_iterations = 0;
    bool qp_optimal = true;
  };

  TorqueVectoring(const TorqueCar& car, Mode mode, double period_s, const TorqueTuning& tuning = {});

  Outputs step(const Inputs& in);
  // Back to its initial state (integrator, slip filters, last torques)
  void reset();

  Mode mode() const { return mode_; }
  const TorqueCar& car() const { return car_; }

 private:
  double yaw_moment(const Inputs& in, double ay_cap, Outputs& out);
  void measure_slip(const Inputs& in, Outputs& out);
  std::array<double, 4> qp(const Inputs& in, const std::array<double, 4>& cap, double ask, Outputs& out);

  TorqueCar car_;
  Mode mode_;
  double period_;
  TorqueTuning t_;
  double alpha_;
  double yaw_integral_ = 0;
  std::array<double, 4> k_{1, 1, 1, 1};  // yaw: the slip limit's scale on each wheel
  std::array<double, 4> kappa_{};
  std::array<double, 4> t_prev_{};  // qp: the wheel torques it gave last
};

// What goes to the VCU (pi_motor_torque_command), as it takes them (Drivetrain::command_motors):
// drive only (a negative or NaN torque is 0), each motor within its limit at its speed (and the
// frame's +-40.94 N m), and all of them together at the wheels no more than the driver's request
// (EV.3.1.3), every motor scaled alike so the split stands. So the VCU's own clamps never have to act.
// omega: wheel speeds, rad/s; ask: N m at the wheels, all together
std::array<double, 4> limit_for_vcu(const TorqueCar& car, const std::array<double, 4>& motor_nm,
                                    const std::array<double, 4>& omega, double ask);

// Linear interpolation, flat past the ends (numpy's interp)
double interp(double x, const std::vector<double>& xs, const std::vector<double>& ys);

}  // namespace ksu_daq::control
