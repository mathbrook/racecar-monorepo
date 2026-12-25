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
// stopped to stop_after_m beyond it (DD.4.4: the car stops within 30 m). The line is refined as
// more of its cones are confirmed, until the car crosses it; a car staged on it or just past it
// has crossed it. The line must lie across the track the gates make (an orange pair beside it or
// along it is a stray). If no large orange line is mapped (the detector never calls them), the
// line is across the first gate by the staging pose (so a pose off the middle or yawed still
// crosses it): once the car has driven virtual_after_m, it is the line, and the lap ends when
// the car is back (DD.2.1.3: stop in the zone after the finish). A real line confirmed later
// takes over from it until the car is back.
//
// Strays. A cone the gates don't go through is an obstacle, whatever colour it was read as. A
// gate must be as wide as the rules' track (DD.4.4.1) and match the last: about its width, the
// way through it the way the walk goes. The line keeps clearance_m from the others.
//
// Gaps. Where one side's cones are missing, the walk goes on by the cones of the other (one side
// only, at the local normal of its chain), at the track's width from them (the last gate's,
// DD.4.4.1: at least 3 m). Where both are, or the line is short of what the car can stop in, it
// goes on at a creep, at the curvature it had, for up to creep_max_m of blind driving (real
// progress of the line resets that), and stops short of a cone in its way, so the car never
// stops dead for a gap in what it sees.

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "ksu_autonomy/cone_mapper.hpp"

namespace ksu_autonomy {

struct PlannerConfig {
  // A gate: a blue and a yellow cone this far apart, m (DD.2.1: a track is at least 3 m wide)
  // (DD.4.4.1: at least 3 m, less what the map's positions can be off)
  double gate_min_m = 2.7, gate_max_m = 7.0;
  // A gate must be consistent with the last: its width within this share of theirs, and its
  // way through within this of the way the walk goes, deg (a stray read as blue or yellow
  // makes a pair that is too narrow or skewed). Cones the walk doesn't go through are
  // obstacles: the line keeps clearance_m from them, over a window of clearance_window_m
  double gate_width_tol = 0.3, gate_skew_deg = 45;
  double clearance_m = 1.0, clearance_window_m = 4.0;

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
  // No orange line mapped after this much driving, m: the staging pose is the start line
  double virtual_after_m = 30;
  // The orange line must be on the track the gates make: its middle within line_on_track_m of
  // the walk, and across it within line_angle_deg (a stray orange pair beside it is not)
  double line_on_track_m = 1.5, line_angle_deg = 30;
  // The virtual line is across the first gate within this of the staging pose, m
  double virtual_gate_m = 5.0;
  // A gap in the cones: the track's width when no gate has given it, m, and (when what's
  // ahead is shorter than creep_trigger_m) the straight the line is extended by, m, the speed
  // on it, m/s, and the most blind driving that way, m
  double track_width_m = 3.5;
  double creep_trigger_m = 10, creep_extend_m = 6, creep_speed = 2.0, creep_max_m = 20;
  // The creep follows the last line's curvature (at most this, 1/m) and stops this short of a
  // mapped cone, m
  // (the car's half-width and a margin, for cones ahead), and how long a creep may stand still, s
  double creep_max_curvature = 0.3, creep_clear_m = 0.9, creep_stall_s = 15;
};

struct CarState {
  double x = 0, y = 0, yaw = 0, vx = 0;
  double t = 0;  // the clock, s (0 if there isn't one: nothing times out)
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
  // The start line's middle, as mapped so far, and whether it is the staging pose
  double start_line_x() const { return line_x_; }
  double start_line_y() const { return line_y_; }
  bool start_line_virtual() const { return virtual_; }
  // Metres driven on the creep, since the line last had a real length
  double blind_m() const { return blind_m_; }
  // The car has crossed the start line, and then the finish
  bool started() const { return crossings_ >= 1; }
  bool finished_line() const { return crossings_ >= 2; }

 private:
  using Point = std::pair<double, double>;
  void find_start_line(const std::vector<MapCone>& cones, const CarState& car,
                       const std::vector<Point>& middles);
  bool on_walk(const std::vector<Point>& middles, Point middle, Point along) const;
  void set_virtual_line(const CarState& staged, const std::vector<Point>& middles);
  void follow_car(const CarState& car);
  std::vector<Point> walk(const std::vector<MapCone>& cones, const CarState& car);
  std::vector<std::array<double, 3>> shifts_;  // obstacles passed: x, y, the side (-1 right, 1 left)
  double stalled_since_ = -1;                  // when the creep stopped moving, s (-1: moving)
  std::vector<char> used_;  // per cone of the last walk: a member of a gate it went through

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
  // The staging pose (the car's first, with cones in the map) and how far it has driven since
  bool have_start_ = false, virtual_ = false;
  double start_x_ = 0, start_y_ = 0, start_yaw_ = 0, last_x_ = 0, last_y_ = 0, odometer_ = 0;
  double last_width_ = 0;  // the last gate walked through, m
  bool had_line_ = false;
  double blind_m_ = 0;
  // The virtual line (across the first gate by the staging pose, or the staging pose itself)
  bool have_vline_ = false;
  double vl_x_ = 0, vl_y_ = 0, vl_ax_ = 1, vl_ay_ = 0;
  double near_width_ = 0;  // the width of the first gate of the last walk, m
  double last_curv_ = 0;   // the curvature the last real line ended with, 1/m
  // Where the last real walk ended (when it last moved on), and the way it was going
  bool have_end_ = false;
  double end_x_ = 0, end_y_ = 0, end_dx_ = 1, end_dy_ = 0;
};

// The speed along a line (the planner's speed rule, apart from it so it can be tested): the
// lowest of speed_max and what its curvature allows, from the car's speed v0 at the first point,
// accelerating and braking between them, and stopping at the point `stop_at` (or the end).
// From creep_from on it is no faster than config.creep_speed.
std::vector<double> speed_profile(const std::vector<double>& s, const std::vector<double>& curvature,
                                  double v0, size_t stop_at, const PlannerConfig& config,
                                  size_t creep_from = SIZE_MAX);

}  // namespace ksu_autonomy
