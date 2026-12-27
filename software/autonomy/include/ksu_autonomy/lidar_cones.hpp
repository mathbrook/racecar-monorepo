#pragma once

// Cones in a LiDAR scan (sim/AUTONOMY.md step 4): PCL's RANSAC plane for the ground, its Euclidean
// clustering for the objects on it, a cone's size for what's a cone, and the cone's stripes in the
// returns' intensity for its colour. The scan is the OS1's (perception/os1/points), the cones go
// out as every other cone sensor's do (perception/os1/cones, ConeArray in base_link), so the
// mapper and planner take them as they are.
//
// Colour from intensity: the rules' cones (DD.1.1) are blue with a white stripe, yellow with a
// black one, small orange with a white one, large orange with two. A cone's returns in the stripe's
// band are brighter than those above and below it on a blue or orange cone, darker on a yellow one.
// That needs returns from both bands: with the OS1-128 on the nose that is to about 10 m. Beyond,
// the body's own brightness alone (yellow plastic returns more than blue) gives a guess at a lower
// confidence; with neither the colour is unknown (CONE_COLOR_UNSPECIFIED), which the mapper doesn't
// take (driver.cpp to_colour): the cone is mapped once it's near enough to be coloured.

#include <cstdint>
#include <vector>

namespace ksu_autonomy {

// A point of the scan, in the sensor's frame, as perception/os1/points carries it
struct LidarPoint {
  float x = 0, y = 0, z = 0, intensity = 0;
  uint16_t ring = 0;
};

// Where the sensor is in base_link: a translation and a rotation (a unit quaternion)
struct LidarMount {
  double x = 0, y = 0, z = 0;
  double qx = 0, qy = 0, qz = 0, qw = 1;
};

enum class LidarConeColour { kUnknown, kBlue, kYellow, kOrange, kOrangeLarge };

struct LidarCone {
  double x = 0, y = 0;  // m, base_link: the cone's axis
  LidarConeColour colour = LidarConeColour::kUnknown;
  float confidence = 0;
  int points = 0;
  double height = 0;  // m, its highest return above the ground
};

struct LidarConesConfig {
  // What's looked at, in base_link: within this range of the sensor, and not the car itself
  double range_min_m = 1.0, range_max_m = 25.0;
  double self_x_min = -2.2, self_x_max = 1.6, self_half_width = 0.8;
  double z_max_m = 1.0;  // above base_link (the ground): nothing taller than a person
  // The ground: a RANSAC plane, within this angle of level, fitted to returns below ground_seed_m;
  // what's within ground_threshold_m of it is ground
  double ground_seed_m = 0.15, ground_threshold_m = 0.03, ground_max_tilt_deg = 10;
  int ground_iterations = 100;
  // The plane is the ground only if this share of the low returns lie on it; else base_link's z = 0
  double ground_min_inlier_share = 0.5;
  // The clusters: Euclidean, points within this of each other
  double cluster_tolerance_m = 0.2;
  int cluster_min_points = 3, cluster_max_points = 3000;
  // A cone: no wider than this, its top this high above the ground (a large cone is 0.505 m)
  double cone_max_width_m = 0.5, cone_min_height_m = 0.08, cone_max_height_m = 0.6;
  double large_min_height_m = 0.4;  // taller than this: a large orange cone
  // The returns are on the cone's near side: its axis is about this much further away
  double centre_offset_m = 0.05;
  // The small cone's bands, m above the ground (gen_world.py's cones: the stripe at 0.12-0.20)
  double stripe_low_m = 0.13, stripe_high_m = 0.19;
  double body_low_max_m = 0.11, body_high_min_m = 0.21;
  // The stripe brighter than the body by this ratio: white (blue or orange cone); darker by its
  // inverse: black (yellow)
  double stripe_ratio = 2.0;
  // The body's own intensity: below this blue (or the orange's white-striped body above it)
  double blue_body_max = 45, yellow_body_min = 85;
  float confidence_pattern = 0.9f, confidence_body = 0.4f;
};

// What each stage took, ms of wall time
struct LidarConesTimings {
  double crop_ms = 0, ground_ms = 0, cluster_ms = 0, classify_ms = 0;
  int points_in = 0, points_kept = 0, points_above_ground = 0, clusters = 0;
  bool ground_fitted = false;  // the RANSAC plane taken, not base_link's z = 0
};

// The cones in one scan (its points in the sensor's frame, the sensor at `mount` in base_link)
std::vector<LidarCone> detect_cones(const std::vector<LidarPoint>& scan, const LidarMount& mount,
                                    const LidarConesConfig& config = {},
                                    LidarConesTimings* timings = nullptr);

}  // namespace ksu_autonomy
