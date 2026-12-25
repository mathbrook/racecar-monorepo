#pragma once

// The planner (sim/AUTONOMY.md, step 3): the line down the middle of a track nobody gave it,
// from the cones the map has so far, laid again as the map grows.
//
// The line. The track's blue cones are on its left and its yellow ones on its right (DD.1.1),
// so a blue cone and a yellow cone a track's width apart are a gate the car goes through, and the
// middle of the pair is on the line. From the car, the planner walks: the next gate is the nearest
// one ahead that the car can turn to, and that faces the way the car is going (a pair across a
// hairpin, whose blue cone is on the wrong side of the yellow one, is skipped). The middles are
// resampled every half metre and smoothed (a Gaussian in arc length), which gives the line its
// heading and curvature. The walk goes as far as there are gates, up to the horizon.
//
// The speed. The lowest of a top speed and what the line's curvature allows at a lateral
// acceleration, accelerating and braking along it. The line's end isn't known to be the track's:
// it must be able to stop there, so what the car sees is what it can stop in.
//
// The finish. The start line is the first gate of large orange cones the map has (DD.1.1: they
// mark the start, finish and timing lines); an autocross lap ends on the line it starts on. Once
// the car has crossed it, the next time the line is on the walk it is the finish, and the line is
// stopped to stop_after_m beyond it (DD.4.4: the car stops within 30 m).

#include <vector>

#include "ksu_autonomy/cone_mapper.hpp"

namespace ksu_autonomy {

struct PlannerConfig {
  // A gate: a blue and a yellow cone this far apart, m (DD.2.1: a track is at least 3 m wide)
  double gate_min_m = 2.2, gate_max_m = 7.0;
  // The next gate: this far from the last, m, and the most the walk turns to reach it, deg
  double min_step_m = 0.6, max_step_m = 8, max_turn_deg = 60;
  // How much a gate's sideways offset costs against its distance, and the walk's start behind
  // the car, so the line is the track's middle where the car is and not the car's own
  double lateral_weight = 2.0, behind_m = 3.0;
  double horizon_m = 60;  // how far ahead of the car the line is laid
  double near_m = 90;     // the cones considered: within this of the car
  double spacing_m = 0.5, smooth_sigma_m = 1.5;
  // The speed: top, lateral acceleration, accelerating, braking; m/s, m/s^2
  double speed_max = 12, lateral_accel = 5.5, accel = 4.5, brake = 6;
  double stop_after_m = 18;  // from the finish line to where the car stops
  // The start line of large orange cones: the two sides' gaps, m, and what counts as one side
  double line_min_m = 2.5, line_max_m = 9, line_cluster_m = 2.0;
};

struct CarState {
  double x = 0, y = 0, yaw = 0, vx = 0;
};

struct PlannedLine {
  std::vector<double> s, x, y, heading, curvature, speed, a_target;  // a_target: v dv/ds, m/s^2
  double s_finish = -1;  // m along the line to the finish, or -1 while it isn't on it
  double s_stop = -1;    // to where it stops the car, or the line's end
  bool empty() const { return x.size() < 4; }
};

class Planner {
 public:
  explicit Planner(PlannerConfig config = {}) : config_(config) {}

  // The line from the map's cones, for a car in this state. Also follows the car across the
  // start line and the finish
  PlannedLine plan(const std::vector<MapCone>& cones, const CarState& car);

  bool has_start_line() const { return have_line_; }
  // The car has crossed the start line, and then the finish
  bool started() const { return crossings_ >= 1; }
  bool finished_line() const { return crossings_ >= 2; }

 private:
  void find_start_line(const std::vector<MapCone>& cones, const CarState& car);
  void follow_car(const CarState& car);
  std::vector<std::pair<double, double>> walk(const std::vector<MapCone>& cones, const CarState& car) const;

  PlannerConfig config_;
  bool have_line_ = false;
  double line_x_ = 0, line_y_ = 0;    // the start line's middle
  double along_x_ = 1, along_y_ = 0;  // the way the car crosses it
  double across_x_ = 0, across_y_ = 1;
  double last_g_ = 0;
  bool armed_ = false;
  int crossings_ = 0;
  // Where it was last planned to stop, kept for after the car has crossed the finish
  bool have_stop_ = false;
  double stop_x_ = 0, stop_y_ = 0;
};

// The speed along a line (the planner's speed rule, apart from it so it can be tested): the
// lowest of speed_max and what its curvature allows, from the car's speed v0 at the first point,
// accelerating and braking between them, and stopping at the point `stop_at` (or the end).
std::vector<double> speed_profile(const std::vector<double>& s, const std::vector<double>& curvature,
                                  double v0, size_t stop_at, const PlannerConfig& config);

}  // namespace ksu_autonomy
