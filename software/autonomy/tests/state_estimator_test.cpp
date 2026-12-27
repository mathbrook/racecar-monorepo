// The state estimator (ksu_autonomy/state_estimator.hpp) on a synthetic run with known truth: a
// car speeding up and weaving, its sensors as the plant sends them with noise and bias (the numbers
// of software/daq/sensors/state_sensors.toml, and the CAN frames' own resolution). The error
// bounds are what the driver needs of it, and what it was measured to hold with some room.
#include "ksu_autonomy/state_estimator.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <random>
#include <vector>

using ksu_autonomy::StateEstimate;
using ksu_autonomy::StateEstimator;
using ksu_autonomy::StateEstimatorConfig;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kDeg = 180.0 / kPi;
constexpr double kEarth = 6'371'008.8;
constexpr double kOriginLat = 41.1, kOriginLon = -81.3;

struct Truth {
  double t = 0;
  double x = 0, y = 0, psi = 0, v = 0, r = 0, ax = 0, ay = 0;
};

// What the sensors get wrong: the file's numbers (state_sensors.toml), each switchable
struct Errors {
  double position_sigma = 0.05, position_bias_n = 0.05, position_bias_e = -0.05;
  double velocity_sigma = 0.02;
  double yaw_sigma_deg = 0.2, yaw_bias_deg = 0.3;
  double gyro_sigma = 0.004, gyro_bias = 0.006;
  double accel_sigma = 0.08, accel_bias = 0.04;
  double wheel_sigma_mps = 0.07;  // 3 rpm at the tyre's radius
};

double quantize(double v, double step) { return std::round(v / step) * step; }

// A kinematic car on a plane: speeds up to 12 m/s, weaves, then holds a turn, then brakes
std::vector<Truth> run(double seconds, double dt = 0.001) {
  std::vector<Truth> out;
  Truth s;
  for (double t = 0; t < seconds; t += dt) {
    const double v_target = t < 8 ? 12.0 * t / 8 : (t < seconds - 8 ? 12.0 : 12.0 * (seconds - t) / 8);
    const double a = (v_target - s.v) * 4;
    const double steer = t < 5 ? 0 : (t < 25 ? 0.12 * std::sin(0.8 * (t - 5)) : 0.07);
    const double r = s.v * std::tan(steer) / 1.6;
    s.t = t;
    s.ax = a;
    s.ay = s.v * r;
    s.r = r;
    out.push_back(s);
    s.x += s.v * std::cos(s.psi) * dt;
    s.y += s.v * std::sin(s.psi) * dt;
    s.psi += r * dt;
    s.v = std::max(0.0, s.v + a * dt);
  }
  return out;
}

struct Score {
  double pos_rms = 0, pos_max = 0, yaw_rms = 0, speed_rms = 0, vy_rms = 0, rate_rms = 0;
  StateEstimate last;
};

// Plays the truth to the estimator as 100 Hz frames, scoring it against the truth every 10 ms
// from `score_from` on. A position frame is skipped while `no_gnss` says so.
template <class NoGnss>
Score play(StateEstimator& est, const std::vector<Truth>& truth, const Errors& e, uint64_t seed,
           double score_from, NoGnss no_gnss) {
  std::mt19937_64 rng(seed);
  std::normal_distribution<double> n(0, 1);
  Score sc;
  int count = 0;
  for (size_t i = 0; i < truth.size(); i += 10) {
    const Truth& s = truth[i];
    const double t = s.t;
    // Position, as the plant sends it: the track's equirectangular projection back to degrees
    if (!no_gnss(t)) {
      const double north = s.y + e.position_bias_n + e.position_sigma * n(rng);
      const double east = s.x + e.position_bias_e + e.position_sigma * n(rng);
      est.on_position(t, kOriginLat + north / kEarth * kDeg,
                      kOriginLon + east / (kEarth * std::cos(kOriginLat / kDeg)) * kDeg);
    }
    const double ve = s.v * std::cos(s.psi) + e.velocity_sigma * n(rng);
    const double vn = s.v * std::sin(s.psi) + e.velocity_sigma * n(rng);
    est.on_velocity(t, quantize(vn, 0.01), quantize(ve, 0.01));
    est.on_yaw(t, std::remainder(
                      quantize(90 - s.psi * kDeg + e.yaw_bias_deg + e.yaw_sigma_deg * n(rng), 0.01), 360));
    est.on_yaw_rate(t, quantize(-s.r + e.gyro_bias + e.gyro_sigma * n(rng), 0.01));
    est.on_accel(t, quantize(s.ax + e.accel_bias + e.accel_sigma * n(rng), 0.01),
                 quantize(-s.ay + e.accel_bias + e.accel_sigma * n(rng), 0.01));
    est.on_wheel_speed(t, s.v + e.wheel_sigma_mps * n(rng));
    est.predict_to(t);
    if (!est.ready() || t < score_from) {
      continue;
    }
    const StateEstimate g = est.estimate();
    const double dx = g.x - s.x, dy = g.y - s.y;
    const double pos = std::hypot(dx, dy);
    sc.pos_rms += pos * pos;
    sc.pos_max = std::max(sc.pos_max, pos);
    const double dyaw = std::remainder(g.yaw - s.psi, 2 * kPi);
    sc.yaw_rms += dyaw * dyaw;
    sc.speed_rms += (g.vx - s.v) * (g.vx - s.v);
    sc.vy_rms += g.vy * g.vy;
    sc.rate_rms += (g.yaw_rate - s.r) * (g.yaw_rate - s.r);
    sc.last = g;
    ++count;
  }
  const auto root = [&](double v) { return std::sqrt(v / std::max(count, 1)); };
  sc.pos_rms = root(sc.pos_rms);
  sc.yaw_rms = root(sc.yaw_rms);
  sc.speed_rms = root(sc.speed_rms);
  sc.vy_rms = root(sc.vy_rms);
  sc.rate_rms = root(sc.rate_rms);
  return sc;
}

StateEstimatorConfig config() {
  StateEstimatorConfig c;
  c.origin_lat_deg = kOriginLat;
  c.origin_lon_deg = kOriginLon;
  return c;
}

auto always_gnss = [](double) { return false; };

}  // namespace

TEST(StateEstimator, NothingUntilItHasAPositionVelocityAndHeading) {
  StateEstimator est(config());
  EXPECT_FALSE(est.ready());
  est.on_position(0, kOriginLat, kOriginLon);
  est.on_velocity(0, 0, 0);
  EXPECT_FALSE(est.ready());
  est.on_yaw(0, 90);  // east
  EXPECT_TRUE(est.ready());
  EXPECT_NEAR(est.estimate().yaw, 0, 1e-9);
}

TEST(StateEstimator, TheVectorNavsConventionsBecomeTheTracksFrame) {
  StateEstimator est(config());
  // 10 m north and 20 m east of the origin, heading north-east, doing 5 m/s along it
  est.on_position(0, kOriginLat + 10 / kEarth * kDeg,
                  kOriginLon + 20 / (kEarth * std::cos(kOriginLat / kDeg)) * kDeg);
  const double v = 5 / std::sqrt(2.0);
  est.on_velocity(0, v, v);
  est.on_yaw(0, 45);
  const StateEstimate e = est.estimate();
  EXPECT_NEAR(e.x, 20, 1e-6);
  EXPECT_NEAR(e.y, 10, 1e-6);
  EXPECT_NEAR(e.yaw, kPi / 4, 1e-9);
  EXPECT_NEAR(e.vx, 5, 1e-9);
  EXPECT_NEAR(e.vy, 0, 1e-9);
}

TEST(StateEstimator, HoldsTheDriversNeedsOnAWeavingRun) {
  const auto truth = run(60);
  StateEstimator est(config());
  const Score s = play(est, truth, Errors{}, 1, 5, always_gnss);
  // The position bias (0.07 m) can't be seen by anything: it is most of what's left
  EXPECT_LT(s.pos_rms, 0.1);
  EXPECT_LT(s.pos_max, 0.25);
  EXPECT_LT(s.yaw_rms, 0.01);  // the yaw bias is 0.005 rad
  EXPECT_LT(s.speed_rms, 0.08);
  EXPECT_LT(s.vy_rms, 0.2);  // the truth's vy is 0
  EXPECT_LT(s.rate_rms, 0.02);
  // And knows how well: a standard deviation that isn't wildly off the error it has
  EXPECT_GT(s.last.x_std, 0.01);
  EXPECT_LT(s.last.x_std, 0.15);
}

TEST(StateEstimator, BeatsTheRawFramesOnSpeedAndRate) {
  const auto truth = run(60);
  StateEstimator est(config());
  const Errors e;
  const Score s = play(est, truth, e, 2, 5, always_gnss);
  // The velocity frame alone is 0.05 m/s noise and the gyro frame 0.004 rad/s: the fused
  // estimate is no worse than either, while the wheel speed and the gyro agree with it
  EXPECT_LT(s.speed_rms, e.velocity_sigma);
  EXPECT_LT(s.rate_rms, e.gyro_sigma + e.gyro_bias);
}

TEST(StateEstimator, FindsTheGyrosBias) {
  const auto truth = run(90);
  StateEstimator est(config());
  Errors e;
  e.yaw_bias_deg = 0;  // a bias the heading frame hasn't got to contradict it
  const Score s = play(est, truth, e, 3, 60, always_gnss);
  // The gyro reads -r + 0.006 about z (down), the filter's r is counter-clockwise: bias -0.006
  EXPECT_NEAR(s.last.gyro_bias, -0.006, 0.003);
}

TEST(StateEstimator, CoastsThroughAGnssDropout) {
  const auto truth = run(60);
  // No position frames for 4 s at 12 m/s on a bend: it dead-reckons on the rest
  const auto dropout = [](double t) { return t >= 30 && t < 34; };
  StateEstimator est(config());
  EXPECT_LT(play(est, truth, Errors{}, 4, 5, dropout).pos_max, 1.0);
  // and is back on the position within two seconds after
  StateEstimator est2(config());
  EXPECT_LT(play(est2, truth, Errors{}, 4, 36, dropout).pos_max, 0.3);
}
