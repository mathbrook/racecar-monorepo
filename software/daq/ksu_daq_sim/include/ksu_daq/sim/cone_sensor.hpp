#pragma once

// A cone sensor, as perception would report it (sim/AUTONOMY.md, step 3): a filter over the
// track's cone list, not a renderer. What it keeps of the truth is only what a detector would
// give: the cones in its field of view and range, with a colour that is sometimes wrong, a
// position in the car's frame that is noisier with range, some cones missed (more at range),
// and some that aren't there. Nothing of the truth rides along: no side, no role, no index.
//
// The numbers are a config file's (software/daq/sensors/cone_sensors.toml), one table per
// sensor. Everything is random from the seed it's built with, so a run repeats.

#include "ksu_daq/sim/track.hpp"

#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace ksu_daq::sim {

enum class ConeColour { kBlue, kYellow, kOrange, kOrangeLarge };

// A probability that grows with range: `near` at the sensor, `far` at its range_max_m, between
// them with the square of the range
struct RangeRamp {
  double near = 0, far = 0;
  double at(double range, double range_max) const;
};

struct ConeSensorConfig {
  std::string name;  // its table in the file; the topic is perception/<name>/cones
  bool enabled = true;
  double rate_hz = 10;
  // Where it sits on the car, m forward and left of the car's origin, and where it points, deg
  // left of straight ahead
  double mount_x = 0, mount_y = 0, mount_yaw_deg = 0;
  // The horizontal field of view, centred on the boresight (360: all round), and the range
  // it reports within, m
  double fov_h_deg = 110;
  double range_min_m = 1, range_max_m = 15;
  // The position error, in the sensor's polar frame: a range error (sigma = range_sigma_m +
  // range_sigma_per_m x range) and a bearing error
  double range_sigma_m = 0.05, range_sigma_per_m = 0.01, bearing_sigma_deg = 0.3;
  RangeRamp miss;              // a cone in view not reported
  RangeRamp colour_confusion;  // blue and yellow swapped, orange taken for yellow
  double strays_per_scan = 0;  // false detections per scan (Poisson), uniform over the view
};

// What a scan reports about a cone: where, in the car's frame, its colour, how sure
struct ConeDetection {
  double x = 0, y = 0;  // m, in the car's frame (x forward, y left)
  ConeColour colour = ConeColour::kBlue;
  float confidence = 1;
};

// Reads every table of the file as a sensor. Fails, with `error`, if a number is out of its
// sense (a range of zero, a probability over 1).
std::optional<std::vector<ConeSensorConfig>> load_cone_sensors(const std::string& path, std::string& error);

// The car's pose in the track's frame: its origin, and its heading (rad, from x towards y)
struct CarPose {
  double x = 0, y = 0, psi = 0;
};

class ConeSensor {
 public:
  ConeSensor(ConeSensorConfig config, uint64_t seed);

  const ConeSensorConfig& config() const { return config_; }

  // One scan of `cones` from a car at `pose`, in the car's frame
  std::vector<ConeDetection> scan(const std::vector<Cone>& cones, const CarPose& pose);

  // Whether it's time for the next scan at `now_ns`; if so, moves on to the one after. The
  // first call is due.
  bool due(int64_t now_ns);

 private:
  ConeSensorConfig config_;
  std::mt19937_64 rng_;
  int64_t next_ns_ = 0;
  bool started_ = false;
};

// The colour a track's cone has: its DV colour, else blue on the left, yellow on the right and
// orange in the start chute
ConeColour colour_of(const Cone& cone);

}  // namespace ksu_daq::sim
