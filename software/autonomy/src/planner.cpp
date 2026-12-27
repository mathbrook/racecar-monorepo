#include "ksu_autonomy/planner.hpp"

#include <algorithm>
#include <array>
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
constexpr double kStagedPastM = 3.0;      // a start line this far behind the car is the one it is staged on
constexpr double kVirtualCaptureM = 3.0;  // the virtual line is across the gates seen within this of staging
constexpr double kProgressM = 1.0;        // the real line's end moves on this much: blind driving restarts
constexpr double kCurvatureSpanM = 5.0;   // the creep's curvature is the line's over this much of its end
constexpr double kPastEndM = 15.0;  // an orange line this far past the walk's ends is judged by its direction
constexpr double kMovingMps = 0.5;  // slower than this, the car is standing: its odometer holds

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

// The way a chain of cones of one colour goes at cone i, forward: from its nearest two of the
// same colour (the walk's direction if it is alone), so a cone's side is the chain's normal
Point chain_tangent(const std::vector<MapCone>& cones, size_t i, Point forward) {
  double d1 = 9, d2 = 9;
  Point v1{0, 0}, v2{0, 0};
  bool have1 = false, have2 = false;
  for (size_t j = 0; j < cones.size(); ++j) {
    if (j == i || cones[j].colour != cones[i].colour) {
      continue;
    }
    Point v{cones[j].x - cones[i].x, cones[j].y - cones[i].y};
    const double d = norm(v);
    if (d < 1e-6 || d >= d2) {
      continue;
    }
    if (dot(v, forward) < 0) {
      v = -1.0 * v;
    }
    v = (1 / d) * v;
    if (d < d1) {
      d2 = d1, v2 = v1, have2 = have1;
      d1 = d, v1 = v, have1 = true;
    } else {
      d2 = d, v2 = v, have2 = true;
    }
  }
  Point t = (have1 ? v1 : forward) + (have2 ? v2 : Point{0, 0});
  const double n = norm(t);
  return n > 0.3 ? (1 / n) * t : forward;
}

// Moves the line off each obstacle nearer than `clearance`, sideways, to the side it isn't on,
// by what is missing (at most 1.2 m), tapering to nothing over `window` metres either way. The
// side chosen for an obstacle is kept (`memory`: x, y, the shift's side) while the obstacle is
// still on the other side of the line, so noise on a stray at the line can't swing it from one
// side to the other. Nothing moves at the car (`at`) or behind it: the shift grows over the first
// metre ahead of it, and an obstacle behind it is passed
void keep_clear(std::vector<Point>& line, const std::vector<Point>& obstacles, double clearance,
                double window, double spacing, Point at, std::vector<std::array<double, 3>>& memory) {
  const size_t n = line.size();
  if (n < 2) {
    return;
  }
  size_t car_i = 0;
  double car_d = INFINITY;
  for (size_t i = 0; i < n; ++i) {
    if (norm(line[i] - at) < car_d) {
      car_d = norm(line[i] - at);
      car_i = i;
    }
  }
  std::vector<std::array<double, 3>> kept;
  for (const auto& o : obstacles) {
    size_t i_at = 0;
    double nearest = INFINITY;
    for (size_t i = 0; i < n; ++i) {
      const double d = norm(line[i] - o);
      if (d < nearest) {
        nearest = d;
        i_at = i;
      }
    }
    if (nearest >= clearance || i_at <= car_i) {
      continue;
    }
    Point tangent = line[std::min(i_at + 1, n - 1)] - line[i_at > 0 ? i_at - 1 : 0];
    if (norm(tangent) < 1e-9) {
      continue;
    }
    tangent = (1 / norm(tangent)) * tangent;
    const double side = cross(tangent, o - line[i_at]);  // > 0: the obstacle is on the left
    const double need = std::min(1.2, clearance + 0.1 - std::abs(side));
    if (need <= 0) {
      continue;
    }
    double dir = side >= 0 ? -1.0 : 1.0;  // the shift's side: -1 to the right
    for (const auto& m : memory) {
      if (std::hypot(m[0] - o.first, m[1] - o.second) < 0.4) {
        // Kept, unless the obstacle is now plainly on the side the shift goes to
        dir = (std::abs(side) > 0.3 && (side < 0) == (m[2] < 0)) ? dir : m[2];
        break;
      }
    }
    kept.push_back({o.first, o.second, dir});
    const Point shift = (dir * need) * Point{-tangent.second, tangent.first};
    for (size_t j = car_i + 1; j < n; ++j) {
      const double t = std::abs(double(j) - double(i_at)) * spacing;
      if (t < window) {
        const double w = std::pow(std::cos(0.5 * std::numbers::pi * t / window), 2) *
                         std::min(1.0, double(j - car_i) * spacing);
        line[j] = line[j] + w * shift;
      }
    }
  }
  memory = kept;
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

// Whether a line across at `middle`, `along` the way through it, is on the track the walk makes:
// its middle on the walk and across it (at the walk's ends too: the line is tried again as the
// walk grows). With no walk at all there is nothing to tell by, and it is
bool Planner::on_walk(const std::vector<Point>& middles, Point middle, Point along) const {
  if (middles.size() < 2) {
    return true;
  }
  double best = INFINITY;
  size_t at = 0;
  for (size_t i = 0; i + 1 < middles.size(); ++i) {
    const Point seg = middles[i + 1] - middles[i];
    const double len2 = dot(seg, seg);
    // The walk's ends go on straight for a while: a line just past one is still on the track
    const double len = std::sqrt(len2);
    const double t_lo = i == 0 && len > 0 ? -kPastEndM / len : 0;
    const double t_hi = i + 2 == middles.size() && len > 0 ? 1 + kPastEndM / len : 1;
    const double t = len2 > 0 ? std::clamp(dot(middle - middles[i], seg) / len2, t_lo, t_hi) : 0;
    const double d = norm(middle - (middles[i] + t * seg));
    if (d < best) {
      best = d;
      at = i;
    }
  }
  const Point seg = middles[at + 1] - middles[at];
  const double len = norm(seg);
  return best <= config_.line_on_track_m && len > 0 &&
         std::abs(dot(along, seg)) >= len * std::cos(config_.line_angle_deg * kDeg);
}

void Planner::find_start_line(const std::vector<MapCone>& cones, const CarState& car,
                              const std::vector<Point>& middles) {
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
  bool found = false;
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
      const Point across = (1 / gap) * (centre[b] - centre[a]);
      // The way through: across turned a quarter, to the side the car faces
      Point along{-across.second, across.first};
      if (dot(along, heading) < 0) {
        along = -1.0 * along;
      }
      if (!on_walk(middles, middle, along)) {
        continue;  // a stray pair: off the track the gates make, or along it
      }
      best = norm(middle - at);
      line_x_ = middle.first;
      line_y_ = middle.second;
      across_x_ = across.first;
      across_y_ = across.second;
      along_x_ = along.first;
      along_y_ = along.second;
      if (!have_line_) {
        armed_ = true;  // the car is before it, or it is staged on it: its first crossing counts
      }
      have_line_ = true;
      found = true;
    }
  }
  if (found && virtual_) {
    // A real line, confirmed after the virtual one was set and before the car is back across it:
    // it is the finish (the car has left the start already)
    virtual_ = false;
    armed_ = false;
  }
}

// The virtual line: across the track at the first gate by the staging pose, so a car staged off
// the middle or yawed still crosses it; the pose itself if the gates aren't seen
void Planner::set_virtual_line(const CarState& staged, const std::vector<Point>& middles) {
  vl_x_ = staged.x;
  vl_y_ = staged.y;
  vl_ax_ = std::cos(staged.yaw);
  vl_ay_ = std::sin(staged.yaw);
  const Point at{staged.x, staged.y};
  double best = config_.virtual_gate_m;
  for (size_t i = 0; i + 1 < middles.size(); ++i) {
    const Point seg = middles[i + 1] - middles[i];
    const double len2 = dot(seg, seg);
    if (len2 <= 0) {
      continue;
    }
    const double t = std::clamp(dot(at - middles[i], seg) / len2, 0.0, 1.0);
    const Point on = middles[i] + t * seg;
    if (norm(on - at) < best) {
      best = norm(on - at);
      Point along = (1 / std::sqrt(len2)) * seg;
      if (dot(along, Point{vl_ax_, vl_ay_}) < 0) {
        along = -1.0 * along;
      }
      vl_x_ = on.first;
      vl_y_ = on.second;
      vl_ax_ = along.first;
      vl_ay_ = along.second;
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
  std::vector<size_t> blue, yellow;
  for (size_t i = 0; i < cones.size(); ++i) {
    const auto& c = cones[i];
    if (norm(Point{c.x, c.y} - at) > config_.near_m) {
      continue;
    }
    if (c.colour == Colour::kBlue) {
      blue.push_back(i);
    } else if (c.colour == Colour::kYellow) {
      yellow.push_back(i);
    }
  }
  struct Candidate {
    Gate gate;
    size_t blue, yellow;
  };
  std::vector<Candidate> gates;
  for (const size_t bi : blue) {
    for (const size_t yi : yellow) {
      const Point b{cones[bi].x, cones[bi].y}, y{cones[yi].x, cones[yi].y};
      const double gap = norm(b - y);
      if (gap < config_.gate_min_m || gap > config_.gate_max_m) {
        continue;
      }
      // Blue is on the left: forward is the quarter turn clockwise of yellow to blue
      const Point left = (1 / gap) * (b - y);
      gates.push_back({{0.5 * (b + y), {left.second, -left.first}, b - y}, bi, yi});
    }
  }

  used_.assign(cones.size(), 0);
  const double cos_turn = std::cos(config_.max_turn_deg * kDeg);
  const double cos_skew = std::cos(config_.gate_skew_deg * kDeg);
  const double cos_straight = std::cos(20 * kDeg);
  Point dir{std::cos(car.yaw), std::sin(car.yaw)};
  Point p = at - config_.behind_m * dir;
  std::vector<Point> out;
  double walked = 0;
  double ref_width = near_width_;  // the width the next gate is held to: the last one's
  int side = -1;                   // the colour the walk is going on by, in a gap: 0 blue, 1 yellow
  bool have_near = false;
  while (walked < config_.horizon_m + config_.behind_m) {
    // The best well-formed gate ahead (its cost lower the nearer and the straighter on), among
    // those about as wide as the last. If none is, the track may have changed width: then a gate
    // that two others of about its own width stand by (a stray's pair has no such company)
    const Candidate* best = nullptr;
    double best_cost = INFINITY;
    std::vector<std::pair<const Candidate*, double>> formed;
    for (const auto& cand : gates) {
      const Gate& g = cand.gate;
      const Point v = g.middle - p;
      const double dist = norm(v), ahead = dot(v, dir);
      if (ahead < config_.min_step_m || dist > config_.max_step_m || ahead < cos_turn * dist) {
        continue;
      }
      if (dot(g.forward, dir) < cos_skew) {
        continue;
      }
      const double cost = dist + config_.lateral_weight * std::abs(cross(dir, v));
      formed.push_back({&cand, cost});
      const double width = norm(g.across);  // the gate's own, not foreshortened by the car's yaw
      if (ref_width > 0 && std::abs(width - ref_width) > config_.gate_width_tol * ref_width) {
        continue;
      }
      if (cost < best_cost) {
        best_cost = cost;
        best = &cand;
      }
    }
    if (best == nullptr) {
      for (const auto& [cand, cost] : formed) {
        const double width = norm(cand->gate.across);
        int company = 0;
        for (const auto& other : gates) {
          if (other.blue != cand->blue && other.yellow != cand->yellow &&
              std::abs(norm(other.gate.across) - width) <= config_.gate_width_tol * width &&
              norm(other.gate.middle - cand->gate.middle) < 10.0) {
            ++company;
          }
        }
        // and it is straight across the track, not a diagonal between two cones of a gap
        if (company >= 2 && dot(cand->gate.forward, dir) >= cos_straight && cost < best_cost) {
          best_cost = cost;
          best = cand;
        }
      }
    }
    Point middle;
    if (best != nullptr) {
      middle = best->gate.middle;
      ref_width = last_width_ = norm(best->gate.across);
      used_[best->blue] = used_[best->yellow] = 1;
      side = -1;
      if (!have_near) {
        near_width_ = last_width_;
        have_near = true;
      }
    } else {
      // No gate: one side's cones are missing for a stretch. Go on by the cones of the other, at
      // the track's width from them, along the normal of their own chain (the cone's side is
      // blue on the left, yellow on the right). One side at a time: blue- and yellow-derived
      // points don't agree to the centimetre, and alternating would zigzag
      const double width = std::clamp(last_width_ > 0 ? last_width_ : config_.track_width_m, 3.0, 6.0);
      double best_half[2] = {INFINITY, INFINITY};
      Point half_middle[2];
      for (size_t i = 0; i < cones.size(); ++i) {
        const auto& c = cones[i];
        if ((c.colour != Colour::kBlue && c.colour != Colour::kYellow) ||
            norm(Point{c.x, c.y} - at) > config_.near_m) {
          continue;
        }
        const int k = c.colour == Colour::kBlue ? 0 : 1;
        const Point tangent = chain_tangent(cones, i, dir);
        const Point left{-tangent.second, tangent.first};
        const Point m = Point{c.x, c.y} + (k == 0 ? -0.5 * width : 0.5 * width) * left;
        const Point v = m - p;
        const double dist = norm(v), ahead = dot(v, dir);
        if (ahead < config_.min_step_m || dist > config_.max_step_m || ahead < cos_turn * dist) {
          continue;
        }
        const double cost = dist + config_.lateral_weight * std::abs(cross(dir, v));
        if (cost < best_half[k]) {
          best_half[k] = cost;
          half_middle[k] = m;
        }
      }
      int pick = best_half[0] <= best_half[1] ? 0 : 1;
      if (side >= 0 && best_half[side] < INFINITY) {
        pick = side;
      }
      if (best_half[pick] == INFINITY) {
        break;
      }
      side = pick;
      middle = half_middle[pick];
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
  auto middles = walk(cones, car);
  const bool real_gates = !middles.empty();
  const CarState staged{start_x_, start_y_, start_yaw_, 0};
  if (have_start_ && !have_vline_ && real_gates && odometer_ <= kVirtualCaptureM) {
    set_virtual_line(staged, middles);  // before the car has gone far, its gates are by the pose
    have_vline_ = true;
  }
  // The real line is looked for until it is crossed (and refined as more of its cones are
  // confirmed), and while the virtual one is the line, until the car is back across that
  if (!have_line_ || (crossings_ == 0 && !virtual_) || (virtual_ && crossings_ == 1)) {
    find_start_line(cones, car, middles);
  }
  if (!have_line_ && have_start_ && odometer_ >= config_.virtual_after_m) {
    // No large orange line was ever mapped: the staging pose is the line, and the car has left it
    if (!have_vline_) {
      set_virtual_line(staged, {});
    }
    virtual_ = have_line_ = true;
    line_x_ = vl_x_;
    line_y_ = vl_y_;
    along_x_ = vl_ax_;
    along_y_ = vl_ay_;
    across_x_ = -along_y_;
    across_y_ = along_x_;
    crossings_ = 1;
    armed_ = false;
  }
  if (have_line_) {
    follow_car(car);
  }

  const Point at{car.x, car.y};
  const Point dir{std::cos(car.yaw), std::sin(car.yaw)};
  if (real_gates) {
    // Any progress of the real line (its end 1 m on, the way it was going) is not blind driving,
    // however short each stretch of it is
    const Point end = middles.back();
    Point tangent = dir;
    if (middles.size() >= 2 && norm(end - middles[middles.size() - 2]) > 1e-6) {
      tangent = (1 / norm(end - middles[middles.size() - 2])) * (end - middles[middles.size() - 2]);
    }
    if (!have_end_ || dot(end - Point{end_x_, end_y_}, Point{end_dx_, end_dy_}) >= kProgressM) {
      have_end_ = true;
      end_x_ = end.first;
      end_y_ = end.second;
      end_dx_ = tangent.first;
      end_dy_ = tangent.second;
      blind_m_ = 0;
    }
  }
  if (real_gates && middles.size() >= 3) {
    // The curvature the real line ends with, for the creep to go on at: the circle through its
    // end and the points 5 and 10 m back along it (or half and all of what there is), from its gates (the
    // smoothed line's own end is flattened by the smoothing, and the gates between are uneven)
    const auto back = [&](double dist) {
      double left = dist;
      for (size_t i = middles.size() - 1; i > 0; --i) {
        const double len = norm(middles[i] - middles[i - 1]);
        if (len >= left) {
          return middles[i] + (left / len) * (middles[i - 1] - middles[i]);
        }
        left -= len;
      }
      return middles.front();
    };
    double total = 0;
    for (size_t i = 1; i < middles.size(); ++i) {
      total += norm(middles[i] - middles[i - 1]);
    }
    const double span = std::min(kCurvatureSpanM, 0.5 * total);
    const Point c = middles.back(), b = back(span), a = back(2 * span);
    const double ab = norm(b - a), bc = norm(c - b), ca = norm(a - c);
    if (ab > 0.8 && bc > 0.8 && ca > 1.6) {
      const double k = 2 * cross(b - a, c - b) / (ab * bc * ca);
      last_curv_ = std::clamp(k, -config_.creep_max_curvature, config_.creep_max_curvature);
    }
  }
  // No gates at all, having had them: on, at a creep, for a gap in what it sees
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
  if (middles.size() < 2 && can_creep) {
    // One gate left ahead, the rest a gap: from the car to it, and on
    middles.insert(middles.begin(), at);
    middles.push_back(middles.back() + 2.0 * dir);
  }
  if (middles.size() < 2) {
    return out;
  }
  auto line = smooth(resample(middles, config_.spacing_m), config_.smooth_sigma_m / config_.spacing_m);
  if (real_gates) {
    // The cones no gate went through are obstacles (the start line's cones are what it crosses)
    std::vector<Point> obstacles;
    for (size_t i = 0; i < cones.size(); ++i) {
      if (!used_[i] && cones[i].colour != Colour::kOrangeLarge &&
          norm(Point{cones[i].x, cones[i].y} - at) <= config_.near_m) {
        obstacles.push_back({cones[i].x, cones[i].y});
      }
    }
    keep_clear(line, obstacles, config_.clearance_m, config_.clearance_window_m, config_.spacing_m, at,
               shifts_);
  }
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
      // A creep that stands still (blocked, or the car won't go) times out, so it can't hang
      if (std::abs(car.vx) > kMovingMps || car.t <= 0) {
        stalled_since_ = -1;
      } else if (stalled_since_ < 0) {
        stalled_since_ = car.t;
      } else if (car.t - stalled_since_ > config_.creep_stall_s) {
        blind_m_ = config_.creep_max_m;
      }
      creep_from = out.s.size();
      const Point start{out.x.back(), out.y.back()};
      const Point start_dir{std::cos(out.heading.back()), std::sin(out.heading.back())};
      // On at the curvature the line had, not straight (a hairpin's end is not a straight), and
      // short of a mapped cone in the way
      const double k = last_curv_;
      const size_t steps = size_t(config_.creep_extend_m / config_.spacing_m);
      size_t added = 0;
      for (size_t i = 0; i < steps; ++i) {
        const double h = out.heading.back() + 0.5 * k * config_.spacing_m;
        const Point next{out.x.back() + config_.spacing_m * std::cos(h),
                         out.y.back() + config_.spacing_m * std::sin(h)};
        bool blocked = false;
        for (const auto& c : cones) {
          // A cone ahead of where the creep starts, within the car's half-width and a margin
          const Point v = Point{c.x, c.y} - start;
          blocked |= dot(v, start_dir) > 0 && norm(Point{c.x, c.y} - next) < config_.creep_clear_m;
        }
        if (blocked) {
          break;
        }
        out.s.push_back(out.s.back() + config_.spacing_m);
        out.x.push_back(next.first);
        out.y.push_back(next.second);
        out.heading.push_back(out.heading.back() + k * config_.spacing_m);
        out.curvature.push_back(k);
        ++added;
      }
      // Stopped a metre before what blocks it
      stop_at = out.s.size() - 1 - (added < steps ? std::min<size_t>(2, added) : 0);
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
