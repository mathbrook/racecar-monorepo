// The cone sensor (ksu_daq/sim/cone_sensor.hpp): its field of view and range, the frame it
// reports in, its noise, misses, colour mistakes and strays as statistics, and the config file.
#include "ksu_daq/sim/cone_sensor.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using ksu_daq::sim::Cone;
using ksu_daq::sim::CarPose;
using ksu_daq::sim::ConeColour;
using ksu_daq::sim::ConeSensor;
using ksu_daq::sim::ConeSensorConfig;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kDeg = kPi / 180;

// A sensor with nothing wrong with it: 90 degrees, 2 to 20 m, no noise, misses or strays
ConeSensorConfig exact() {
  ConeSensorConfig c;
  c.name = "test";
  c.fov_h_deg = 90;
  c.range_min_m = 2;
  c.range_max_m = 20;
  c.range_sigma_m = c.range_sigma_per_m = c.bearing_sigma_deg = 0;
  return c;
}

Cone cone(double x, double y, const char* colour = "blue") {
  Cone c;
  c.x = x;
  c.y = y;
  c.color = colour;
  return c;
}

// A cone `range` m from the origin, `bearing_deg` left of the x axis
Cone at_polar(double range, double bearing_deg, const char* colour = "blue") {
  return cone(range * std::cos(bearing_deg * kDeg), range * std::sin(bearing_deg * kDeg), colour);
}

double mean(const std::vector<double>& v) {
  double s = 0;
  for (double x : v) s += x;
  return s / double(v.size());
}

double stddev(const std::vector<double>& v) {
  const double m = mean(v);
  double s = 0;
  for (double x : v) s += (x - m) * (x - m);
  return std::sqrt(s / double(v.size()));
}

}  // namespace

TEST(ConeSensor, FieldOfViewEdges) {
  ConeSensor sensor(exact(), 1);
  // 90 degrees: 45 each side of straight ahead
  EXPECT_EQ(sensor.scan({at_polar(10, 44.5)}, {}).size(), 1u);
  EXPECT_EQ(sensor.scan({at_polar(10, -44.5)}, {}).size(), 1u);
  EXPECT_EQ(sensor.scan({at_polar(10, 45.5)}, {}).size(), 0u);
  EXPECT_EQ(sensor.scan({at_polar(10, -45.5)}, {}).size(), 0u);
  EXPECT_EQ(sensor.scan({at_polar(10, 180)}, {}).size(), 0u);
}

TEST(ConeSensor, FieldOfViewFollowsTheBoresight) {
  ConeSensorConfig c = exact();
  c.mount_yaw_deg = 90;  // looking left
  ConeSensor sensor(c, 1);
  EXPECT_EQ(sensor.scan({at_polar(10, 90)}, {}).size(), 1u);
  EXPECT_EQ(sensor.scan({at_polar(10, 0)}, {}).size(), 0u);
  EXPECT_EQ(sensor.scan({at_polar(10, 134)}, {}).size(), 1u);
  EXPECT_EQ(sensor.scan({at_polar(10, 136)}, {}).size(), 0u);
}

TEST(ConeSensor, ThreeSixtyAndTheSeamBehind) {
  ConeSensorConfig c = exact();
  c.fov_h_deg = 360;
  ConeSensor sensor(c, 1);
  // Straight behind, either side of the -180/180 seam
  EXPECT_EQ(sensor.scan({at_polar(10, 179.9), at_polar(10, -179.9), at_polar(10, 90)}, {}).size(), 3u);
}

TEST(ConeSensor, RangeEdges) {
  ConeSensor sensor(exact(), 1);
  EXPECT_EQ(sensor.scan({at_polar(1.9, 0)}, {}).size(), 0u);
  EXPECT_EQ(sensor.scan({at_polar(2.1, 0)}, {}).size(), 1u);
  EXPECT_EQ(sensor.scan({at_polar(19.9, 0)}, {}).size(), 1u);
  EXPECT_EQ(sensor.scan({at_polar(20.1, 0)}, {}).size(), 0u);
}

TEST(ConeSensor, RangeIsFromTheSensorNotTheCar) {
  ConeSensorConfig c = exact();
  c.mount_x = 1;
  ConeSensor sensor(c, 1);
  // 2.5 m ahead of the car is 1.5 m ahead of the sensor: too close
  EXPECT_EQ(sensor.scan({cone(2.5, 0)}, {}).size(), 0u);
  EXPECT_EQ(sensor.scan({cone(3.5, 0)}, {}).size(), 1u);
}

TEST(ConeSensor, ReportsInTheCarsFrame) {
  ConeSensor sensor(exact(), 1);
  // The car at (10, 5) facing +y: a cone 3 m north is 3 m ahead; one 3 m west is 3 m left
  const CarPose pose{10, 5, kPi / 2};
  auto d = sensor.scan({cone(10, 8), cone(7, 5)}, pose);
  ASSERT_EQ(d.size(), 1u);  // the one to the left is 90 degrees off a 90 degree sensor: out
  EXPECT_NEAR(d[0].x, 3, 1e-9);
  EXPECT_NEAR(d[0].y, 0, 1e-9);

  ConeSensorConfig wide = exact();
  wide.fov_h_deg = 360;
  ConeSensor all(wide, 1);
  d = all.scan({cone(10, 8), cone(7, 5)}, pose);
  ASSERT_EQ(d.size(), 2u);
  EXPECT_NEAR(d[1].x, 0, 1e-9);
  EXPECT_NEAR(d[1].y, 3, 1e-9);
}

TEST(ConeSensor, TheMountDoesntMoveWhereAConeIsInTheCarsFrame) {
  ConeSensorConfig c = exact();
  c.mount_x = 0.5;
  c.mount_y = -0.2;
  c.mount_yaw_deg = 10;
  ConeSensor sensor(c, 1);
  const auto d = sensor.scan({cone(8, 1)}, {0, 0, 0});
  ASSERT_EQ(d.size(), 1u);
  EXPECT_NEAR(d[0].x, 8, 1e-9);
  EXPECT_NEAR(d[0].y, 1, 1e-9);
}

TEST(ConeSensor, ColourFromTheTracksCone) {
  ConeSensorConfig c = exact();
  c.fov_h_deg = 360;
  ConeSensor sensor(c, 1);
  Cone left;
  left.x = 5;
  left.side = "left";
  Cone right;
  right.x = 6;
  right.side = "right";
  Cone chute;
  chute.x = 7;
  chute.role = "start chute";
  const auto d = sensor.scan({left, right, chute, cone(8, 0, "orange_large"), cone(9, 0, "orange")}, {});
  ASSERT_EQ(d.size(), 5u);
  EXPECT_EQ(d[0].colour, ConeColour::kBlue);
  EXPECT_EQ(d[1].colour, ConeColour::kYellow);
  EXPECT_EQ(d[2].colour, ConeColour::kOrange);
  EXPECT_EQ(d[3].colour, ConeColour::kOrangeLarge);
  EXPECT_EQ(d[4].colour, ConeColour::kOrange);
}

TEST(ConeSensor, NoiseIsRightAndGrowsWithRange) {
  ConeSensorConfig c = exact();
  c.range_sigma_m = 0.05;
  c.range_sigma_per_m = 0.02;
  c.bearing_sigma_deg = 0.5;
  ConeSensor sensor(c, 7);
  double range_sigma[2], lateral_sigma[2];
  int i = 0;
  for (const double range : {5.0, 15.0}) {
    std::vector<double> along, across;
    for (int n = 0; n < 20000; ++n) {
      const auto d = sensor.scan({at_polar(range, 0)}, {});
      ASSERT_EQ(d.size(), 1u);
      along.push_back(d[0].x);
      across.push_back(d[0].y);
    }
    EXPECT_NEAR(mean(along), range, 0.01 * range) << "unbiased in range";
    EXPECT_NEAR(mean(across), 0, 0.01) << "unbiased sideways";
    range_sigma[i] = stddev(along);
    lateral_sigma[i] = stddev(across);
    EXPECT_NEAR(range_sigma[i], c.range_sigma_m + c.range_sigma_per_m * range, 0.02 * range_sigma[i] + 0.002);
    EXPECT_NEAR(lateral_sigma[i], range * c.bearing_sigma_deg * kDeg, 0.03 * lateral_sigma[i] + 0.0005);
    ++i;
  }
  EXPECT_GT(range_sigma[1], 2 * range_sigma[0]);
  EXPECT_GT(lateral_sigma[1], 2.5 * lateral_sigma[0]);
}

TEST(ConeSensor, MissesGrowWithRange) {
  ConeSensorConfig c = exact();
  c.miss = {0.02, 0.5};
  ConeSensor sensor(c, 3);
  const int scans = 20000;
  for (const double range : {3.0, 10.0, 19.0}) {
    int seen = 0;
    for (int n = 0; n < scans; ++n) {
      seen += int(sensor.scan({at_polar(range, 0)}, {}).size());
    }
    const double expected = c.miss.at(range, c.range_max_m);
    EXPECT_NEAR(1 - double(seen) / scans, expected, 0.012) << "at " << range << " m";
  }
  EXPECT_NEAR(c.miss.at(0, 20), 0.02, 1e-12);
  EXPECT_NEAR(c.miss.at(20, 20), 0.5, 1e-12);
}

TEST(ConeSensor, ColourConfusionRate) {
  ConeSensorConfig c = exact();
  c.colour_confusion = {0.0, 0.2};
  ConeSensor sensor(c, 5);
  const int scans = 20000;
  int blue_wrong = 0, yellow_wrong = 0, orange_wrong = 0, large_wrong = 0;
  for (int n = 0; n < scans; ++n) {
    blue_wrong += sensor.scan({at_polar(15, 0, "blue")}, {})[0].colour != ConeColour::kBlue;
    yellow_wrong += sensor.scan({at_polar(15, 0, "yellow")}, {})[0].colour != ConeColour::kYellow;
    const auto o = sensor.scan({at_polar(15, 0, "orange")}, {})[0].colour;
    orange_wrong += o != ConeColour::kOrange;
    EXPECT_NE(o, ConeColour::kBlue) << "orange is taken for yellow, not blue";
    large_wrong += sensor.scan({at_polar(15, 0, "orange_large")}, {})[0].colour != ConeColour::kOrangeLarge;
  }
  const double p = c.colour_confusion.at(15, 20);
  EXPECT_NEAR(double(blue_wrong) / scans, p, 0.012);
  EXPECT_NEAR(double(yellow_wrong) / scans, p, 0.012);
  EXPECT_NEAR(double(orange_wrong) / scans, p, 0.012);
  EXPECT_EQ(large_wrong, 0) << "the large orange cones are told by size";
}

TEST(ConeSensor, StraysAreInViewAndAtTheRate) {
  ConeSensorConfig c = exact();
  c.strays_per_scan = 0.4;
  c.mount_yaw_deg = 20;
  ConeSensor sensor(c, 11);
  const int scans = 20000;
  size_t strays = 0;
  for (int n = 0; n < scans; ++n) {
    for (const auto& d : sensor.scan({}, {})) {
      ++strays;
      const double range = std::hypot(d.x, d.y);
      const double bearing = std::atan2(d.y, d.x) / kDeg;
      EXPECT_GE(range, c.range_min_m - 1e-9);
      EXPECT_LE(range, c.range_max_m + 1e-9);
      EXPECT_LE(std::abs(bearing - 20), 45 + 1e-9);
      EXPECT_LT(d.confidence, 0.6f) << "a stray is not sure of itself";
    }
  }
  EXPECT_NEAR(double(strays) / scans, 0.4, 0.02);
}

TEST(ConeSensor, TheSameSeedTheSameScans) {
  ConeSensorConfig c = exact();
  c.range_sigma_m = 0.1;
  c.bearing_sigma_deg = 1;
  c.miss = {0.2, 0.2};
  c.colour_confusion = {0.2, 0.2};
  c.strays_per_scan = 1;
  std::vector<Cone> cones;
  for (int i = 0; i < 30; ++i) cones.push_back(at_polar(3 + i * 0.5, i - 15));
  ConeSensor a(c, 42), b(c, 42), other(c, 43);
  const auto da = a.scan(cones, {}), db = b.scan(cones, {}), dc = other.scan(cones, {});
  ASSERT_EQ(da.size(), db.size());
  for (size_t i = 0; i < da.size(); ++i) {
    EXPECT_EQ(da[i].x, db[i].x);
    EXPECT_EQ(da[i].y, db[i].y);
    EXPECT_EQ(da[i].colour, db[i].colour);
  }
  EXPECT_TRUE(da.size() != dc.size() || da[0].x != dc[0].x);
}

TEST(ConeSensor, ScansAtItsRate) {
  ConeSensorConfig c = exact();
  c.rate_hz = 10;
  ConeSensor sensor(c, 1);
  int scans = 0;
  for (int64_t t = 5'000'000; t < 5'000'000 + 2'000'000'000; t += 1'000'000) {  // 1 kHz for 2 s
    scans += sensor.due(t);
  }
  EXPECT_EQ(scans, 20);
  // After a stall it scans once, not for every period missed
  EXPECT_TRUE(sensor.due(10'000'000'000));
  EXPECT_FALSE(sensor.due(10'000'000'001));
}

TEST(ConeSensorConfigFile, TheCarsSensorsLoad) {
  std::string error;
  const auto sensors = ksu_daq::sim::load_cone_sensors(std::string(KSU_DAQ_DATA) + "/sensors/cone_sensors.toml", error);
  ASSERT_TRUE(sensors) << error;
  ASSERT_EQ(sensors->size(), 2u);
  for (const auto& s : *sensors) {
    if (s.name == "zed2i") {
      EXPECT_DOUBLE_EQ(s.fov_h_deg, 110);
    } else {
      EXPECT_EQ(s.name, "os1");
      EXPECT_DOUBLE_EQ(s.fov_h_deg, 360);
    }
  }
}

TEST(ConeSensorConfigFile, AMissingFileIsRefused) {
  std::string error;
  EXPECT_FALSE(ksu_daq::sim::load_cone_sensors("/nonexistent.toml", error));
  EXPECT_FALSE(error.empty());
}
