#pragma once

// What the car's state sensors get wrong (sim/AUTONOMY.md, step 3): the VectorNav's frames and
// the wheel speeds, with white noise on each and a constant bias on some, from a config file
// (software/daq/sensors/state_sensors.toml). The plant sends them exact unless it's asked for
// this, so the stack's estimator has something to estimate. Random from the seed it's built
// with, so a run repeats.

#include <cstdint>
#include <optional>
#include <random>
#include <string>

namespace ksu_daq::sim {

struct StateSensorConfig {
  // The VectorNav, as its frames carry it: north and east, heading clockwise from north, the
  // yaw rate about z (down) and the body accelerations
  double position_sigma_m = 0, position_bias_north_m = 0, position_bias_east_m = 0;
  double velocity_sigma_mps = 0;
  double yaw_sigma_deg = 0, yaw_bias_deg = 0;
  double gyro_sigma_radps = 0, gyro_bias_radps = 0;
  double accel_sigma_mps2 = 0, accel_bias_mps2 = 0;
  // Each wheel's speed
  double wheel_sigma_rpm = 0;
};

// Fails, with `error`, on a missing number or a negative sigma
std::optional<StateSensorConfig> load_state_sensors(const std::string& path, std::string& error);

// What one VectorNav send carries
struct VectorNavReading {
  double lat_deg = 0, lon_deg = 0;
  double v_north = 0, v_east = 0;
  double yaw_deg = 0;
  double wz = 0;  // rad/s about z (down)
  double accel_x = 0, accel_y = 0;
};

class StateSensorNoise {
 public:
  StateSensorNoise(StateSensorConfig config, uint64_t seed) : config_(config), rng_(seed) {}

  const StateSensorConfig& config() const { return config_; }

  // The reading as the sensor would report it
  VectorNavReading vectornav(const VectorNavReading& truth);
  // A wheel's speed as the sensor would report it, rpm
  double wheel_rpm(double truth_rpm);

 private:
  double noise(double sigma) { return sigma > 0 ? sigma * normal_(rng_) : 0.0; }

  StateSensorConfig config_;
  std::mt19937_64 rng_;
  std::normal_distribution<double> normal_{0, 1};
};

}  // namespace ksu_daq::sim
