#include "ksu_daq/sim/cone_sensor.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ksu_daq::sim {

namespace {

constexpr double kDegToRad = std::numbers::pi / 180;

}  // namespace

double RangeRamp::at(double range, double range_max) const {
  const double f = std::clamp(range / range_max, 0.0, 1.0);
  return near + (far - near) * f * f;
}

ConeColour colour_of(const Cone& cone) {
  if (cone.color == "blue") return ConeColour::kBlue;
  if (cone.color == "yellow") return ConeColour::kYellow;
  if (cone.color == "orange") return ConeColour::kOrange;
  if (cone.color == "orange_large") return ConeColour::kOrangeLarge;
  if (cone.role == "start chute") return ConeColour::kOrange;
  return cone.side == "right" ? ConeColour::kYellow : ConeColour::kBlue;
}

std::optional<std::vector<ConeSensorConfig>> load_cone_sensors(const std::string& path, std::string& error) {
  toml::table root;
  try {
    root = toml::parse_file(path);
  } catch (const toml::parse_error& e) {
    error = path + ": " + std::string(e.description()) + " (line " + std::to_string(e.source().begin.line) + ")";
    return std::nullopt;
  }
  std::vector<ConeSensorConfig> sensors;
  for (const auto& [key, node] : root) {
    const toml::table* t = node.as_table();
    if (t == nullptr) {
      continue;
    }
    ConeSensorConfig c;
    c.name = std::string(key.str());
    bool ok = true;
    const auto number = [&](const char* name) -> double {
      const auto v = (*t)[name].value<double>();
      if (!v) {
        error = path + ": [" + c.name + "] needs a number, " + name;
        ok = false;
        return 0;
      }
      return *v;
    };
    c.enabled = (*t)["enabled"].value_or(true);
    c.rate_hz = number("rate_hz");
    c.mount_x = number("mount_x");
    c.mount_y = number("mount_y");
    c.mount_yaw_deg = number("mount_yaw_deg");
    c.fov_h_deg = number("fov_h_deg");
    c.range_min_m = number("range_min_m");
    c.range_max_m = number("range_max_m");
    c.range_sigma_m = number("range_sigma_m");
    c.range_sigma_per_m = number("range_sigma_per_m");
    c.bearing_sigma_deg = number("bearing_sigma_deg");
    c.miss = {number("miss_near"), number("miss_far")};
    c.colour_confusion = {number("colour_confusion_near"), number("colour_confusion_far")};
    c.strays_per_scan = number("strays_per_scan");
    if (!ok) {
      return std::nullopt;
    }
    const auto probability = [](const RangeRamp& r) { return r.near >= 0 && r.near <= 1 && r.far >= 0 && r.far <= 1; };
    if (c.rate_hz <= 0 || c.fov_h_deg <= 0 || c.fov_h_deg > 360 || c.range_min_m < 0 || c.range_max_m <= c.range_min_m ||
        c.range_sigma_m < 0 || c.range_sigma_per_m < 0 || c.bearing_sigma_deg < 0 || c.strays_per_scan < 0 ||
        !probability(c.miss) || !probability(c.colour_confusion)) {
      error = path + ": [" + c.name + "]: a number out of its sense";
      return std::nullopt;
    }
    sensors.push_back(std::move(c));
  }
  return sensors;
}

ConeSensor::ConeSensor(ConeSensorConfig config, uint64_t seed) : config_(std::move(config)), rng_(seed) {}

bool ConeSensor::due(int64_t now_ns) {
  const int64_t period = int64_t(1e9 / config_.rate_hz);
  if (started_ && now_ns < next_ns_) {
    return false;
  }
  // Behind by more than a period (a stall): scan once, not for every one missed
  next_ns_ = started_ && now_ns - next_ns_ < period ? next_ns_ + period : now_ns + period;
  started_ = true;
  return true;
}

std::vector<ConeDetection> ConeSensor::scan(const std::vector<Cone>& cones, const CarPose& pose) {
  const ConeSensorConfig& c = config_;
  std::uniform_real_distribution<double> uniform(0, 1);
  std::normal_distribution<double> normal(0, 1);
  const double yaw = c.mount_yaw_deg * kDegToRad;
  const double half_fov = c.fov_h_deg * kDegToRad / 2;
  const double bearing_sigma = c.bearing_sigma_deg * kDegToRad;
  const double cos_psi = std::cos(pose.psi), sin_psi = std::sin(pose.psi);

  // A sensed point (range, bearing in the sensor's frame) in the car's
  const auto to_car = [&](double range, double bearing) {
    const double a = yaw + bearing;
    return std::pair{c.mount_x + range * std::cos(a), c.mount_y + range * std::sin(a)};
  };

  std::vector<ConeDetection> out;
  for (const Cone& cone : cones) {
    // The cone in the car's frame, then the sensor's
    const double dx = cone.x - pose.x, dy = cone.y - pose.y;
    const double cx = cos_psi * dx + sin_psi * dy, cy = -sin_psi * dx + cos_psi * dy;
    const double sx = cx - c.mount_x, sy = cy - c.mount_y;
    const double range = std::hypot(sx, sy);
    if (range < c.range_min_m || range > c.range_max_m) {
      continue;
    }
    const double bearing = std::remainder(std::atan2(sy, sx) - yaw, 2 * std::numbers::pi);
    if (std::abs(bearing) > half_fov) {
      continue;
    }
    const double p_miss = c.miss.at(range, c.range_max_m);
    if (uniform(rng_) < p_miss) {
      continue;
    }
    const double measured_range =
      std::max(0.0, range + normal(rng_) * (c.range_sigma_m + c.range_sigma_per_m * range));
    const double measured_bearing = bearing + normal(rng_) * bearing_sigma;
    const auto [x, y] = to_car(measured_range, measured_bearing);
    ConeColour colour = colour_of(cone);
    if (colour != ConeColour::kOrangeLarge && uniform(rng_) < c.colour_confusion.at(range, c.range_max_m)) {
      colour = colour == ConeColour::kBlue ? ConeColour::kYellow
               : colour == ConeColour::kYellow ? ConeColour::kBlue
                                                : ConeColour::kYellow;
    }
    out.push_back({x, y, colour, float(1 - p_miss)});
  }

  // Detections of nothing: Poisson in number, uniform in area over the view
  const int strays = std::poisson_distribution<int>(c.strays_per_scan)(rng_);
  for (int i = 0; i < strays; ++i) {
    const double r = std::sqrt(c.range_min_m * c.range_min_m +
                               uniform(rng_) * (c.range_max_m * c.range_max_m - c.range_min_m * c.range_min_m));
    const auto [x, y] = to_car(r, (uniform(rng_) * 2 - 1) * half_fov);
    constexpr ConeColour kColours[] = {ConeColour::kBlue, ConeColour::kYellow, ConeColour::kOrange};
    out.push_back({x, y, kColours[std::min(int(uniform(rng_) * 3), 2)], float(0.2 + 0.3 * uniform(rng_))});
  }
  return out;
}

}  // namespace ksu_daq::sim
