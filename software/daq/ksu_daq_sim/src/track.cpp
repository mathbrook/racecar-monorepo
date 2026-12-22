#include "ksu_daq/sim/track.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <fstream>
#include <numbers>
#include <tuple>

namespace ksu_daq::sim {

std::optional<Track> Track::load(const std::string& path, std::string& error) {
  try {
    std::ifstream in(path);
    if (!in) {
      error = path + ": can't read it";
      return std::nullopt;
    }
    const auto j = nlohmann::json::parse(in);
    Track t;
    t.name = j.value("name", "");
    const auto& c = j.at("centerline");
    t.x = c.at("x").get<std::vector<double>>();
    t.y = c.at("y").get<std::vector<double>>();
    t.heading = c.value("heading", std::vector<double>{});
    t.s = c.value("s", std::vector<double>{});
    t.w_left = j.value("w_left", std::vector<double>{});
    t.w_right = j.value("w_right", std::vector<double>{});
    t.kind = j.value("kind", "");
    for (const auto& line : j.value("lines", nlohmann::json::array())) {
      t.lines.push_back({line.value("name", ""), line.at("s").get<std::vector<double>>()});
    }
    t.s_finish = j.value("s_finish", -1.0);
    t.stop_within = j.value("stop_within_m", 0.0);
    t.s_ebs = j.value("s_ebs_m", -1.0);
    t.ebs_speed = j.value("ebs_speed_ms", 0.0);
    for (const auto& [key, xs, ys] : {std::tuple{"left_edge", &t.left_x, &t.left_y}, std::tuple{"right_edge", &t.right_x, &t.right_y}}) {
      if (j.contains(key)) {
        *xs = j.at(key).at("x").get<std::vector<double>>();
        *ys = j.at(key).at("y").get<std::vector<double>>();
      }
    }
    t.closed = j.value("closed", true);
    for (const auto& cone : j.value("cones", nlohmann::json::array())) {
      t.cones.push_back({cone.at("x").get<double>(), cone.at("y").get<double>(), cone.value("side", ""),
                         cone.value("role", ""), cone.value("color", "")});
    }
    t.cone_radius = j.value("cone_radius_m", 0.15);
    const auto origin = j.at("origin_lon_lat").get<std::vector<double>>();
    t.origin_lon = origin.at(0);
    t.origin_lat = origin.at(1);
    return t;
  } catch (const std::exception& e) {
    error = path + ": " + e.what();
    return std::nullopt;
  }
}

void Track::to_lat_lon(double x_m, double y_m, double& lat, double& lon) const {
  constexpr double kEarthRadius = 6'371'008.8;  // kmslap/events/track.py
  constexpr double kDeg = 180.0 / std::numbers::pi;
  lat = origin_lat + y_m / kEarthRadius * kDeg;
  lon = origin_lon + x_m / (kEarthRadius * std::cos(origin_lat / kDeg)) * kDeg;
}

}  // namespace ksu_daq::sim

namespace ksu_daq::sim {

std::vector<size_t> Track::cones_touching(double x, double y, double psi, double half_length,
                                          double half_width) const {
  std::vector<size_t> out;
  const double c = std::cos(psi), s = std::sin(psi);
  for (size_t i = 0; i < cones.size(); ++i) {
    // Every cone that marks the course counts, a DV track's lane and timing cones too (their
    // penalties include the gates' cones); not ac18's start chute, which isn't on the lap, nor
    // a spare (DD.1.2.1), which isn't the course
    if (cones[i].role == "start chute" || cones[i].role == "spare") {
      continue;
    }
    // The cone in the car's frame, and its distance from the footprint
    const double dx = cones[i].x - x, dy = cones[i].y - y;
    const double along = std::abs(c * dx + s * dy) - half_length;
    const double across = std::abs(-s * dx + c * dy) - half_width;
    if (std::hypot(std::max(along, 0.0), std::max(across, 0.0)) < cone_radius) {
      out.push_back(i);
    }
  }
  return out;
}

}  // namespace ksu_daq::sim
