// The LiDAR cone detector on scans Gazebo rendered of dv_autocross_1 (tests/data/os1_*.bin, made by
// sim/gazebo/probe_os1.py with sim/gazebo/sensors/os1.toml, cropped to 25 m, the ground thinned to a
// tenth), against where the
// track's cones are. No rendering here: CI never renders (sim/AUTONOMY.md).
#include "ksu_autonomy/lidar_cones.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

using ksu_autonomy::LidarCone;
using ksu_autonomy::LidarConeColour;
using ksu_autonomy::LidarPoint;

// A scan as probe_os1.py saves it: 20 bytes a point (x y z intensity float32, ring uint16, pad)
std::vector<LidarPoint> load_scan(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::vector<LidarPoint> out;
  char buf[20];
  while (in.read(buf, 20)) {
    LidarPoint p;
    std::memcpy(&p.x, buf, 4);
    std::memcpy(&p.y, buf + 4, 4);
    std::memcpy(&p.z, buf + 8, 4);
    std::memcpy(&p.intensity, buf + 12, 4);
    std::memcpy(&p.ring, buf + 16, 2);
    out.push_back(p);
  }
  return out;
}

struct Truth {
  double x, y;  // base_link
  LidarConeColour colour;
};

// The track's cones in base_link, the car at (x, y, yaw) in the track's frame
std::vector<Truth> truth(double cx, double cy, double yaw) {
  std::ifstream in(std::string(KSU_AUTONOMY_TEST_DATA) + "/dv_autocross_1_cones.json");
  const auto track = nlohmann::json::parse(in);
  std::vector<Truth> out;
  for (const auto& c : track) {
    const double dx = c["x"].get<double>() - cx, dy = c["y"].get<double>() - cy;
    const std::string colour = c["color"];
    out.push_back({std::cos(yaw) * dx + std::sin(yaw) * dy, -std::sin(yaw) * dx + std::cos(yaw) * dy,
                   colour == "blue"           ? LidarConeColour::kBlue
                   : colour == "yellow"       ? LidarConeColour::kYellow
                   : colour == "orange_large" ? LidarConeColour::kOrangeLarge
                                              : LidarConeColour::kOrange});
  }
  return out;
}

// The OS1's mount (sim/gazebo/sensors/os1.toml)
const ksu_autonomy::LidarMount kMount{1.455, 0, 0.236, 0, 0, 0, 1};

struct Score {
  int truth_in_range = 0, found = 0, detections = 0, matched = 0, coloured = 0, right_colour = 0;
  double error_sum = 0;
};

Score score(const std::vector<LidarCone>& cones, const std::vector<Truth>& t, double range) {
  Score s;
  std::vector<bool> used(t.size(), false);
  for (const auto& c : cones) {
    if (std::hypot(c.x - kMount.x, c.y) > range) continue;
    ++s.detections;
    int best = -1;
    double best_d = 0.4;  // a detection further than this from every cone is of nothing
    for (size_t i = 0; i < t.size(); ++i) {
      const double d = std::hypot(c.x - t[i].x, c.y - t[i].y);
      if (d < best_d && !used[i]) best = int(i), best_d = d;
    }
    if (best < 0) continue;
    used[size_t(best)] = true;
    ++s.matched;
    s.error_sum += best_d;
    if (c.colour != LidarConeColour::kUnknown) {
      ++s.coloured;
      s.right_colour += c.colour == t[size_t(best)].colour;
    }
  }
  for (size_t i = 0; i < t.size(); ++i) {
    if (std::hypot(t[i].x - kMount.x, t[i].y) <= range) {
      ++s.truth_in_range;
      s.found += used[i];
    }
  }
  return s;
}

struct Case {
  const char* file;
  double x, y, yaw;
};

// probe_os1.py's poses (--crop 25 --ground-every 10): the staging point (the centreline's first, along
// it) and in the first left-hander
const Case kCases[] = {{"os1_dv_autocross_1_start.bin", -6.801, 0.241, -0.0861},
                       {"os1_dv_autocross_1_turn.bin", 48.705, 11.047, 1.1608}};

TEST(LidarCones, FindsTheTracksConesInARenderedScan) {
  for (const auto& k : kCases) {
    SCOPED_TRACE(k.file);
    const auto scan = load_scan(std::string(KSU_AUTONOMY_TEST_DATA) + "/" + k.file);
    ASSERT_GT(scan.size(), 1000u);
    ksu_autonomy::LidarConesTimings t;
    const auto cones = ksu_autonomy::detect_cones(scan, kMount, {}, &t);
    const auto truths = truth(k.x, k.y, k.yaw);
    // Near: nearly every cone, none of nothing, within 10 cm, coloured right
    const auto near = score(cones, truths, 10);
    ASSERT_GT(near.truth_in_range, 5);
    EXPECT_GE(near.found, int(0.9 * near.truth_in_range)) << near.found << " of " << near.truth_in_range;
    EXPECT_EQ(near.matched, near.detections);
    EXPECT_LT(near.error_sum / near.matched, 0.1);
    EXPECT_GE(near.coloured, int(0.9 * near.matched));
    EXPECT_GE(near.right_colour, int(0.95 * near.coloured));
    // To 20 m: most cones, still none of nothing
    const auto far = score(cones, truths, 20);
    std::printf(
        "%s: %d of %d cones found within 10 m, %d of %d within 20 m; %d detections, %d of nothing; error "
        "%.3f m; "
        "%d of %d coloured, %d right; %.1f ms\n",
        k.file, near.found, near.truth_in_range, far.found, far.truth_in_range, far.detections,
        far.detections - far.matched, far.error_sum / far.matched, far.coloured, far.matched,
        far.right_colour, t.crop_ms + t.ground_ms + t.cluster_ms + t.classify_ms);
    EXPECT_GE(far.found, int(0.7 * far.truth_in_range)) << far.found << " of " << far.truth_in_range;
    EXPECT_GE(far.matched, far.detections - 1);
    EXPECT_GE(far.right_colour, int(0.9 * far.coloured));
  }
}

TEST(LidarCones, TheSameScanGivesTheSameCones) {
  const auto scan = load_scan(std::string(KSU_AUTONOMY_TEST_DATA) + "/" + kCases[0].file);
  const auto a = ksu_autonomy::detect_cones(scan, kMount), b = ksu_autonomy::detect_cones(scan, kMount);
  ASSERT_EQ(a.size(), b.size());
  for (size_t i = 0; i < a.size(); ++i) {
    EXPECT_EQ(a[i].x, b[i].x);
    EXPECT_EQ(a[i].y, b[i].y);
    EXPECT_EQ(a[i].colour, b[i].colour);
  }
}

TEST(LidarCones, NothingOnAnEmptyGround) {
  // A flat ground in rings, as the OS1 on the nose sees it: no cones
  std::vector<LidarPoint> scan;
  for (int ring = 0; ring < 40; ++ring) {
    const double el = (-22.5 + 0.35 * ring) * M_PI / 180;
    const double r = 0.236 / std::tan(-el);
    if (r > 30) break;
    for (int col = 0; col < 1024; ++col) {
      const double az = 2 * M_PI * col / 1024;
      scan.push_back({float(r * std::cos(az)), float(r * std::sin(az)), -0.236f, 10, uint16_t(ring)});
    }
  }
  EXPECT_TRUE(ksu_autonomy::detect_cones(scan, kMount).empty());
}

// A small cone's returns at (x, y) in base_link, in the sensor's frame: rings up its near side
void add_cone(std::vector<LidarPoint>& scan, double x, double y) {
  for (double h = 0.04; h <= 0.32; h += 0.035) {
    const double r = 0.09 - 0.07 * h / 0.325;
    for (int k = -2; k <= 2; ++k) {
      const double a = std::atan2(y - kMount.y, x - kMount.x) + M_PI + 0.3 * k;
      scan.push_back({float(x + r * std::cos(a) - kMount.x), float(y + r * std::sin(a) - kMount.y),
                      float(h - kMount.z), 20, 0});
    }
  }
}

TEST(LidarCones, NoPlaneThroughMostOfTheLowReturnsIsNoGround) {
  // Low clutter with no plane through half of it (grass, a kerb): the ground stays base_link's
  // z = 0, so the cone is as tall as it is
  std::vector<LidarPoint> scan;
  uint32_t seed = 1;
  const auto next = [&] {
    seed = seed * 1664525u + 1013904223u;
    return double(seed >> 8) / double(1u << 24);
  };
  for (int i = 0; i < 2000; ++i) {
    const double x = 3 + 15 * next(), y = -8 + 16 * next(), z = 0.14 * next();
    scan.push_back({float(x - kMount.x), float(y), float(z - kMount.z), 10, 0});
  }
  add_cone(scan, 6, 1.5);
  ksu_autonomy::LidarConesConfig config;
  config.cluster_min_points = 20;  // the clutter's own clumps aren't cones
  ksu_autonomy::LidarConesTimings t;
  const auto cones = ksu_autonomy::detect_cones(scan, kMount, config, &t);
  EXPECT_FALSE(t.ground_fitted);
  ASSERT_EQ(cones.size(), 1u);
  EXPECT_NEAR(cones[0].x, 6, 0.1);
  EXPECT_NEAR(cones[0].y, 1.5, 0.1);
  EXPECT_NEAR(cones[0].height, 0.285, 0.02);  // its top return, from z = 0
}

TEST(LidarCones, PointsWithNoReturnAreLeftOut) {
  std::vector<LidarPoint> scan;
  add_cone(scan, 6, -1.5);
  const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
  for (int i = 0; i < 100; ++i) {
    scan.push_back({inf, inf, inf, 0, 0});
    scan.push_back({nan, 1, 0, 0, 0});
  }
  scan.push_back({4.5f, -1.5f, -0.05f, nan, 0});  // a return with no intensity: dark, not poison
  const auto cones = ksu_autonomy::detect_cones(scan, kMount);
  ASSERT_EQ(cones.size(), 1u);
  EXPECT_NEAR(cones[0].x, 6, 0.1);
  EXPECT_NEAR(cones[0].y, -1.5, 0.1);
}

}  // namespace
