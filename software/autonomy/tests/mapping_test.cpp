// The cone mapper and the planner (ksu_autonomy/cone_mapper.hpp, planner.hpp) on synthetic
// scenes with known truth: landmarks merged, strays dropped, colours voted; the line down the
// middle of a straight, a bend and a hairpin; the speed it allows; the start line and the finish.
#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <random>

#include "ksu_autonomy/cone_mapper.hpp"
#include "ksu_autonomy/planner.hpp"

using namespace ksu_autonomy;

namespace {

constexpr double kPi = std::numbers::pi;

// What a perfect sensor on a car at `pose` sees of `cones`: those within range and a half field of view
std::vector<Detection> see(const std::vector<MapCone>& cones, const Pose& pose, double range = 20,
                           double half_fov = 1.2) {
  std::vector<Detection> out;
  const double c = std::cos(pose.yaw), s = std::sin(pose.yaw);
  for (const auto& k : cones) {
    const double dx = k.x - pose.x, dy = k.y - pose.y;
    const double x = c * dx + s * dy, y = -s * dx + c * dy;
    if (std::hypot(x, y) < range && std::abs(std::atan2(y, x)) < half_fov) {
      out.push_back({x, y, k.colour, 1.0f});
    }
  }
  return out;
}

MapCone cone(double x, double y, Colour c) {
  MapCone m;
  m.x = x;
  m.y = y;
  m.colour = c;
  return m;
}

// A corridor along a polyline: blue on its left, yellow on its right, every 4 m, `width` apart
std::vector<MapCone> corridor(const std::vector<std::pair<double, double>>& line, double width) {
  std::vector<MapCone> out;
  for (size_t i = 0; i + 1 < line.size(); ++i) {
    const double dx = line[i + 1].first - line[i].first, dy = line[i + 1].second - line[i].second;
    const double len = std::hypot(dx, dy);
    for (double d = 0; d < len; d += 4) {
      const double x = line[i].first + dx * d / len, y = line[i].second + dy * d / len;
      out.push_back(cone(x - dy / len * width / 2, y + dx / len * width / 2, Colour::kBlue));
      out.push_back(cone(x + dy / len * width / 2, y - dx / len * width / 2, Colour::kYellow));
    }
  }
  return out;
}

std::vector<std::pair<double, double>> arc(double cx, double cy, double r, double from, double to, int n) {
  std::vector<std::pair<double, double>> out;
  for (int i = 0; i <= n; ++i) {
    const double a = from + (to - from) * i / n;
    out.push_back({cx + r * std::cos(a), cy + r * std::sin(a)});
  }
  return out;
}

}  // namespace

TEST(ConeMapper, ManyScansFromMovingPosesMakeOneConeEach) {
  std::mt19937 rng(1);
  std::normal_distribution<double> noise(0, 0.1);
  const std::vector<MapCone> truth = {cone(10, 2, Colour::kBlue), cone(10, -2, Colour::kYellow),
                                      cone(18, 2, Colour::kBlue)};
  ConeMapper mapper;
  for (int i = 0; i < 40; ++i) {
    Pose pose;
    pose.x = i * 0.3;
    pose.x_std = pose.y_std = 0.05;
    auto d = see(truth, pose);
    for (auto& k : d) {
      k.x += noise(rng);
      k.y += noise(rng);
    }
    mapper.update(uint64_t(i) * 50'000'000, pose, d);
  }
  const auto cones = mapper.cones();
  ASSERT_EQ(cones.size(), 3u);
  for (const auto& t : truth) {
    bool found = false;
    for (const auto& c : cones) {
      if (std::hypot(c.x - t.x, c.y - t.y) < 0.1) {
        found = true;
        EXPECT_EQ(c.colour, t.colour);
      }
    }
    EXPECT_TRUE(found) << t.x << ", " << t.y;
  }
  EXPECT_EQ(mapper.tentative(), 0u);
}

TEST(ConeMapper, TwoConesInOneScanStayTwo) {
  ConeMapper mapper;
  Pose pose;
  for (int i = 0; i < 5; ++i) {
    mapper.update(uint64_t(i) * 50'000'000, pose,
                  {{5, 0.3, Colour::kBlue, 1}, {5, -0.3, Colour::kYellow, 1}});
  }
  EXPECT_EQ(mapper.cones().size(), 2u);
}

TEST(ConeMapper, AStraySeenOnceIsNeverInTheMapAndIsDropped) {
  ConeMapper mapper;
  Pose pose;
  mapper.update(0, pose, {{6, 1, Colour::kBlue, 0.9f}});
  EXPECT_EQ(mapper.cones().size(), 0u);
  EXPECT_EQ(mapper.tentative(), 1u);
  mapper.update(2'000'000'000, pose, {});
  EXPECT_EQ(mapper.tentative(), 0u);
}

TEST(ConeMapper, LowConfidenceDetectionsAreIgnored) {
  ConeMapper mapper;
  Pose pose;
  for (int i = 0; i < 5; ++i) {
    mapper.update(uint64_t(i) * 50'000'000, pose, {{6, 1, Colour::kBlue, 0.2f}});
  }
  EXPECT_EQ(mapper.cones().size(), 0u);
  EXPECT_EQ(mapper.tentative(), 0u);
}

TEST(ConeMapper, TheColourIsTheWeightedVote) {
  ConeMapper mapper;
  Pose pose;
  for (int i = 0; i < 10; ++i) {
    // Wrong a third of the time, and with less confidence when it is
    const bool wrong = i % 3 == 0;
    mapper.update(uint64_t(i) * 50'000'000, pose,
                  {{6, 1, wrong ? Colour::kYellow : Colour::kBlue, wrong ? 0.6f : 0.9f}});
  }
  const auto cones = mapper.cones();
  ASSERT_EQ(cones.size(), 1u);
  EXPECT_EQ(cones[0].colour, Colour::kBlue);
  EXPECT_GT(cones[0].colour_share, 0.6);
  EXPECT_LT(cones[0].colour_share, 1.0);
}

TEST(ConeMapper, APoseRotatedPlacesTheConeInTheMapsFrame) {
  ConeMapper mapper;
  Pose pose;
  pose.x = 10;
  pose.y = 5;
  pose.yaw = kPi / 2;  // facing +y: a cone 4 ahead and 1 to the left is at (9, 9)
  for (int i = 0; i < 4; ++i) {
    mapper.update(uint64_t(i) * 50'000'000, pose, {{4, 1, Colour::kYellow, 1}});
  }
  const auto cones = mapper.cones();
  ASSERT_EQ(cones.size(), 1u);
  EXPECT_NEAR(cones[0].x, 9, 1e-9);
  EXPECT_NEAR(cones[0].y, 9, 1e-9);
}

TEST(PoseHistory, InterpolatesAndClamps) {
  PoseHistory h;
  Pose p;
  EXPECT_FALSE(h.at(0, p));
  Pose a, b;
  b.x = 10;
  b.yaw = 0.4;
  h.add(1'000'000'000, a);
  h.add(2'000'000'000, b);
  ASSERT_TRUE(h.at(1'500'000'000, p));
  EXPECT_NEAR(p.x, 5, 1e-9);
  EXPECT_NEAR(p.yaw, 0.2, 1e-9);
  ASSERT_TRUE(h.at(0, p));
  EXPECT_NEAR(p.x, 0, 1e-9);
  ASSERT_TRUE(h.at(9'000'000'000, p));
  EXPECT_NEAR(p.x, 10, 1e-9);
}

TEST(Planner, TheLineDownAStraightIsItsMiddle) {
  const auto cones = corridor({{-4, 0}, {60, 0}}, 3.5);
  Planner planner;
  const auto line = planner.plan(cones, {0, 0.4, 0, 5});
  ASSERT_FALSE(line.empty());
  for (size_t i = 0; i < line.x.size(); ++i) {
    EXPECT_NEAR(line.y[i], 0, 0.15) << "x " << line.x[i];
    EXPECT_NEAR(line.heading[i], 0, 0.05);
  }
  EXPECT_GT(line.x.back(), 40);
  // Straight and with room to go: it is quick, from the car's speed
  EXPECT_GT(line.speed[line.speed.size() / 2], 8);
}

TEST(Planner, TheLineThroughABendFollowsItAndSlowsForIt) {
  // 10 m of straight, then a 90 degree left of radius 12
  std::vector<std::pair<double, double>> centre = {{-4, 0}, {10, 0}};
  const auto bend = arc(10, 12, 12, -kPi / 2, 0, 20);
  centre.insert(centre.end(), bend.begin() + 1, bend.end());
  const auto cones = corridor(centre, 3.5);
  Planner planner;
  const auto line = planner.plan(cones, {0, 0, 0, 8});
  ASSERT_FALSE(line.empty());
  // Every point of the line within 0.4 m of the true centre line
  for (size_t i = 0; i < line.x.size(); ++i) {
    double best = 1e9;
    for (double a = -kPi / 2; a <= 0; a += 0.005) {
      best = std::min(best,
                      std::hypot(line.x[i] - (10 + 12 * std::cos(a)), line.y[i] - (12 + 12 * std::sin(a))));
    }
    const double to_straight = (line.x[i] <= 10 ? std::abs(line.y[i]) : 1e9);
    EXPECT_LT(std::min(best, to_straight), 0.4) << line.x[i] << ", " << line.y[i];
  }
  // Its speed through the bend is what 5.5 m/s^2 allows at 12 m: about 8 m/s, at most
  double v_bend = 1e9;
  for (size_t i = 0; i < line.x.size(); ++i) {
    if (line.x[i] > 14 && line.y[i] > 3 && line.y[i] < 7) {
      v_bend = std::min(v_bend, line.speed[i]);
    }
  }
  EXPECT_LT(v_bend, 8.7);
  EXPECT_GT(v_bend, 5.0);
}

TEST(Planner, TheLineStopsWhereTheMapEndsSoTheCarCanStopThere) {
  const auto cones = corridor({{-4, 0}, {30, 0}}, 3.5);
  Planner planner;
  const auto line = planner.plan(cones, {0, 0, 0, 10});
  ASSERT_FALSE(line.empty());
  EXPECT_NEAR(line.speed.back(), 0, 1e-6);
  // And braking within what the car can: v^2 <= 2 b d along it
  for (size_t i = 0; i < line.s.size(); ++i) {
    const double d = line.s.back() - line.s[i];
    EXPECT_LE(line.speed[i] * line.speed[i], 2 * 6.0 * d + 1e-6);
  }
}

TEST(Planner, AnObstacleOfAnotherColourIsNotAGate) {
  auto cones = corridor({{-4, 0}, {60, 0}}, 3.5);
  // Small orange cones (a stray marking, a spare) beside the track are not on the line
  cones.push_back(cone(20, 5, Colour::kOrange));
  cones.push_back(cone(22, -5, Colour::kOrange));
  Planner planner;
  const auto line = planner.plan(cones, {0, 0, 0, 5});
  ASSERT_FALSE(line.empty());
  for (size_t i = 0; i < line.x.size(); ++i) {
    EXPECT_NEAR(line.y[i], 0, 0.15);
  }
}

TEST(Planner, NoGatesNoLine) {
  Planner planner;
  EXPECT_TRUE(planner.plan({}, {0, 0, 0, 0}).empty());
  EXPECT_TRUE(planner.plan({cone(5, 2, Colour::kBlue), cone(8, 2, Colour::kBlue)}, {0, 0, 0, 0}).empty());
}

TEST(Planner, TheStartLineThenTheFinishAreFoundFromTheLargeOrangeCones) {
  auto cones = corridor({{-4, 0}, {80, 0}}, 3.5);
  // The start line across the track at x = 6, two large cones each side
  for (const double y : {2.1, 2.5, -2.1, -2.5}) {
    cones.push_back(cone(6, y, Colour::kOrangeLarge));
  }
  Planner planner;
  const auto before = planner.plan(cones, {0, 0, 0, 2});
  EXPECT_TRUE(planner.has_start_line());
  EXPECT_FALSE(planner.started());
  EXPECT_LT(before.s_finish, 0);
  planner.plan(cones, {7, 0, 0, 5});
  EXPECT_TRUE(planner.started());
  EXPECT_FALSE(planner.finished_line());
  // Round the lap, and back to the line, which is now the finish: the line stops past it
  const auto round = planner.plan(cones, {-3, 0, 0, 5});
  (void)round;
  const auto again = planner.plan(cones, {2, 0, 0, 5});
  EXPECT_GT(again.s_finish, 0);
  // The line starts 3 m behind the car (x = -1), the start line is at x = 6
  ASSERT_GT(again.s_finish, 0);
  size_t at = 0;
  while (at + 1 < again.s.size() && again.s[at] < again.s_finish) {
    ++at;
  }
  EXPECT_NEAR(again.x[at], 6, 0.7);
  EXPECT_GT(again.s_stop, again.s_finish);
  EXPECT_LT(again.s_stop - again.s_finish, 30);
  planner.plan(cones, {7, 0, 0, 5});
  EXPECT_TRUE(planner.finished_line());
}

TEST(SpeedProfile, LimitedByCurvatureAccelerationAndTheStop) {
  PlannerConfig config;
  std::vector<double> s, k;
  for (int i = 0; i <= 200; ++i) {
    s.push_back(i * 0.5);
    k.push_back(i >= 90 && i <= 110 ? 1.0 / 8 : 0);  // a 8 m bend 45 m in
  }
  const auto v = speed_profile(s, k, 0, s.size() - 1, config);
  EXPECT_NEAR(v[0], 1.5, 1e-9);  // never from nothing: the follower needs a speed to steer on
  EXPECT_NEAR(v[100], std::sqrt(5.5 * 8), 1e-6);
  for (size_t i = 1; i < v.size(); ++i) {
    EXPECT_LE(v[i] * v[i] - v[i - 1] * v[i - 1], 2 * config.accel * 0.5 + 1e-6);
    EXPECT_LE(v[i - 1] * v[i - 1] - v[i] * v[i], 2 * config.brake * 0.5 + 1e-6);
  }
  EXPECT_NEAR(v.back(), 0, 1e-9);
}
