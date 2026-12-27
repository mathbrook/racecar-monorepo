#include "ksu_daq/control/torque_vectoring.hpp"

#include <algorithm>
#include <cmath>

#include "ksu_daq/control/small_qp.hpp"
#include "ksu_daq/models/wheel_loads.hpp"

namespace ksu_daq::control {

namespace {

constexpr double kPi = 3.141592653589793;
constexpr double kG = 9.81;               // kmslap's G
constexpr double kFrameMaxNm = 2047 * 0.02;  // pi_motor_torque_command: 12 bits signed, 0.02 N m

double rpm_of(double omega, double ratio) { return std::abs(omega) * ratio * 60 / (2 * kPi); }

}  // namespace

double interp(double x, const std::vector<double>& xs, const std::vector<double>& ys) {
  if (xs.empty()) {
    return 0;
  }
  if (!(x > xs.front())) {
    return ys.front();
  }
  if (x >= xs.back()) {
    return ys.back();
  }
  const auto hi = std::upper_bound(xs.begin(), xs.end(), x);
  const size_t j = size_t(hi - xs.begin());
  const size_t i = j - 1;
  const double f = (x - xs[i]) / (xs[j] - xs[i]);
  return ys[i] + f * (ys[j] - ys[i]);
}

double TorqueCar::Motor::max_torque(double rpm) const {
  rpm = std::abs(rpm);
  if (rpm >= max_rpm) {
    return 0;
  }
  const double w = std::max(rpm * 2 * kPi / 60, 1e-6);
  return std::min(peak_torque, peak_power / w);
}

double TorqueCar::Motor::efficiency(double rpm, double torque) const {
  const double p = std::abs(torque * rpm * 2 * kPi / 60);
  const double losses = power_scale * (interp(std::abs(rpm) * speed_scale, iron_rpm, iron_w) +
                                       interp(std::abs(torque) * torque_scale / kt, copper_arms, copper_w));
  const double eta = p / std::max(p + losses, 1e-9);
  return std::clamp(eta * inverter_eff, 0.3, 1.0);
}

double TorqueCar::wheel_cap(int w, double omega) const {
  if (!hub[size_t(w)]) {
    return 0;
  }
  return motor.max_torque(rpm_of(omega, hub_ratio)) * hub_ratio * hub_gear_eff;
}

std::optional<TorqueCar> TorqueCar::from(const models::VehicleParams& params, const models::VehicleParams& calibration,
                                         std::string& error) {
  TorqueCar c;
  std::string missing;
  const auto number = [&](const models::VehicleParams& from, const char* section, const char* name, double& out) {
    const auto* p = from.find(section, name);
    if (p == nullptr || !p->values.empty()) {
      missing += std::string(missing.empty() ? "" : ", ") + section + "." + name;
      return;
    }
    out = p->value;
  };
  const auto array = [&](const char* section, const char* name, std::vector<double>& out) {
    const auto* p = calibration.find(section, name);
    if (p == nullptr || p->values.empty()) {
      missing += std::string(missing.empty() ? "" : ", ") + section + "." + name;
      return;
    }
    out = p->values;
  };
  const char* car_names[] = {"mass",       "cg_height", "wheelbase", "front_weight", "track_front",
                             "track_rear", "roll_stiffness_front",   "rho",        "cla",
                             "aero_front", "tire_radius", "hub_ratio", "hub_gear_eff", "power_limit",
                             "pitch_tau",  "roll_tau"};
  double* car_values[] = {&c.mass,       &c.cg_height,   &c.wheelbase, &c.front_weight, &c.track_front,
                          &c.track_rear, &c.roll_stiffness_front, &c.rho, &c.cla,       &c.aero_front,
                          &c.tire_radius, &c.hub_ratio,  &c.hub_gear_eff, &c.power_limit, &c.pitch_tau,
                          &c.roll_tau};
  for (size_t i = 0; i < std::size(car_names); ++i) {
    number(params, "car", car_names[i], *car_values[i]);
  }
  number(calibration, "motor", "peak_torque", c.motor.peak_torque);
  number(calibration, "motor", "peak_power", c.motor.peak_power);
  number(calibration, "motor", "max_rpm", c.motor.max_rpm);
  number(calibration, "motor", "inverter_eff", c.motor.inverter_eff);
  number(calibration, "motor", "torque_constant", c.motor.kt);
  number(calibration, "motor", "torque_scale", c.motor.torque_scale);
  number(calibration, "motor", "speed_scale", c.motor.speed_scale);
  number(calibration, "motor", "power_scale", c.motor.power_scale);
  array("motor", "iron_rpm", c.motor.iron_rpm);
  array("motor", "iron_w", c.motor.iron_w);
  array("motor", "copper_arms", c.motor.copper_arms);
  array("motor", "copper_w", c.motor.copper_w);
  array("tire", "fz", c.tire_fz);
  array("tire", "kappa_peak", c.tire_kappa_peak);
  array("tire", "mu_peak", c.tire_mu_peak);
  array("tire", "c_kappa", c.tire_c_kappa);
  std::vector<double> positions;
  array("car", "hub_positions", positions);
  if (!missing.empty()) {
    error = "no " + missing;
    return std::nullopt;
  }
  if (!calibration.vehicle().empty() && !params.vehicle().empty() && calibration.vehicle() != params.vehicle()) {
    error = "the calibration is " + calibration.vehicle() + "'s, the parameters " + params.vehicle() + "'s";
    return std::nullopt;
  }
  const auto same_size = [](const std::vector<double>& a, const std::vector<double>& b) {
    return a.size() == b.size() && a.size() >= 2;
  };
  if (positions.size() != 4 || !same_size(c.motor.iron_rpm, c.motor.iron_w) ||
      !same_size(c.motor.copper_arms, c.motor.copper_w) || !same_size(c.tire_fz, c.tire_kappa_peak) ||
      !same_size(c.tire_fz, c.tire_mu_peak) || !same_size(c.tire_fz, c.tire_c_kappa) || !(c.motor.kt > 0)) {
    error = "a calibration table of the wrong size, or no torque constant";
    return std::nullopt;
  }
  bool any = false;
  for (size_t w = 0; w < 4; ++w) {
    c.hub[w] = positions[w] != 0;
    any = any || c.hub[w];
  }
  if (!any || !(c.hub_ratio > 0) || !(c.tire_radius > 0)) {
    error = "no hub motors";
    return std::nullopt;
  }
  return c;
}

TorqueVectoring::TorqueVectoring(const TorqueCar& car, Mode mode, double period_s, const TorqueTuning& tuning)
    : car_(car), mode_(mode), period_(period_s), t_(tuning), alpha_(std::min(1.0, period_s / tuning.slip_tau)) {}

void TorqueVectoring::reset() {
  yaw_integral_ = 0;
  k_ = {1, 1, 1, 1};
  kappa_ = {};
  t_prev_ = {};
}

// kmslap's _yaw_moment. ay_cap: m/s^2 the target is capped at (ay = v r); <= 0: mu_yaw g
double TorqueVectoring::yaw_moment(const Inputs& in, double ay_cap, Outputs& out) {
  const TorqueCar& c = car_;
  const double v = std::max(in.vx, 1.0);
  const double gain = v / (c.wheelbase + t_.k_us * v * v);
  out.has_target = std::isfinite(in.steer) || in.plan.has_value();
  if (!out.has_target) {
    // Nothing to aim for: no yaw moment, and the integrator starts afresh when there is
    yaw_integral_ = 0;
    out.yaw_ref = in.yaw_rate;
    return 0;
  }
  double ref = 0;
  if (!in.plan) {
    ref = gain * in.steer;
  } else {
    ref = in.plan->yaw_rate + (std::isfinite(in.steer) ? gain * (in.steer - in.plan->steer) : 0.0);
  }
  const double cap = (ay_cap > 0 ? ay_cap : t_.mu_yaw * kG) / v;
  ref = std::clamp(ref, -cap, cap);
  const double err = ref - in.yaw_rate;
  yaw_integral_ = std::clamp(yaw_integral_ + err * period_, -0.5, 0.5);
  out.yaw_ref = ref;
  // The gains grow with speed above yaw_v_ref (the car's own yaw damping falls as 1/v)
  const double k = t_.yaw_v_ref > 0 ? std::max(1.0, in.vx / t_.yaw_v_ref) : 1.0;
  return in.vx > 3.0 ? k * (t_.yaw_kp * err + t_.yaw_ki * yaw_integral_) : 0.0;
}

// kmslap's _slip: each wheel's slip against its own ground speed, and the slip limit's scale
void TorqueVectoring::measure_slip(const Inputs& in, Outputs& out) {
  const TorqueCar& c = car_;
  const double side[4] = {c.track_front / 2, -c.track_front / 2, c.track_rear / 2, -c.track_rear / 2};
  for (size_t w = 0; w < 4; ++w) {
    const double v = in.vx - in.yaw_rate * side[w];
    const double slip = (in.omega[w] * c.tire_radius - v) / std::max(std::abs(v), 1.0);
    kappa_[w] = slip;
    out.slip[w] = slip;
    const double target = std::clamp(1 - (std::abs(slip) - t_.slip_target) / t_.slip_band, 0.0, 1.0);
    k_[w] += alpha_ * (target - k_[w]);
  }
}

TorqueVectoring::Outputs TorqueVectoring::step(const Inputs& in) {
  const TorqueCar& c = car_;
  Outputs out;
  measure_slip(in, out);
  std::array<double, 4> cap{};
  for (int w = 0; w < 4; ++w) {
    cap[size_t(w)] = c.wheel_cap(w, in.omega[size_t(w)]);
  }
  const double cap_f = cap[0] + cap[1], cap_r = cap[2] + cap[3];
  const double ask = std::isfinite(in.ask) ? std::max(in.ask, 0.0) : 0.0;

  std::array<double, 4> wheel{};
  if (mode_ == Mode::kQp) {
    wheel = qp(in, cap, ask, out);
  } else {
    // The split by axle load (kmslap's front_share in the load mode)
    const double down = 0.5 * c.rho * in.vx * in.vx * c.cla;
    const double front =
      c.mass * kG * c.front_weight - c.mass * in.ax * c.cg_height / c.wheelbase + down * c.aero_front;
    const double f = std::clamp(front / (c.mass * kG + down), 0.0, 1.0);
    double t_f = std::min(f * ask, cap_f);
    const double t_r = std::min(ask - t_f, cap_r);
    t_f = std::min(ask - t_r, cap_f);
    wheel = {t_f / 2, t_f / 2, t_r / 2, t_r / 2};
    // ...then the yaw moment on the axles that can (each hub axle)
    const double mz = yaw_moment(in, 0, out);
    out.yaw_moment = mz;
    const bool front_axle = c.hub[0] && c.hub[1], rear_axle = c.hub[2] && c.hub[3];
    const int axles = int(front_axle) + int(rear_axle);
    if (axles > 0) {
      if (front_axle) {
        const double dt = mz / axles * c.tire_radius / c.track_front;
        wheel[0] -= dt;
        wheel[1] += dt;
      }
      if (rear_axle) {
        const double dt = mz / axles * c.tire_radius / c.track_rear;
        wheel[2] -= dt;
        wheel[3] += dt;
      }
    }
  }

  for (size_t w = 0; w < 4; ++w) {
    if (!c.hub[w]) {
      out.motor_nm[w] = 0;
      continue;
    }
    // qp: its torques are within the caps already; yaw: held to them here
    const double t = mode_ == Mode::kQp ? wheel[w] : std::clamp(wheel[w], -cap[w], cap[w]);
    const double gear = t >= 0 ? c.hub_gear_eff : 1 / c.hub_gear_eff;
    out.motor_nm[w] = t / (c.hub_ratio * gear) * (mode_ == Mode::kYaw ? k_[w] : 1.0);
  }
  return out;
}

// kmslap's _qp, for the hub motors alone (its fifth variable, the central motor's, held at 0)
std::array<double, 4> TorqueVectoring::qp(const Inputs& in, const std::array<double, 4>& cap, double ask,
                                          Outputs& out) {
  const TorqueCar& c = car_;
  const double r = c.tire_radius;
  models::WheelLoadParams lp;
  lp.mass = c.mass;
  lp.cg_height = c.cg_height;
  lp.wheelbase = c.wheelbase;
  lp.front_weight = c.front_weight;
  lp.track_front = c.track_front;
  lp.track_rear = c.track_rear;
  lp.roll_stiffness_front = c.roll_stiffness_front;
  lp.rho = c.rho;
  lp.cla = c.cla;
  lp.aero_front = c.aero_front;
  const std::array<double, 4> fz = models::estimate_wheel_loads(lp, in.vx, in.ax, in.ay);

  std::array<double, 4> kappa_opt{}, rck{}, grip{};
  double grip_sum = 0;
  for (size_t i = 0; i < 4; ++i) {
    const double load = std::max(fz[i], 50.0);
    kappa_opt[i] = interp(load, c.tire_fz, c.tire_kappa_peak);
    rck[i] = r * interp(load, c.tire_fz, c.tire_c_kappa);
    grip[i] = t_.mu_frac * interp(load, c.tire_fz, c.tire_mu_peak) * load * r;
    grip_sum += grip[i];
  }
  // The yaw rate target, capped at the lateral acceleration the tyres give here
  const double mz_des = yaw_moment(in, t_.ay_margin * grip_sum / r / (t_.mu_frac * c.mass), out);
  out.yaw_moment = mz_des;

  // Slip against at least launch_speed: near standstill, a slip speed (m/s) over that
  const double speed = std::abs(in.vx);
  std::array<double, 4> kappa{}, beta{};
  for (size_t i = 0; i < 4; ++i) {
    kappa[i] = kappa_[i] * std::max(speed, 1.0) / std::max(speed, t_.launch_speed);
    // The slip term, on near the peak: from 0.01 under the target to 0.02 over
    const double on = std::clamp((kappa[i] - (std::abs(kappa_opt[i]) - 0.01)) / 0.03, 0.0, 1.0);
    beta[i] = t_.qp_slip_weight * on / 0.01;
  }

  const double hf = c.track_front / 2 / r, hr = c.track_rear / 2 / r;
  const std::array<double, 4> z{-hf, hf, -hr, hr};  // yaw moment per N m at each wheel
  const auto [w_a, w_z, w_s, w_d] = t_.qp_weights;
  const double a_n = std::max(std::abs(ask), 50.0), z_n = 500.0;
  const double a2 = a_n * a_n, z2 = z_n * z_n;

  double driven_grip = 0;
  for (size_t i = 0; i < 4; ++i) {
    driven_grip += c.hub[i] ? grip[i] : 0.0;
  }
  std::array<double, 4> share{};
  for (size_t i = 0; i < 4; ++i) {
    share[i] = (c.hub[i] ? grip[i] : 0.0) / std::max(driven_grip, 1e-9);
  }

  small_qp::Problem p;
  p.n = 4;
  for (size_t i = 0; i < 4; ++i) {
    for (size_t j = 0; j < 4; ++j) {
      p.h[i][j] = 2 * (w_a / a2 + w_z / z2 * z[i] * z[j]);
    }
    p.g[i] = 2 * (-w_a * ask / a2 - w_z * mz_des / z2 * z[i]);
  }
  for (size_t i = 0; i < 4; ++i) {
    const double q = w_s / a2 + beta[i] / (rck[i] * rck[i]);
    p.h[i][i] += 2 * q;
    p.g[i] += 2 * (-w_s / a2 * t_prev_[i] + beta[i] * (kappa[i] - kappa_opt[i] - t_prev_[i] / rck[i]) / rck[i]);
    // wheel torque - its share of the total
    std::array<double, 4> d{};
    for (size_t j = 0; j < 4; ++j) {
      d[j] = (j == i ? 1.0 : 0.0) - share[i];
    }
    for (size_t a = 0; a < 4; ++a) {
      for (size_t b = 0; b < 4; ++b) {
        p.h[a][b] += 2 * w_d / a2 * d[a] * d[b];
      }
    }
  }
  for (size_t i = 0; i < 4; ++i) {
    p.h[i][i] += 1e-6 * w_s / a2;
  }

  // Bounds: each motor's limits and each wheel's grip; while driving and turning, a little regen inside
  const bool turning = std::abs(mz_des) > 50.0 && in.vx > 2.0;
  for (size_t i = 0; i < 4; ++i) {
    if (!c.hub[i]) {
      p.lb[i] = p.ub[i] = 0;
      continue;
    }
    const double inside = turning ? std::min(t_.inside_regen * c.hub_ratio * c.hub_gear_eff, cap[i]) : 0.0;
    p.lb[i] = std::max(-inside, -grip[i]);
    p.ub[i] = std::min(cap[i], grip[i]);
  }
  // Rows: the driver's torque, the electrical power, the yaw moment between 0 and what was asked
  p.rows = 3;
  for (size_t i = 0; i < 4; ++i) {
    p.a[0][i] = 1;
    p.a[2][i] = z[i];
    if (c.hub[i]) {
      const double rpm = rpm_of(in.omega[i], c.hub_ratio);
      const double guess = std::min(std::abs(share[i] * ask), cap[i]) / c.hub_ratio;  // at the split's torque
      const double eta = c.motor.efficiency(rpm, std::max(guess, 1.0));
      p.a[1][i] = in.omega[i] / (eta * c.hub_gear_eff);
    }
  }
  p.lo[0] = 0;
  p.hi[0] = ask;
  p.lo[1] = -small_qp::kInf;
  p.hi[1] = c.power_limit;
  p.lo[2] = std::min(mz_des, 0.0) - 20.0;
  p.hi[2] = std::max(mz_des, 0.0) + 20.0;

  // From no torque, which every bound and row allows
  const small_qp::Result s = small_qp::solve(p, {});
  out.qp_iterations = s.iterations;
  out.qp_optimal = s.optimal;
  std::array<double, 4> x{};
  for (size_t i = 0; i < 4; ++i) {
    x[i] = s.feasible ? s.x[i] : 0.0;
  }
  t_prev_ = x;
  return x;
}

std::array<double, 4> limit_for_vcu(const TorqueCar& car, const std::array<double, 4>& motor_nm,
                                    const std::array<double, 4>& omega, double ask) {
  std::array<double, 4> out{};
  double total = 0;
  const double to_wheel = car.hub_ratio * car.hub_gear_eff;
  for (size_t w = 0; w < 4; ++w) {
    if (!car.hub[w]) {
      continue;
    }
    const double cap = std::min(car.wheel_cap(int(w), omega[w]) / to_wheel, kFrameMaxNm);
    const double m = motor_nm[w];
    out[w] = !(m > 0) ? 0.0 : std::min(m, cap);
    total += out[w] * to_wheel;
  }
  const double most = std::isfinite(ask) ? std::max(ask, 0.0) : 0.0;
  if (total > most) {
    const double scale = total > 0 ? most / total : 0.0;
    for (double& m : out) {
      m *= scale;
    }
  }
  return out;
}

}  // namespace ksu_daq::control
