#include "ksu_daq/sim/dv_score.hpp"

#include <algorithm>
#include <cmath>

#include <format>

namespace ksu_daq::sim {

namespace {

constexpr double kSearchAheadM = 40;  // how far along the line the car is looked for, each step

const char* status_name(DvStatus s) {
  switch (s) {
    case DvStatus::kOff: return "off";
    case DvStatus::kReady: return "ready";
    case DvStatus::kDriving: return "driving";
    case DvStatus::kEmergency: return "emergency";
    case DvStatus::kFinished: return "finished";
  }
  return "?";
}

}  // namespace

DvScore::DvScore(const Track& track, double half_length, double half_width, double wheel_half_track)
    : track_(track), half_length_(half_length), half_width_(half_width), wheel_half_track_(wheel_half_track) {
  for (const auto& line : track.lines) {
    crossings_s_.insert(crossings_s_.end(), line.s.begin(), line.s.end());
  }
  std::sort(crossings_s_.begin(), crossings_s_.end());
}

void DvScore::cross_lines(double t, double s_after) {
  while (next_crossing_ < crossings_s_.size() && s_after >= crossings_s_[next_crossing_]) {
    crossings_t_.push_back(t);
    ++next_crossing_;
  }
}

void DvScore::step(double t, double x, double y, double psi, double speed, DvStatus status) {
  if (done_) {
    return;
  }
  t_ = t;
  r_.final_status = status;
  if (status == DvStatus::kReady && !r_.ready_after_s) {
    r_.ready_after_s = t;
  }

  // Where the car is along the line: the nearest point, searching forward (skidpad's line
  // passes over itself, lap after lap)
  const auto& tx = track_.x;
  const auto& ts = track_.s;
  const size_t n = tx.size();
  size_t best = i_;
  double best_d = INFINITY;
  for (size_t j = i_; j < n && ts[j] - ts[i_] <= kSearchAheadM; ++j) {
    const double d = std::hypot(tx[j] - x, track_.y[j] - y);
    if (d < best_d) {
      best_d = d;
      best = j;
    }
  }
  i_ = best;
  s_ = ts[i_];
  cross_lines(t, s_);

  if (status == DvStatus::kDriving || status == DvStatus::kFinished || status == DvStatus::kEmergency) {
    // Cones the car's footprint touches
    for (const size_t c : track_.cones_touching(x, y, psi, half_length_, half_width_)) {
      r_.cones.insert(c);
    }
    // Off course: all four wheels past one edge
    const double h = track_.heading[i_];
    const double e = -std::sin(h) * (x - tx[i_]) + std::cos(h) * (y - track_.y[i_]);  // + left
    const bool out = (!track_.w_left.empty() && e - wheel_half_track_ > track_.w_left[i_]) ||
                     (!track_.w_right.empty() && -e - wheel_half_track_ > track_.w_right[i_]);
    if (out && !r_.off_course_at_s) {
      r_.off_course_at_s = s_;
    }
  }

  // The stop: the first standstill past the finish, and how long it takes to be Finished
  if (!stopped_t_ && speed < kStoppedBelow && track_.s_finish >= 0 && s_ > track_.s_finish) {
    stopped_t_ = t;
    r_.stopped_at_m = s_ - track_.s_finish;
  }
  if (stopped_t_ && status == DvStatus::kFinished && !r_.finished_after_stop_s) {
    r_.finished_after_stop_s = t - *stopped_t_;
  }

  // The end: Finished or Emergency for a moment, no Finished in time after stopping, or never
  // Ready
  const bool final = status == DvStatus::kFinished || status == DvStatus::kEmergency;
  if (final && status != last_status_) {
    settled_since_ = t;
  }
  last_status_ = status;
  if ((final && t - settled_since_ >= kSettleS) ||
      (stopped_t_ && t - *stopped_t_ > kFinishedWithinS + kSettleS) ||
      (!r_.ready_after_s && t > kReadyWithinS)) {
    done_ = true;
  }
}

DvScoreResult DvScore::result() const {
  DvScoreResult r = r_;
  const size_t expected = crossings_s_.size();
  if (track_.kind == "skidpad" && crossings_t_.size() >= 2) {
    for (size_t k = 1; k < crossings_t_.size(); ++k) {
      r.lap_times_s.push_back(crossings_t_[k] - crossings_t_[k - 1]);
    }
    if (r.lap_times_s.size() >= 4) {
      r.run_time_s = (r.lap_times_s[1] + r.lap_times_s[3]) / 2;  // the two timed laps
    }
  } else if (crossings_t_.size() >= 2 && crossings_t_.size() == expected) {
    r.run_time_s = crossings_t_.back() - crossings_t_.front();
  }

  auto fail = [&r](std::string why) { r.failures.push_back(std::move(why)); };
  if (!r.ready_after_s) {
    fail(std::format("not Ready within {:.0f} s of staging (DD.3.1.5)", kReadyWithinS));
  }
  if (crossings_t_.size() < expected) {
    fail(std::format("crossed {} of the {} timing lines", crossings_t_.size(), expected));
  }
  if (!r.cones.empty()) {
    fail(std::format("{} cones down or out", r.cones.size()));
  }
  if (r.off_course_at_s) {
    fail(std::format("off course {:.0f} m along the line (DD.2.1.2)", *r.off_course_at_s));
  }
  if (!r.stopped_at_m) {
    fail("never stopped past the finish");
  } else if (*r.stopped_at_m > track_.stop_within) {
    fail(std::format("stopped {:.1f} m past the finish, {:.0f} allowed: an unsafe stop (DD.2.1.3 a)",
                     *r.stopped_at_m, track_.stop_within));
  }
  if (r.final_status != DvStatus::kFinished) {
    fail(std::format("ended {}, not Finished", status_name(r.final_status)));
  } else if (r.finished_after_stop_s && *r.finished_after_stop_s > kFinishedWithinS) {
    fail(std::format("Finished {:.1f} s after stopping, over {:.0f}: an unsafe stop (DD.2.1.3 b)",
                     *r.finished_after_stop_s, kFinishedWithinS));
  }
  if (!done_) {
    fail(std::format("the run hadn't ended after {:.0f} s", t_));
  }
  return r;
}

}  // namespace ksu_daq::sim
