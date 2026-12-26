#include "ksu_daq/sim/state_sensors.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ksu_daq::sim {

namespace {

constexpr double kEarthRadius = 6'371'008.8;  // as Track::to_lat_lon
constexpr double kDeg = 180.0 / std::numbers::pi;

}  // namespace

std::optional<StateSensorConfig> load_state_sensors(const std::string& path, std::string& error) {
  toml::table root;
  try {
    root = toml::parse_file(path);
  } catch (const toml::parse_error& e) {
    error = path + ": " + std::string(e.description()) + " (line " + std::to_string(e.source().begin.line) + ")";
    return std::nullopt;
  }
  StateSensorConfig c;
  bool ok = true;
  const auto number = [&](const char* table, const char* name) -> double {
    const auto v = root[table][name].value<double>();
    if (!v) {
      error = path + ": [" + table + "] needs a number, " + name;
      ok = false;
      return 0;
    }
    return *v;
  };
  c.position_sigma_m = number("vectornav", "position_sigma_m");
  c.velocity_sigma_mps = number("vectornav", "velocity_sigma_mps");
  c.yaw_sigma_deg = number("vectornav", "yaw_sigma_deg");
  c.yaw_bias_deg = number("vectornav", "yaw_bias_deg");
  c.gyro_sigma_radps = number("vectornav", "gyro_sigma_radps");
  c.gyro_bias_radps = number("vectornav", "gyro_bias_radps");
  c.accel_sigma_mps2 = number("vectornav", "accel_sigma_mps2");
  c.accel_bias_mps2 = number("vectornav", "accel_bias_mps2");
  c.wheel_sigma_rpm = number("wheel_speed", "sigma_rpm");
  if (!ok) {
    return std::nullopt;
  }
  const auto* bias = root["vectornav"]["position_bias_m"].as_array();
  if (bias == nullptr || bias->size() != 2 || !(*bias)[0].is_number() || !(*bias)[1].is_number()) {
    error = path + ": [vectornav] needs position_bias_m, [north, east]";
    return std::nullopt;
  }
  c.position_bias_north_m = (*bias)[0].value_or(0.0);
  c.position_bias_east_m = (*bias)[1].value_or(0.0);
  if (c.position_sigma_m < 0 || c.velocity_sigma_mps < 0 || c.yaw_sigma_deg < 0 || c.gyro_sigma_radps < 0 ||
      c.accel_sigma_mps2 < 0 || c.wheel_sigma_rpm < 0) {
    error = path + ": a sigma below zero";
    return std::nullopt;
  }
  return c;
}

VectorNavReading StateSensorNoise::vectornav(const VectorNavReading& truth) {
  const StateSensorConfig& c = config_;
  VectorNavReading r = truth;
  // The position's errors are metres, on the sphere
  const double north_m = c.position_bias_north_m + noise(c.position_sigma_m);
  const double east_m = c.position_bias_east_m + noise(c.position_sigma_m);
  r.lat_deg += north_m / kEarthRadius * kDeg;
  r.lon_deg += east_m / (kEarthRadius * std::cos(truth.lat_deg / kDeg)) * kDeg;
  r.v_north += noise(c.velocity_sigma_mps);
  r.v_east += noise(c.velocity_sigma_mps);
  r.yaw_deg = std::remainder(r.yaw_deg + c.yaw_bias_deg + noise(c.yaw_sigma_deg), 360);
  r.wz += c.gyro_bias_radps + noise(c.gyro_sigma_radps);
  r.accel_x += c.accel_bias_mps2 + noise(c.accel_sigma_mps2);
  r.accel_y += c.accel_bias_mps2 + noise(c.accel_sigma_mps2);
  return r;
}

double StateSensorNoise::wheel_rpm(double truth_rpm) {
  return std::max(0.0, truth_rpm + noise(config_.wheel_sigma_rpm));
}

}  // namespace ksu_daq::sim
