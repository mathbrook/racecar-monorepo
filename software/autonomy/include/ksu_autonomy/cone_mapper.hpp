#pragma once

// The cone map (sim/AUTONOMY.md, step 3): the cones the sensors report, in the car's frame, put
// where the stack's own estimate says the car was, and merged into landmarks, one per cone.
//
// Each landmark is a position with its covariance, updated by a Kalman filter (the cone doesn't
// move, so there is no prediction) from each detection that is associated to it, and a vote for
// each colour, weighted by the detector's confidence. A detection is associated to the nearest
// landmark, in the Mahalanobis distance of its own and the landmark's uncertainty, inside a gate
// of that distance and of metres, one detection to a landmark per scan (two detections in one
// scan are two cones). What is left makes a tentative landmark; it becomes a cone of the map
// after a few scans see it, so a stray (a detection of nothing, once) never does and is dropped
// after a moment. A cone the sensors miss isn't forgotten: the track doesn't move.
//
// Each detection's uncertainty is the detector's, growing with range, and the estimate's own at
// that time (its position, and its heading times the range), so a poor estimate smears the cone
// less than it would pretend.

#include <array>
#include <cstdint>
#include <deque>
#include <vector>

namespace ksu_autonomy {

enum class Colour { kBlue = 0, kYellow = 1, kOrange = 2, kOrangeLarge = 3 };
constexpr int kColours = 4;

// What a detector says of a cone, in the car's frame (x forward, y left, m)
struct Detection {
  double x = 0, y = 0;
  Colour colour = Colour::kBlue;
  float confidence = 1;  // 0 to 1
};

// Where the car is, from the state estimate: the map's frame (x, y, yaw counter-clockwise from
// x), and how far to trust it (one standard deviation)
struct Pose {
  double x = 0, y = 0, yaw = 0;
  double x_std = 0, y_std = 0, yaw_std = 0;
};

struct MapperConfig {
  // What a detection's position is worth: sigma_m + sigma_per_m x range, one standard deviation.
  // Set to the worst of the sensors: the ZED's range error is the largest
  double sigma_m = 0.08, sigma_per_m = 0.025;
  // The least a detector's confidence can be for the mapper to use it. Detections of nothing
  // have a low one; this drops most before they cost a landmark
  double min_confidence = 0.5;
  // The gate: never farther than gate_m from a landmark, nor beyond gate_chi2 (2 degrees of
  // freedom: 11.8 is 99.7%)
  double gate_m = 0.8, gate_chi2 = 11.8;
  // Scans that must see a cone for it to be in the map, and how long a landmark that doesn't
  // get that many is kept, s
  int confirm_hits = 3;
  double tentative_s = 1.5;
  // A landmark's standard deviation never goes below this, m: the estimate's errors are
  // correlated from scan to scan, so averaging more of them doesn't make the cone more sure
  double floor_std_m = 0.04;
};

struct MapCone {
  double x = 0, y = 0;
  Colour colour = Colour::kBlue;
  double colour_share = 1;  // of the votes, the winner's
  int hits = 0;             // scans that saw it
  double std_m = 0;
};

class ConeMapper {
 public:
  explicit ConeMapper(MapperConfig config = {}) : config_(config) {}

  // One scan, at stamp_ns, from a car at `pose` (the estimate at that time)
  void update(uint64_t stamp_ns, const Pose& pose, const std::vector<Detection>& detections);

  // The cones seen often enough to be sure of
  std::vector<MapCone> cones() const;

  size_t tentative() const;
  size_t scans() const { return scans_; }

 private:
  struct Landmark {
    double x = 0, y = 0;
    double pxx = 0, pxy = 0, pyy = 0;  // the covariance
    std::array<double, kColours> votes{};
    int hits = 0;
    uint64_t first_ns = 0;
  };
  MapCone to_cone(const Landmark& l) const;

  MapperConfig config_;
  std::vector<Landmark> landmarks_;
  size_t scans_ = 0;
};

// The estimate over the last few seconds, for the pose a detection was made at (it comes a
// little after the scan, and the car is moving)
class PoseHistory {
 public:
  explicit PoseHistory(double keep_s = 3) : keep_ns_(uint64_t(keep_s * 1e9)) {}
  void add(uint64_t stamp_ns, const Pose& pose);
  // Linear between the two poses either side of stamp_ns; the nearest outside them. False when
  // there is nothing yet
  bool at(uint64_t stamp_ns, Pose& out) const;
  // Whether stamp_ns is within the history (not before its oldest pose, less a little slack)
  bool has(uint64_t stamp_ns) const { return !poses_.empty() && stamp_ns + kSlackNs >= poses_.front().first; }

  static constexpr uint64_t kSlackNs = 100'000'000;

 private:
  uint64_t keep_ns_;
  std::deque<std::pair<uint64_t, Pose>> poses_;
};

}  // namespace ksu_autonomy
