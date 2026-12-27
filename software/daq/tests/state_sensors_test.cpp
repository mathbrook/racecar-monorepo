// The state sensors' noise (ksu_daq/sim/state_sensors.hpp): exact with no numbers, the bias and
// the noise as statistics, repeatable from a seed, and the config file.
#include "ksu_daq/sim/state_sensors.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using ksu_daq::sim::StateSensorConfig;
using ksu_daq::sim::StateSensorNoise;
using ksu_daq::sim::VectorNavReading;

namespace {

VectorNavReading truth() {
  VectorNavReading t;
  t.lat_deg = 41.1;
  t.lon_deg = -81.3;
  t.v_north = 10;
  t.v_east = -3;
  t.yaw_deg = 120;
  t.wz = 0.5;
  t.accel_x = 1;
  t.accel_y = -2;
  return t;
}

}  // namespace

TEST(StateSensors, NothingAddedWithNoNumbers) {
  StateSensorNoise noise(StateSensorConfig{}, 1);
  const auto r = noise.vectornav(truth());
  EXPECT_EQ(r.lat_deg, 41.1);
  EXPECT_EQ(r.v_east, -3);
  EXPECT_EQ(r.wz, 0.5);
  EXPECT_EQ(noise.wheel_rpm(300), 300);
}

TEST(StateSensors, BiasAndNoiseAsStatistics) {
  StateSensorConfig c;
  c.gyro_sigma_radps = 0.01;
  c.gyro_bias_radps = 0.02;
  c.yaw_bias_deg = 1;
  c.position_bias_north_m = 2;
  c.wheel_sigma_rpm = 5;
  StateSensorNoise noise(c, 7);
  const int n = 20000;
  double gyro = 0, gyro2 = 0, yaw = 0, lat = 0, rpm = 0, rpm2 = 0;
  for (int i = 0; i < n; ++i) {
    const auto r = noise.vectornav(truth());
    gyro += r.wz - 0.5;
    gyro2 += (r.wz - 0.52) * (r.wz - 0.52);
    yaw += r.yaw_deg - 120;
    lat += r.lat_deg - 41.1;
    const double w = noise.wheel_rpm(300) - 300;
    rpm += w;
    rpm2 += w * w;
  }
  EXPECT_NEAR(gyro / n, 0.02, 0.0005);
  EXPECT_NEAR(std::sqrt(gyro2 / n), 0.01, 0.0005);
  EXPECT_NEAR(yaw / n, 1, 1e-9);
  // 2 m north, as degrees of latitude
  EXPECT_NEAR(lat / n * 6'371'008.8 * std::numbers::pi / 180, 2, 1e-6);
  EXPECT_NEAR(rpm / n, 0, 0.2);
  EXPECT_NEAR(std::sqrt(rpm2 / n), 5, 0.2);
}

TEST(StateSensors, TheSameFromTheSameSeed) {
  StateSensorConfig c;
  c.velocity_sigma_mps = 0.1;
  StateSensorNoise a(c, 3), b(c, 3), other(c, 4);
  const double first = a.vectornav(truth()).v_north;
  EXPECT_EQ(first, b.vectornav(truth()).v_north);
  EXPECT_NE(first, other.vectornav(truth()).v_north);
}

TEST(StateSensors, TheShippedFileLoads) {
  std::string error;
  const auto c = ksu_daq::sim::load_state_sensors(std::string(KSU_DAQ_DATA) + "/sensors/state_sensors.toml", error);
  ASSERT_TRUE(c) << error;
  EXPECT_GT(c->gyro_bias_radps, 0);
  EXPECT_GT(c->wheel_sigma_rpm, 0);
}

TEST(StateSensors, ABadFileSaysWhy) {
  std::string error;
  EXPECT_FALSE(ksu_daq::sim::load_state_sensors("/nonexistent.toml", error));
  EXPECT_FALSE(error.empty());
}
