// The cone mapper and the planner (ksu_autonomy/cone_mapper.hpp, planner.hpp) on synthetic
// scenes with known truth: landmarks merged, strays dropped, colours voted; the line down the
// middle of a straight, a bend and a hairpin; the speed it allows; the start line and the finish.
#include <gtest/gtest.h>

#include <algorithm>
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

namespace {

// A stadium: two 40 m straights and two half circles of radius 15, the centre line from (0, 0)
// heading +x, counter-clockwise; `length` is its length
std::vector<std::pair<double, double>> stadium(double* length) {
  std::vector<std::pair<double, double>> line = {{0, 0}, {40, 0}};
  const auto top = arc(40, 15, 15, -kPi / 2, kPi / 2, 24);
  line.insert(line.end(), top.begin() + 1, top.end());
  line.push_back({0, 30});
  const auto bottom = arc(0, 15, 15, kPi / 2, 3 * kPi / 2, 24);
  line.insert(line.end(), bottom.begin() + 1, bottom.end());
  double total = 0;
  for (size_t i = 0; i + 1 < line.size(); ++i) {
    total += std::hypot(line[i + 1].first - line[i].first, line[i + 1].second - line[i].second);
  }
  *length = total;
  return line;
}

// The car's pose at s metres along a polyline, heading along it
CarState along(const std::vector<std::pair<double, double>>& line, double s, double v) {
  double walked = 0;
  for (size_t i = 0; i + 1 < line.size(); ++i) {
    const double dx = line[i + 1].first - line[i].first, dy = line[i + 1].second - line[i].second;
    const double len = std::hypot(dx, dy);
    if (walked + len >= s) {
      const double f = (s - walked) / len;
      return {line[i].first + f * dx, line[i].second + f * dy, std::atan2(dy, dx), v};
    }
    walked += len;
  }
  return {line.back().first, line.back().second, 0, v};
}

}  // namespace

// The estimate wanders a few cm at a standstill: minutes of waiting on the staging pose don't
// add up to the virtual line's distance, and no finish appears under a car that never left
TEST(Planner, AStandingCarsNoiseDoesNotDriveItsOdometer) {
  double length = 0;
  const auto centre = stadium(&length);
  const auto cones = corridor(centre, 3.5);
  Planner planner;
  for (int i = 0; i < 6000; ++i) {  // 10 minutes of replans at 10 Hz, 3 cm of jitter each
    const double j = (i % 2 ? 0.03 : -0.03);
    planner.plan(cones, {j, j, 0, 0.02});
  }
  EXPECT_FALSE(planner.has_start_line());
  EXPECT_FALSE(planner.finished_line());
}

TEST(Planner, WithNoOrangeLineTheStagingPoseIsTheLineAndTheLapEndsWhenTheCarIsBack) {
  double length = 0;
  const auto centre = stadium(&length);
  const auto cones = corridor(centre, 3.5);
  Planner planner;
  bool saw_finish = false;
  for (double s = 0; s < length - 0.5; s += 1) {
    const auto line = planner.plan(cones, along(centre, s, 6));
    EXPECT_FALSE(planner.finished_line()) << "s " << s;
    saw_finish |= line.s_finish > 0;
    if (s < 25) {
      EXPECT_FALSE(planner.has_start_line()) << "s " << s;  // not driven far enough yet
    }
  }
  EXPECT_TRUE(planner.has_start_line());
  EXPECT_TRUE(planner.start_line_virtual());
  EXPECT_TRUE(saw_finish);
  EXPECT_TRUE(planner.started());
  // Back on the start pose and across it
  planner.plan(cones, along(centre, length - 0.3, 6));
  planner.plan(cones, {0.5, 0, 0, 6});
  EXPECT_TRUE(planner.finished_line());
}

TEST(Planner, ACarStagedOnOrJustPastTheStartLineHasCrossedItAndTheNextIsTheFinish) {
  for (const double x : {6.0, 6.4, 8.0}) {
    auto cones = corridor({{-4, 0}, {80, 0}}, 3.5);
    for (const double y : {2.1, 2.5, -2.1, -2.5}) {
      cones.push_back(cone(6, y, Colour::kOrangeLarge));
    }
    Planner planner;
    planner.plan(cones, {x, 0, 0, 0});
    EXPECT_TRUE(planner.has_start_line()) << "x " << x;
    EXPECT_TRUE(planner.started()) << "x " << x;  // it starts the lap, and doesn't run a second
    EXPECT_FALSE(planner.finished_line());
    // It is back, before the line, and across it: the finish
    planner.plan(cones, {-3, 0, 0, 5});
    const auto again = planner.plan(cones, {2, 0, 0, 5});
    EXPECT_GT(again.s_finish, 0) << "x " << x;
    planner.plan(cones, {7, 0, 0, 5});
    EXPECT_TRUE(planner.finished_line()) << "x " << x;
  }
}

TEST(Planner, TheStartLineIsRefinedAsMoreOfItsConesAreConfirmed) {
  auto cones = corridor({{-4, 0}, {80, 0}}, 3.5);
  cones.push_back(cone(6.0, 2.3, Colour::kOrangeLarge));
  cones.push_back(cone(6.0, -2.3, Colour::kOrangeLarge));
  Planner planner;
  planner.plan(cones, {0, 0, 0, 2});
  ASSERT_TRUE(planner.has_start_line());
  EXPECT_NEAR(planner.start_line_x(), 6.0, 1e-9);
  // The line is two cones deep each side: the other two are confirmed a scan or two later
  cones.push_back(cone(6.8, 2.3, Colour::kOrangeLarge));
  cones.push_back(cone(6.8, -2.3, Colour::kOrangeLarge));
  planner.plan(cones, {1, 0, 0, 2});
  EXPECT_NEAR(planner.start_line_x(), 6.4, 1e-9);
  // Once the car has crossed it, it is fixed
  planner.plan(cones, {7.5, 0, 0, 5});
  cones.push_back(cone(9.0, 2.3, Colour::kOrangeLarge));
  planner.plan(cones, {8, 0, 0, 5});
  EXPECT_NEAR(planner.start_line_x(), 6.4, 1e-9);
}

TEST(Planner, OneSidesConesMissingTheLineGoesOnAtTheTracksWidthFromTheOthers) {
  for (const Colour missing : {Colour::kYellow, Colour::kBlue}) {
    // 80 m of straight, 3.5 m wide, with one side's cones gone from x = 18 to 50
    auto cones = corridor({{-4, 0}, {80, 0}}, 3.5);
    cones.erase(std::remove_if(cones.begin(), cones.end(),
                               [&](const MapCone& c) { return c.colour == missing && c.x > 18 && c.x < 50; }),
                cones.end());
    Planner planner;
    const auto line = planner.plan(cones, {10, 0, 0, 6});
    ASSERT_FALSE(line.empty());
    EXPECT_GT(line.x.back(), 55);  // through the gap and on
    for (size_t i = 0; i < line.x.size(); ++i) {
      EXPECT_NEAR(line.y[i], 0, 0.3) << "x " << line.x[i];
      // It doesn't stop for the gap
      if (line.x[i] > 30 && line.x[i] < 40) {
        EXPECT_GT(line.speed[i], 3);
      }
    }
  }
}

TEST(Planner, NoConesOnEitherSideItCreepsStraightOnForAWhileAndThenStops) {
  // Gates to x = 16, then nothing
  const auto cones = corridor({{-4, 0}, {20, 0}}, 3.5);
  Planner planner;
  for (double x = 0; x < 12; x += 1) {
    planner.plan(cones, {x, 0, 0, 4});  // it has seen a track
  }
  const PlannerConfig config;
  const auto first = planner.plan(cones, {12, 0, 0, 4});
  ASSERT_FALSE(first.empty());
  EXPECT_GT(first.x.back(), 16 + 0.8 * config.creep_extend_m);  // on past the cones
  for (size_t i = 0; i < first.x.size(); ++i) {
    if (first.x[i] > 18) {
      EXPECT_LE(first.speed[i], config.creep_speed + 1e-9);
    }
  }
  // Not stopped dead where it is
  EXPECT_GT(first.speed[std::min<size_t>(8, first.speed.size() - 1)], 0.5);
  // It goes on, blind, as the cones stay behind it
  PlannedLine line;
  double x = 12;
  for (; x < 60; x += 1) {
    line = planner.plan(cones, {x, 0, 0, 2});
    if (line.empty()) {
      break;
    }
    EXPECT_NEAR(line.y.back(), 0, 0.1);
  }
  // For creep_max_m of driving, from where the line first fell short (x = 7): no further
  EXPECT_TRUE(line.empty());
  EXPECT_GT(x, 7 + config.creep_max_m - 2);
  EXPECT_LT(x, 7 + config.creep_max_m + 3);
}

// Strays are obstacles, not a cone type: one read as blue or yellow makes no gate (it is too
// narrow a pair, or skewed), and the line keeps its clearance from it (tq #423)
TEST(Planner, AMisreadStrayInsideTheCourseMakesNoGateAndTheLinePassesItWithClearance) {
  const PlannerConfig config;
  for (const Colour colour : {Colour::kBlue, Colour::kYellow}) {
    const double sy = colour == Colour::kBlue ? 0.6 : -0.6;
    auto cones = corridor({{-4, 0}, {80, 0}}, 5.0);
    cones.push_back(cone(20, sy, colour));
    Planner planner;
    PlannedLine line;
    for (double x = 8; x <= 14; x += 2) {
      line = planner.plan(cones, {x, 0, 0, 5});
    }
    ASSERT_FALSE(line.empty());
    double nearest = 1e9;
    for (size_t i = 0; i < line.x.size(); ++i) {
      nearest = std::min(nearest, std::hypot(line.x[i] - 20, line.y[i] - sy));
      // The track's middle, or off it only to pass the stray: never towards a false gate
      EXPECT_LT(std::abs(line.y[i]), 0.7) << line.x[i];
      if (line.x[i] > 30 || line.x[i] < 10) {
        EXPECT_NEAR(line.y[i], 0, 0.15);
      }
    }
    EXPECT_GE(nearest, config.clearance_m - 0.05);
  }
}

TEST(Planner, AnUnpairedStrayOnTheLineIsPassedWithClearance) {
  auto cones = corridor({{-4, 0}, {80, 0}}, 5.0);
  cones.push_back(cone(20, 0.0, Colour::kOrange));  // dead on the line
  Planner planner;
  const auto line = planner.plan(cones, {10, 0, 0, 5});
  ASSERT_FALSE(line.empty());
  double nearest = 1e9;
  for (size_t i = 0; i < line.x.size(); ++i) {
    nearest = std::min(nearest, std::hypot(line.x[i] - 20, line.y[i]));
  }
  EXPECT_GE(nearest, 0.95);
}

TEST(Planner, AGreyStrayOffTheCourseChangesNothing) {
  auto cones = corridor({{-4, 0}, {80, 0}}, 3.5);
  Planner base;
  const auto before = base.plan(cones, {0, 0, 0, 5});
  cones.push_back(cone(25, 9, Colour::kOrange));
  cones.push_back(cone(30, -7, Colour::kBlue));
  Planner planner;
  const auto after = planner.plan(cones, {0, 0, 0, 5});
  ASSERT_EQ(before.x.size(), after.x.size());
  for (size_t i = 0; i < before.x.size(); ++i) {
    EXPECT_DOUBLE_EQ(before.x[i], after.x[i]);
    EXPECT_DOUBLE_EQ(before.y[i], after.y[i]);
  }
}

// tq #426 (1): the virtual line is across the first gate by the staging pose
TEST(Planner, AVirtualLineIsCrossedByACarStagedOffTheMiddleAndYawed) {
  double length = 0;
  const auto centre = stadium(&length);
  const auto cones = corridor(centre, 3.5);
  Planner planner;
  planner.plan(cones, {0, 1.5, 0.5, 0});  // staged 1.5 m off the middle, 29 deg yawed
  for (double s = 1; s < length - 0.5; s += 1) {
    planner.plan(cones, along(centre, s, 6));
    EXPECT_FALSE(planner.finished_line()) << "s " << s;
  }
  EXPECT_TRUE(planner.start_line_virtual());
  EXPECT_TRUE(planner.started());
  planner.plan(cones, along(centre, length - 0.3, 6));
  planner.plan(cones, {0.5, 0, 0, 6});
  EXPECT_TRUE(planner.finished_line());
}

// A real line confirmed later, in front of the car, takes the finish over from the virtual one
TEST(Planner, ARealOrangeLineConfirmedAfterTheVirtualOneTakesOver) {
  double length = 0;
  const auto centre = stadium(&length);
  auto cones = corridor(centre, 3.5);
  Planner planner;
  double s = 0;
  for (; s < 100; s += 1) {
    planner.plan(cones, along(centre, s, 6));
  }
  ASSERT_TRUE(planner.start_line_virtual());
  // The line across the top straight at x = 15, two cones deep each side, mapped now
  for (const double x : {14.6, 15.4}) {
    cones.push_back(cone(x, 32.3, Colour::kOrangeLarge));
    cones.push_back(cone(x, 27.7, Colour::kOrangeLarge));
  }
  planner.plan(cones, along(centre, s, 6));
  EXPECT_FALSE(planner.start_line_virtual());
  EXPECT_NEAR(planner.start_line_x(), 15, 0.1);
  EXPECT_NEAR(planner.start_line_y(), 30, 0.1);
  EXPECT_FALSE(planner.finished_line());
  for (s += 1; s < 140; s += 1) {  // across it (the top straight is s 87 to 127)
    planner.plan(cones, along(centre, s, 6));
  }
  EXPECT_TRUE(planner.finished_line());
}

// (5): a stray orange pair nearer than the real line, across nothing, doesn't replace it
TEST(Planner, AStrayOrangePairNearerThanTheRealLineDoesNotReplaceIt) {
  struct Stray {
    double x1, y1, x2, y2;
  };
  for (const Stray stray : {Stray{12, 0.5, 16, 0.5}, Stray{14, 6, 14, 10.4}}) {  // along the track; off it
    auto cones = corridor({{-4, 0}, {80, 0}}, 3.5);
    cones.push_back(cone(stray.x1, stray.y1, Colour::kOrangeLarge));
    cones.push_back(cone(stray.x2, stray.y2, Colour::kOrangeLarge));
    for (const double y : {2.1, 2.5, -2.1, -2.5}) {
      cones.push_back(cone(30, y, Colour::kOrangeLarge));
    }
    Planner planner;
    planner.plan(cones, {0, 0, 0, 2});
    ASSERT_TRUE(planner.has_start_line());
    EXPECT_NEAR(planner.start_line_x(), 30, 1e-9);
    EXPECT_NEAR(planner.start_line_y(), 0, 1e-9);
  }
}

// (2): a stretch where the map is only ever a few metres ahead is not blind driving
TEST(Planner, ASparseStretchOfShortRealLinesNeverRunsOutTheCreepBudget) {
  const auto all = corridor({{-4, 0}, {120, 0}}, 3.5);
  Planner planner;
  for (double x = 0; x < 100; x += 1) {
    std::vector<MapCone> seen;
    for (const auto& c : all) {
      if (c.x < x + 8) {
        seen.push_back(c);
      }
    }
    const auto line = planner.plan(seen, {x, 0, 0, 4});
    EXPECT_FALSE(line.empty()) << "x " << x;
    EXPECT_LT(planner.blind_m(), 8) << "x " << x;
  }
}

// (3): the creep goes on at the line's curvature, and stops short of a cone in its way
TEST(Planner, TheCreepFollowsTheBendTheLineWasInAndStopsShortOfACone) {
  std::vector<std::pair<double, double>> centre = {{-4, 0}, {10, 0}};
  const auto bend = arc(10, 12, 12, -kPi / 2, -kPi / 2 + 1.0, 10);
  centre.insert(centre.end(), bend.begin() + 1, bend.end());
  const auto cones = corridor(centre, 3.5);
  Planner planner;
  PlannedLine line;
  for (double s = 4; s <= 22; s += 1) {
    line = planner.plan(cones, along(centre, s, 4));
  }
  ASSERT_FALSE(line.empty());
  // The creep (the last 5 m of the line) turns on at about the bend's 1/12 per m: 0.4 rad, not 0
  size_t from = line.s.size() - 1;
  while (from > 0 && line.s.back() - line.s[from] < 5) {
    --from;
  }
  EXPECT_GT(line.heading.back() - line.heading[from], 0.25);
  EXPECT_LT(line.heading.back() - line.heading[from], 0.6);

  // Straight on, a cone in the way
  auto straight = corridor({{-4, 0}, {20, 0}}, 3.5);
  straight.push_back(cone(19, 0, Colour::kOrange));
  Planner other;
  for (double x = 0; x < 12; x += 1) {
    other.plan(straight, {x, 0, 0, 4});
  }
  const auto stopped = other.plan(straight, {12, 0, 0, 4});
  ASSERT_FALSE(stopped.empty());
  EXPECT_LT(stopped.x.back(), 18.0);
  EXPECT_NEAR(stopped.speed.back(), 0, 1e-6);
}

// (4): one side's cones missing round a hairpin: the middle is the local normal's, not the walk's
TEST(Planner, OneSideAroundAHairpinOffsetsAlongTheLocalNormal) {
  std::vector<std::pair<double, double>> centre = {{-4, 0}, {12, 0}};
  const auto turn = arc(12, 8, 8, -kPi / 2, kPi / 2, 24);
  centre.insert(centre.end(), turn.begin() + 1, turn.end());
  auto cones = corridor(centre, 3.5);
  // The outer (yellow, on the right) cones are missing round the turn
  cones.erase(
      std::remove_if(cones.begin(), cones.end(),
                     [](const MapCone& c) { return c.colour == Colour::kYellow && c.x > 4 && c.y > 1; }),
      cones.end());
  Planner planner;
  const auto line = planner.plan(cones, {0, 0, 0, 5});
  ASSERT_FALSE(line.empty());
  for (size_t i = 0; i < line.x.size(); ++i) {
    if (line.y[i] > 15) {
      continue;
    }
    const double r = std::hypot(line.x[i] - 12, line.y[i] - 8);
    const double off = line.x[i] <= 12 ? std::abs(line.y[i]) : std::abs(r - 8);
    EXPECT_LT(off, 0.4) << line.x[i] << ", " << line.y[i];
  }
}

// ... and doesn't zigzag between blue- and yellow-derived points that disagree
TEST(Planner, OneSidedPointsComeFromOneSideAtATimeNotZigzag) {
  auto cones = corridor({{-4, 0}, {20, 0}}, 3.2);  // its last gate at x = 16
  const auto after = corridor({{52, 0}, {100, 0}}, 3.2);
  cones.insert(cones.end(), after.begin(), after.end());
  // A stretch 4.0 wide, a cone every 7.5 m a side, the sides offset 4.2 m along it
  for (double x = 22; x < 50; x += 7.5) {
    cones.push_back(cone(x, 2.0, Colour::kBlue));
    cones.push_back(cone(x + 4.2, -2.0, Colour::kYellow));
  }
  PlannerConfig config;
  config.gate_skew_deg = 30;  // (the sides are 4.2 and 3.3 m apart along it: no gates)
  Planner planner(config);
  const auto line = planner.plan(cones, {6, 0, 0, 6});
  ASSERT_FALSE(line.empty());
  double lo = 1e9, hi = -1e9;
  for (size_t i = 0; i < line.x.size(); ++i) {
    if (line.x[i] > 28 && line.x[i] < 46) {
      lo = std::min(lo, line.y[i]);
      hi = std::max(hi, line.y[i]);
    }
  }
  ASSERT_LT(lo, 1e8);
  EXPECT_LT(hi - lo, 0.25);
  EXPECT_GT(lo * hi, 0);  // on one side of the middle throughout
}

// The track changing width by more than the gate tolerance must not lock the walk on the old width
TEST(Planner, ATrackNarrowingOrWideningStaysCentred) {
  for (const auto& widths :
       {std::pair{6.0, 3.0}, std::pair{3.0, 6.0}, std::pair{3.0, 5.0}, std::pair{5.5, 3.2}}) {
    auto cones = corridor({{-4, 0}, {40, 0}}, widths.first);
    const auto after = corridor({{44, 0}, {140, 0}}, widths.second);
    cones.insert(cones.end(), after.begin(), after.end());
    Planner planner;
    for (double x = 0; x < 100; x += 2) {
      const auto line = planner.plan(cones, {x, 0, 0, 5});
      ASSERT_FALSE(line.empty()) << widths.first << "->" << widths.second << " x " << x;
      for (size_t i = 0; i < line.x.size(); ++i) {
        if (line.x[i] > x + 1 && line.x[i] < x + 25) {
          EXPECT_NEAR(line.y[i], 0, 0.35)
              << widths.first << "->" << widths.second << " x " << x << " at " << line.x[i];
        }
      }
    }
  }
}

// A tight hairpin, the walk's direction lagging the gates by more than the skew limit
TEST(Planner, ATightHairpinIsFollowedThroughItsGates) {
  std::vector<std::pair<double, double>> centre = {{-4, 0}, {12, 0}};
  const auto turn = arc(12, 4.5, 4.5, -kPi / 2, kPi / 2, 24);
  centre.insert(centre.end(), turn.begin() + 1, turn.end());
  centre.push_back({-8, 9});
  const auto cones = corridor(centre, 3.2);
  Planner planner;
  const auto line = planner.plan(cones, {2, 0, 0, 5});
  ASSERT_FALSE(line.empty());
  bool through = false;
  for (size_t i = 0; i < line.x.size(); ++i) {
    through |= line.y[i] > 8 && line.x[i] < 12;
    if (line.y[i] < 8.5 && line.x[i] > 12) {
      EXPECT_NEAR(std::hypot(line.x[i] - 12, line.y[i] - 4.5), 4.5, 0.45) << line.x[i] << ", " << line.y[i];
    }
  }
  EXPECT_TRUE(through);
}

// A stray within centimetres of the line, its estimate jittering: the line stays on one side
TEST(Planner, AStrayOnTheLineIsPassedOnTheSameSideWhateverItsNoise) {
  int sign = 0;
  Planner planner;
  for (int i = 0; i < 20; ++i) {
    auto cones = corridor({{-4, 0}, {80, 0}}, 5.0);
    cones.push_back(cone(20, i % 2 ? 0.03 : -0.03, Colour::kOrange));
    const auto line = planner.plan(cones, {10, 0, 0, 5});
    ASSERT_FALSE(line.empty());
    double at20 = 0;
    for (size_t k = 0; k < line.x.size(); ++k) {
      if (std::abs(line.x[k] - 20) < 0.3) {
        at20 = line.y[k];
      }
      EXPECT_NEAR(line.y[k], 0, 1.4);
      if (line.x[k] < 10.5) {
        EXPECT_NEAR(line.y[k], 0, 0.15);  // nothing moves at the car
      }
    }
    EXPECT_GT(std::abs(at20), 0.9);
    if (sign == 0) {
      sign = at20 > 0 ? 1 : -1;
    }
    EXPECT_EQ(at20 > 0 ? 1 : -1, sign) << "plan " << i;
  }
}

// A creep that stands still times out
TEST(Planner, AStandingCreepTimesOut) {
  const auto cones = corridor({{-4, 0}, {20, 0}}, 3.5);
  Planner planner;
  for (double x = 0; x < 12; x += 1) {
    planner.plan(cones, {x, 0, 0, 4, x * 0.1 + 0.1});
  }
  bool ended = false;
  double t = 2;
  for (; t < 40 && !ended; t += 0.1) {
    const auto line = planner.plan(cones, {12, 0, 0, 0, t});
    ended = line.empty() || line.x.back() < 18;  // no creep on from the last gate (x = 16)
  }
  EXPECT_TRUE(ended);
  EXPECT_GT(t, 2 + 14);
  EXPECT_LT(t, 2 + 18);
}
