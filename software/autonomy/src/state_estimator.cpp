#include "ksu_autonomy/state_estimator.hpp"

#include <algorithm>
#include <cmath>
#include <kalman/ExtendedKalmanFilter.hpp>
#include <numbers>

namespace ksu_autonomy {

namespace {

constexpr double kEarthRadius = 6'371'008.8;  // as the track's projection (kmslap, Track::to_lat_lon)
constexpr double kDeg = 180.0 / std::numbers::pi;
constexpr double kMaxStep = 0.02;  // s: a longer gap is predicted in steps this long

// The filter's state: where the car is, which way it points, how it moves in its own frame,
// and the yaw rate gyro's bias
class State : public Kalman::Vector<double, 7> {
 public:
  KALMAN_VECTOR(State, double, 7)
  static constexpr size_t X = 0, Y = 1, PSI = 2, VX = 3, VY = 4, R = 5, BG = 6;
};

using Accel = Kalman::Vector<double, 2>;  // the accelerometer, the prediction's input: x forward, y left

// The car moving on a plane: its velocity in its own frame carries it, the accelerometer (which
// feels the car's turning as well as its speeding up) changes the velocity, and the yaw rate and
// the bias stay as they are, with noise
class System : public Kalman::LinearizedSystemModel<State, Accel, Kalman::StandardBase> {
 public:
  void set_dt(double dt) { dt_ = dt; }

  State f(const State& x, const Accel& u) const override {
    const double c = std::cos(x[State::PSI]), s = std::sin(x[State::PSI]);
    const double vx = x[State::VX], vy = x[State::VY], r = x[State::R];
    State out;
    out[State::X] = x[State::X] + (vx * c - vy * s) * dt_;
    out[State::Y] = x[State::Y] + (vx * s + vy * c) * dt_;
    out[State::PSI] = x[State::PSI] + r * dt_;
    out[State::VX] = vx + (u[0] + r * vy) * dt_;
    out[State::VY] = vy + (u[1] - r * vx) * dt_;
    out[State::R] = r;
    out[State::BG] = x[State::BG];
    return out;
  }

 protected:
  void updateJacobians(const State& x, const Accel&) override {
    const double c = std::cos(x[State::PSI]), s = std::sin(x[State::PSI]);
    const double vx = x[State::VX], vy = x[State::VY], r = x[State::R];
    F.setIdentity();
    F(State::X, State::PSI) = (-vx * s - vy * c) * dt_;
    F(State::X, State::VX) = c * dt_;
    F(State::X, State::VY) = -s * dt_;
    F(State::Y, State::PSI) = (vx * c - vy * s) * dt_;
    F(State::Y, State::VX) = s * dt_;
    F(State::Y, State::VY) = c * dt_;
    F(State::PSI, State::R) = dt_;
    F(State::VX, State::VY) = r * dt_;
    F(State::VX, State::R) = vy * dt_;
    F(State::VY, State::VX) = -r * dt_;
    F(State::VY, State::R) = -vx * dt_;
    W.setIdentity();
  }

 private:
  double dt_ = 0;
};

// One sensor: what it would read, given the state. The noise is set by the caller, per frame
template <int N>
class Sensor
    : public Kalman::LinearizedMeasurementModel<State, Kalman::Vector<double, N>, Kalman::StandardBase> {
 public:
  using Measurement = Kalman::Vector<double, N>;
};

class Position : public Sensor<2> {
 public:
  Measurement h(const State& x) const override {
    Measurement z;
    z << x[State::X], x[State::Y];
    return z;
  }

 protected:
  void updateJacobians(const State&) override {
    H.setZero();
    H(0, State::X) = 1;
    H(1, State::Y) = 1;
  }
};

// The velocity as the VectorNav gives it: east and north, so the body's velocity turned by its heading
class Velocity : public Sensor<2> {
 public:
  Measurement h(const State& x) const override {
    const double c = std::cos(x[State::PSI]), s = std::sin(x[State::PSI]);
    Measurement z;
    z << x[State::VX] * c - x[State::VY] * s, x[State::VX] * s + x[State::VY] * c;
    return z;
  }

 protected:
  void updateJacobians(const State& x) override {
    const double c = std::cos(x[State::PSI]), s = std::sin(x[State::PSI]);
    H.setZero();
    H(0, State::PSI) = -x[State::VX] * s - x[State::VY] * c;
    H(0, State::VX) = c;
    H(0, State::VY) = -s;
    H(1, State::PSI) = x[State::VX] * c - x[State::VY] * s;
    H(1, State::VX) = s;
    H(1, State::VY) = c;
  }
};

class Heading : public Sensor<1> {
 public:
  Measurement h(const State& x) const override {
    Measurement z;
    z << x[State::PSI];
    return z;
  }

 protected:
  void updateJacobians(const State&) override {
    H.setZero();
    H(0, State::PSI) = 1;
  }
};

// The gyro reads the yaw rate and its own bias
class Gyro : public Sensor<1> {
 public:
  Measurement h(const State& x) const override {
    Measurement z;
    z << x[State::R] + x[State::BG];
    return z;
  }

 protected:
  void updateJacobians(const State&) override {
    H.setZero();
    H(0, State::R) = 1;
    H(0, State::BG) = 1;
  }
};

// The wheels' speed is the car's speed forward
class WheelSpeed : public Sensor<1> {
 public:
  Measurement h(const State& x) const override {
    Measurement z;
    z << x[State::VX];
    return z;
  }

 protected:
  void updateJacobians(const State&) override {
    H.setZero();
    H(0, State::VX) = 1;
  }
};

double square(double x) { return x * x; }

}  // namespace

struct StateEstimator::Impl {
  explicit Impl(const StateEstimatorConfig& c) : config(c) {}

  StateEstimatorConfig config;
  Kalman::ExtendedKalmanFilter<State> filter;
  System system;
  Position position;
  Velocity velocity;
  Heading heading;
  Gyro gyro;
  WheelSpeed wheels;

  // The first position, velocity and heading seen, until the filter has all three to start from
  bool have_position = false, have_velocity = false, have_heading = false, running = false;
  double x0 = 0, y0 = 0, vn0 = 0, ve0 = 0, psi0 = 0;
  double t = 0;  // what the filter's state is as of
  double position_at = -1e9;
  Accel accel = Accel::Zero();  // the last accelerometer reading, x forward, y left

  double local_x(double lon_deg) const {
    return (lon_deg - config.origin_lon_deg) / kDeg * (kEarthRadius * std::cos(config.origin_lat_deg / kDeg));
  }
  double local_y(double lat_deg) const { return (lat_deg - config.origin_lat_deg) / kDeg * kEarthRadius; }

  void start(double now) {
    if (running || !(have_position && have_velocity && have_heading)) {
      return;
    }
    State s;
    const double c = std::cos(psi0), sn = std::sin(psi0);
    // The velocity turned from east and north into the car's frame
    s << x0, y0, psi0, ve0 * c + vn0 * sn, -ve0 * sn + vn0 * c, 0, 0;
    filter.init(s);
    Kalman::Covariance<State> p = Kalman::Covariance<State>::Zero();
    const double sp = config.position_std_m, sv = config.velocity_std_mps, sy = config.yaw_std_rad;
    p.diagonal() << square(sp), square(sp), square(sy), square(sv), square(sv), square(0.1), square(0.02);
    filter.setCovariance(p);
    t = now;
    running = true;
  }

  void predict_to(double now) {
    if (!running || now <= t) {
      return;
    }
    const auto& c = config;
    while (t < now) {
      const double dt = std::min(now - t, kMaxStep);
      system.set_dt(dt);
      // The noise of this step: the unmodelled acceleration, yaw acceleration and bias walk
      // become noise in the velocities, the yaw rate and the bias; the pose gets a little for
      // what the linearization leaves out
      Kalman::Covariance<State> q = Kalman::Covariance<State>::Zero();
      q.diagonal() << 1e-6 * dt, 1e-6 * dt, 1e-8 * dt, square(c.accel_noise_mps2) * dt,
          square(c.accel_noise_mps2) * dt, square(c.yaw_accel_noise_radps2) * dt,
          square(c.gyro_bias_walk_radps) * dt;
      system.setCovariance(q);
      filter.predict(system, accel);
      t += dt;
    }
  }

  // One frame's correction: the sensor's error is `sigma` in each of its numbers
  template <class Model, class Measurement>
  void update(Model& model, const Measurement& z, double sigma) {
    model.setCovariance(Kalman::Covariance<Measurement>::Identity() * square(sigma));
    filter.update(model, z);
  }
};

StateEstimator::StateEstimator(const StateEstimatorConfig& config) : impl_(std::make_unique<Impl>(config)) {}
StateEstimator::~StateEstimator() = default;
StateEstimator::StateEstimator(StateEstimator&&) noexcept = default;
StateEstimator& StateEstimator::operator=(StateEstimator&&) noexcept = default;

void StateEstimator::on_position(double t, double lat_deg, double lon_deg) {
  auto& s = *impl_;
  if (!s.running) {
    s.x0 = s.local_x(lon_deg);
    s.y0 = s.local_y(lat_deg);
    s.have_position = true;
    s.position_at = t;
    s.start(t);
    return;
  }
  s.predict_to(t);
  s.position_at = t;
  Position::Measurement z;
  z << s.local_x(lon_deg), s.local_y(lat_deg);
  s.update(s.position, z, s.config.position_std_m);
}

void StateEstimator::on_velocity(double t, double v_north, double v_east) {
  auto& s = *impl_;
  if (!s.running) {
    s.vn0 = v_north;
    s.ve0 = v_east;
    s.have_velocity = true;
    s.start(t);
    return;
  }
  s.predict_to(t);
  Velocity::Measurement z;
  z << v_east, v_north;
  s.update(s.velocity, z, s.config.velocity_std_mps);
}

void StateEstimator::on_yaw(double t, double yaw_deg) {
  auto& s = *impl_;
  const double psi = (90 - yaw_deg) / kDeg;
  if (!s.running) {
    s.psi0 = psi;
    s.have_heading = true;
    s.start(t);
    return;
  }
  s.predict_to(t);
  // The filter's heading is not wrapped: put the reading on the turn it is on
  const double now = s.filter.getState()[State::PSI];
  Heading::Measurement z;
  z << now + std::remainder(psi - now, 2 * std::numbers::pi);
  s.update(s.heading, z, s.config.yaw_std_rad);
}

void StateEstimator::on_yaw_rate(double t, double wz_radps) {
  auto& s = *impl_;
  if (!s.running) {
    return;
  }
  s.predict_to(t);
  Gyro::Measurement z;
  z << -wz_radps;
  s.update(s.gyro, z, s.config.yaw_rate_std_radps);
}

void StateEstimator::on_accel(double t, double ax, double ay_right) {
  auto& s = *impl_;
  s.predict_to(t);
  s.accel << ax, -ay_right;
}

void StateEstimator::on_wheel_speed(double t, double speed_mps) {
  auto& s = *impl_;
  if (!s.running) {
    return;
  }
  s.predict_to(t);
  WheelSpeed::Measurement z;
  z << speed_mps;
  s.update(s.wheels, z, s.config.wheel_speed_std_mps);
}

void StateEstimator::predict_to(double t) { impl_->predict_to(t); }

bool StateEstimator::ready() const { return impl_->running; }

double StateEstimator::position_age(double t) const { return t - impl_->position_at; }

StateEstimate StateEstimator::estimate() const {
  const auto& s = *impl_;
  StateEstimate e;
  if (!s.running) {
    return e;
  }
  const State& x = s.filter.getState();
  const auto& p = s.filter.getCovariance();
  e.x = x[State::X];
  e.y = x[State::Y];
  e.yaw = std::remainder(x[State::PSI], 2 * std::numbers::pi);
  e.vx = x[State::VX];
  e.vy = x[State::VY];
  e.yaw_rate = x[State::R];
  e.accel_x = s.accel[0];
  e.accel_y = s.accel[1];
  e.gyro_bias = x[State::BG];
  e.x_std = std::sqrt(p(State::X, State::X));
  e.y_std = std::sqrt(p(State::Y, State::Y));
  e.yaw_std = std::sqrt(p(State::PSI, State::PSI));
  e.vx_std = std::sqrt(p(State::VX, State::VX));
  e.vy_std = std::sqrt(p(State::VY, State::VY));
  e.yaw_rate_std = std::sqrt(p(State::R, State::R));
  return e;
}

}  // namespace ksu_autonomy
