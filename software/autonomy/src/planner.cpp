#include "ksu_autonomy/planner.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ksu_autonomy {

namespace {

using Point = std::pair<double, double>;

struct Gate {
  Point middle;
  Point forward;  // the way the track goes through it, from which cone is on which side
  Point across;   // from its yellow cone to its blue one
};

Point operator+(Point a, Point b) { return {a.first + b.first, a.second + b.second}; }
Point operator-(Point a, Point b) { return {a.first - b.first, a.second - b.second}; }
Point operator*(double k, Point a) { return {k * a.first, k * a.second}; }
double dot(Point a, Point b) { return a.first * b.first + a.second * b.second; }
double cross(Point a, Point b) { return a.first * b.second - a.second * b.first; }
double norm(Point a) { return std::hypot(a.first, a.second); }

constexpr double kDeg = std::numbers::pi / 180;
constexpr double kStagedPastM = 3.0;  // a start line this far behind the car is the one it is staged on
constexpr double kMovingMps = 0.5;    // slower than this, the car is standing: its odometer holds

// The points of a polyline every `spacing` of its length, from its start to its end
std::vector<Point> resample(const std::vector<Point>& line, double spacing) {
  std::vector<Point> out{line.front()};
  double next = spacing, walked = 0;
  for (size_t i = 1; i < line.size(); ++i) {
    const double len = norm(line[i] - line[i - 1]);
    while (walked + len >= next) {
      out.push_back(line[i - 1] + ((next - walked) / len) * (line[i] - line[i - 1]));
      next += spacing;
    }
    walked += len;
  }
  if (norm(out.back() - line.back()) > 0.25 * spacing) {
    out.push_back(line.back());
  }
  return out;
}

// A Gaussian in the index, the ends reflected through their points so the line keeps going the
// way it was going (a mean would pull them in)
std::vector<Point> smooth(const std::vector<Point>& line, double sigma_samples) {
  const int n = int(line.size());
  const int radius = std::max(1, int(std::ceil(3 * sigma_samples)));
  std::vector<double> w(size_t(2 * radius + 1));
  double total = 0;
  for (int k = -radius; k <= radius; ++k) {
    w[size_t(k + radius)] = std::exp(-0.5 * k * k / (sigma_samples * sigma_samples));
    total += w[size_t(k + radius)];
  }
  const auto at = [&](int i) {
    if (i < 0) {
      const int j = std::min(-i, n - 1);
      return 2.0 * line.front() - line[size_t(j)];
    }
    if (i >= n) {
      const int j = std::max(2 * (n - 1) - i, 0);
      return 2.0 * line.back() - line[size_t(j)];
    }
    return line[size_t(i)];
  };
  std::vector<Point> out(line.size());
  for (int i = 0; i < n; ++i) {
    Point sum{0, 0};
    for (int k = -radius; k <= radius; ++k) {
      sum = sum + (w[size_t(k + radius)] / total) * at(i + k);
    }
    out[size_t(i)] = sum;
  }
  return out;
}

}  // namespace

std::vector<double> speed_profile(const std::vector<double>& s, const std::vector<double>& curvature,
                                  double v0, size_t stop_at, const PlannerConfig& c, size_t creep_from) {
  const size_t n = s.size();
  std::vector<double> v(n);
  // What the curvature allows: over a metre or two either way, so a corner is braked for
  // before it, and the line's noise doesn't make a corner of a straight
  for (size_t i = 0; i < n; ++i) {
    double k = 0;
    for (size_t j = i > 4 ? i - 4 : 0; j < std::min(n, i + 5); ++j) {
      k = std::max(k, std::abs(curvature[j]));
    }
    v[i] = std::min(c.speed_max, std::sqrt(c.lateral_accel / std::max(k, 1e-3)));
    if (i >= creep_from) {
      v[i] = std::min(v[i], c.creep_speed);
    }
  }
  v[0] = std::min(v[0], std::max(v0, 1.5));
  for (size_t i = 1; i < n; ++i) {
    v[i] = std::min(v[i], std::sqrt(v[i - 1] * v[i - 1] + 2 * c.accel * (s[i] - s[i - 1])));
  }
  stop_at = std::min(stop_at, n - 1);
  for (size_t i = stop_at; i < n; ++i) {
    v[i] = 0;
  }
  for (size_t i = stop_at; i-- > 0;) {
    v[i] = std::min(v[i], std::sqrt(v[i + 1] * v[i + 1] + 2 * c.brake * (s[i + 1] - s[i])));
  }
  return v;
}

void Planner::find_start_line(const std::vector<MapCone>& cones, const CarState& car) {
  // The large orange cones, in clusters (the line may be two cones deep each side)
  std::vector<Point> orange;
  for (const auto& c : cones) {
    if (c.colour == Colour::kOrangeLarge) {
      orange.push_back({c.x, c.y});
    }
  }
  std::vector<int> label(orange.size(), -1);
  int clusters = 0;
  for (size_t i = 0; i < orange.size(); ++i) {
    if (label[i] >= 0) {
      continue;
    }
    std::vector<size_t> stack{i};
    label[i] = clusters;
    while (!stack.empty()) {
      const size_t a = stack.back();
      stack.pop_back();
      for (size_t b = 0; b < orange.size(); ++b) {
        if (label[b] < 0 && norm(orange[a] - orange[b]) <= config_.line_cluster_m) {
          label[b] = clusters;
          stack.push_back(b);
        }
      }
    }
    ++clusters;
  }
  std::vector<Point> centre(size_t(clusters), Point{0, 0});
  std::vector<int> count(size_t(clusters), 0);
  for (size_t i = 0; i < orange.size(); ++i) {
    centre[size_t(label[i])] = centre[size_t(label[i])] + orange[i];
    ++count[size_t(label[i])];
  }
  for (size_t k = 0; k < centre.size(); ++k) {
    centre[k] = (1.0 / count[k]) * centre[k];
  }
  const Point heading{std::cos(car.yaw), std::sin(car.yaw)};
  const Point at{car.x, car.y};
  double best = INFINITY;
  for (size_t a = 0; a < centre.size(); ++a) {
    for (size_t b = a + 1; b < centre.size(); ++b) {
      const double gap = norm(centre[a] - centre[b]);
      if (gap < config_.line_min_m || gap > config_.line_max_m) {
        continue;
      }
      const Point middle = 0.5 * (centre[a] + centre[b]);
      const double ahead = dot(middle - at, heading);
      // The line is ahead of the car at the start, or the car is staged on it or just past
      if (ahead < -kStagedPastM || norm(middle - at) >= best) {
        continue;
      }
      best = norm(middle - at);
      line_x_ = middle.first;
      line_y_ = middle.second;
      const Point across = (1 / gap) * (centre[b] - centre[a]);
      across_x_ = across.first;
      across_y_ = across.second;
      // The way through: across turned a quarter, to the side the car faces
      Point along{-across.second, across.first};
      if (dot(along, heading) < 0) {
        along = -1.0 * along;
      }
      along_x_ = along.first;
      along_y_ = along.second;
      if (!have_line_) {
        armed_ = true;  // the car is before it, or it is staged on it: its first crossing counts
      }
      have_line_ = true;
    }
  }
}

void Planner::follow_car(const CarState& car) {
  const double g = (car.x - line_x_) * along_x_ + (car.y - line_y_) * along_y_;
  const double lat = (car.x - line_x_) * across_x_ + (car.y - line_y_) * across_y_;
  if (g < -0.3) {
    armed_ = true;
  }
  if (armed_ && g >= 0 && std::abs(lat) < 0.5 * config_.line_max_m) {
    ++crossings_;
    armed_ = false;
  }
  last_g_ = g;
}

std::vector<Point> Planner::walk(const std::vector<MapCone>& cones, const CarState& car) {
  const Point at{car.x, car.y};
  std::vector<Point> blue, yellow;
  for (const auto& c : cones) {
    if (norm(Point{c.x, c.y} - at) > config_.near_m) {
      continue;
    }
    if (c.colour == Colour::kBlue) {
      blue.push_back({c.x, c.y});
    } else if (c.colour == Colour::kYellow) {
      yellow.push_back({c.x, c.y});
    }
  }
  std::vector<Gate> gates;
  for (const auto& b : blue) {
    for (const auto& y : yellow) {
      const double gap = norm(b - y);
      if (gap < config_.gate_min_m || gap > config_.gate_max_m) {
        continue;
      }
      // Blue is on the left: forward is the quarter turn clockwise of yellow to blue
      const Point left = (1 / gap) * (b - y);
      gates.push_back({0.5 * (b + y), {left.second, -left.first}, b - y});
    }
  }

  const double cos_turn = std::cos(config_.max_turn_deg * kDeg);
  Point dir{std::cos(car.yaw), std::sin(car.yaw)};
  Point p = at - config_.behind_m * dir;
  std::vector<Point> out;
  double walked = 0;
  while (walked < config_.horizon_m + config_.behind_m) {
    const Gate* best = nullptr;
    double best_cost = INFINITY;
    for (const auto& g : gates) {
      const Point v = g.middle - p;
      const double dist = norm(v), ahead = dot(v, dir);
      if (ahead < config_.min_step_m || dist > config_.max_step_m || ahead < cos_turn * dist ||
          dot(g.forward, dir) < cos_turn) {
        continue;
      }
      const double cost = dist + config_.lateral_weight * std::abs(cross(dir, v));
      if (cost < best_cost) {
        best_cost = cost;
        best = &g;
      }
    }
    Point middle;
    if (best != nullptr) {
      middle = best->middle;
      last_width_ = std::abs(cross(dir, best->across));  // the track's width, across the way it goes
    } else {
      // No gate: one side's cones are missing for a stretch. Go on by the cones of the other, at
      // the track's width from them (the cone's side is blue on the left, yellow on the right)
      const double width = std::clamp(last_width_ > 0 ? last_width_ : config_.track_width_m, 3.0, 6.0);
      const Point left{-dir.second, dir.first};
      double best_half = INFINITY;
      for (const auto& c : cones) {
        if ((c.colour != Colour::kBlue && c.colour != Colour::kYellow) ||
            norm(Point{c.x, c.y} - at) > config_.near_m) {
          continue;
        }
        const Point m = Point{c.x, c.y} + (c.colour == Colour::kBlue ? -0.5 * width : 0.5 * width) * left;
        const Point v = m - p;
        const double dist = norm(v), ahead = dot(v, dir);
        if (ahead < config_.min_step_m || dist > config_.max_step_m || ahead < cos_turn * dist) {
          continue;
        }
        const double cost = dist + config_.lateral_weight * std::abs(cross(dir, v));
        if (cost < best_half) {
          best_half = cost;
          middle = m;
        }
      }
      if (best_half == INFINITY) {
        break;
      }
    }
    const Point v = middle - p;
    out.push_back(middle);
    walked += norm(v);
    const Point turned = 0.5 * dir + (0.5 / norm(v)) * v;
    dir = (1 / norm(turned)) * turned;
    p = middle;
  }
  return out;
}

PlannedLine Planner::plan(const std::vector<MapCone>& cones, const CarState& car) {
  PlannedLine out;
  // How far the car has driven since it was staged (the first pose with cones in the map). Only
  // while it moves: the estimate's noise at a standstill would add up to the virtual line's 30 m
  // in a few minutes of waiting, and put a finish under a car that never left
  double moved = 0;
  if (!cones.empty()) {
    if (!have_start_) {
      have_start_ = true;
      start_x_ = car.x;
      start_y_ = car.y;
      start_yaw_ = car.yaw;
    } else if (std::abs(car.vx) > kMovingMps) {
      moved = std::hypot(car.x - last_x_, car.y - last_y_);
      odometer_ += moved;
    }
    last_x_ = car.x;
    last_y_ = car.y;
  }
  if (!have_line_ || (crossings_ == 0 && !virtual_)) {
    find_start_line(cones, car);  // and again as more of its cones are confirmed, till it is crossed
  }
  if (!have_line_ && have_start_ && odometer_ >= config_.virtual_after_m) {
    // No large orange line was ever mapped: the staging pose is the line, and the car has left it
    virtual_ = have_line_ = true;
    line_x_ = start_x_;
    line_y_ = start_y_;
    along_x_ = std::cos(start_yaw_);
    along_y_ = std::sin(start_yaw_);
    across_x_ = -along_y_;
    across_y_ = along_x_;
    crossings_ = 1;
    armed_ = false;
  }
  if (have_line_) {
    follow_car(car);
  }

  auto middles = walk(cones, car);
  const bool real_gates = !middles.empty();
  const Point at{car.x, car.y};
  const Point dir{std::cos(car.yaw), std::sin(car.yaw)};
  // No gates at all, having had them: straight on, at a creep, for a gap in what it sees
  const bool can_creep = had_line_ && crossings_ < 2 && blind_m_ < config_.creep_max_m;
  if (middles.empty() && !can_creep) {
    return out;
  }
  // The line starts at the car if the first gate is not near it: the start, before any cones
  if (middles.empty() || dot(middles.front() - at, dir) > 2.0) {
    middles.insert(middles.begin(), at);
  }
  if (can_creep && dot(middles.back() - at, dir) < 1.0) {
    middles.push_back(at + 2.0 * dir);  // the last gate is behind the car: on from the car
  }
  if (middles.size() < 2) {
    return out;
  }
  auto line = smooth(resample(middles, config_.spacing_m), config_.smooth_sigma_m / config_.spacing_m);
  const size_t n = line.size();
  if (n < 4) {
    return out;
  }
  out.s.resize(n);
  out.x.resize(n);
  out.y.resize(n);
  out.heading.resize(n);
  out.curvature.resize(n);
  for (size_t i = 0; i < n; ++i) {
    out.x[i] = line[i].first;
    out.y[i] = line[i].second;
    out.s[i] = i == 0 ? 0 : out.s[i - 1] + norm(line[i] - line[i - 1]);
  }
  double previous = 0;
  for (size_t i = 0; i < n; ++i) {
    const size_t a = i > 0 ? i - 1 : i, b = i + 1 < n ? i + 1 : i;
    double h = std::atan2(out.y[b] - out.y[a], out.x[b] - out.x[a]);
    if (i > 0) {
      h = previous + std::remainder(h - previous, 2 * std::numbers::pi);  // unwrapped
    }
    out.heading[i] = previous = h;
  }
  const size_t k = std::max<size_t>(1, size_t(std::lround(1.5 / config_.spacing_m)));
  for (size_t i = 0; i < n; ++i) {
    const size_t a = i > k ? i - k : 0, b = std::min(n - 1, i + k);
    out.curvature[i] = b > a ? (out.heading[b] - out.heading[a]) / (out.s[b] - out.s[a]) : 0;
  }

  // The finish: where the line next crosses the start line, ahead of the car
  size_t car_i = 0;
  double nearest = INFINITY;
  for (size_t i = 0; i < n; ++i) {
    const double d = std::hypot(out.x[i] - car.x, out.y[i] - car.y);
    if (d < nearest) {
      nearest = d;
      car_i = i;
    }
  }
  size_t stop_at = n - 1;
  if (have_line_ && crossings_ < 2) {
    const int skip = crossings_ >= 1 ? 0 : 1;
    int seen = 0;
    for (size_t i = std::max<size_t>(car_i, 1) - 1; i + 1 < n; ++i) {
      const double g0 = (out.x[i] - line_x_) * along_x_ + (out.y[i] - line_y_) * along_y_;
      const double g1 = (out.x[i + 1] - line_x_) * along_x_ + (out.y[i + 1] - line_y_) * along_y_;
      const double lat = (out.x[i] - line_x_) * across_x_ + (out.y[i] - line_y_) * across_y_;
      if (g0 < 0 && g1 >= 0 && std::abs(lat) < 0.5 * config_.line_max_m && i + 1 > car_i) {
        if (seen++ == skip) {
          out.s_finish = out.s[i] + (out.s[i + 1] - out.s[i]) * (-g0 / (g1 - g0));
          break;
        }
      }
    }
  }
  if (out.s_finish >= 0) {
    // Stop stop_after_m past it, extending the line straight on if the cones end short of that
    const double s_stop = out.s_finish + config_.stop_after_m;
    while (out.s.back() < s_stop) {
      const double h = out.heading.back();
      out.s.push_back(out.s.back() + config_.spacing_m);
      out.x.push_back(out.x.back() + config_.spacing_m * std::cos(h));
      out.y.push_back(out.y.back() + config_.spacing_m * std::sin(h));
      out.heading.push_back(h);
      out.curvature.push_back(0);
    }
    const size_t m = size_t(std::lower_bound(out.s.begin(), out.s.end(), s_stop) - out.s.begin());
    stop_at = m;
    out.s_stop = out.s[m];
    stop_x_ = out.x[m];
    stop_y_ = out.y[m];
    have_stop_ = true;
  } else if (crossings_ >= 2 && have_stop_) {
    // Past the finish, the line is no longer on the walk, but where to stop was set
    double closest = INFINITY;
    for (size_t i = 0; i < out.s.size(); ++i) {
      const double d = std::hypot(out.x[i] - stop_x_, out.y[i] - stop_y_);
      if (d < closest) {
        closest = d;
        stop_at = i;
      }
    }
    out.s_stop = out.s[stop_at];
  }
  size_t creep_from = SIZE_MAX;
  if (out.s_stop < 0 && !(crossings_ >= 2 && have_stop_)) {
    // Not stopping for the finish. A line short of what the car can stop in is a gap in the cones
    // (or the map's edge): it goes straight on, slowly, rather than stop dead; for so long
    const double remaining = out.s.back() - out.s[car_i];
    if (remaining >= config_.creep_trigger_m) {
      blind_m_ = 0;
    } else if (can_creep) {
      blind_m_ += moved;
      creep_from = out.s.size();
      const size_t steps = size_t(config_.creep_extend_m / config_.spacing_m);
      for (size_t i = 0; i < steps; ++i) {
        const double h = out.heading.back();
        out.s.push_back(out.s.back() + config_.spacing_m);
        out.x.push_back(out.x.back() + config_.spacing_m * std::cos(h));
        out.y.push_back(out.y.back() + config_.spacing_m * std::sin(h));
        out.heading.push_back(h);
        out.curvature.push_back(0);
      }
      stop_at = out.s.size() - 1;
    }
  }
  if (real_gates) {
    had_line_ = true;
  }
  if (out.s_stop >= 0) {
    // Nothing past where it stops
    const size_t keep = std::min(out.s.size(), stop_at + 7);
    for (auto* v : {&out.s, &out.x, &out.y, &out.heading, &out.curvature}) {
      v->resize(keep);
    }
  }
  out.speed = speed_profile(out.s, out.curvature, car.vx, stop_at, config_, creep_from);
  out.a_target.assign(out.s.size(), 0);
  for (size_t i = 0; i + 1 < out.s.size(); ++i) {
    out.a_target[i] =
        (out.speed[i + 1] * out.speed[i + 1] - out.speed[i] * out.speed[i]) / (2 * (out.s[i + 1] - out.s[i]));
  }
  if (out.s_stop < 0) {
    out.s_stop = out.s.back();
  }
  return out;
}

}  // namespace ksu_autonomy
