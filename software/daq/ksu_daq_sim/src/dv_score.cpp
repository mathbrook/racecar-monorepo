#include "ksu_daq/sim/dv_score.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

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

void DvScore::set_laps(int laps) {
  laps_ = laps;
  const size_t n = track_.x.size();
  length_ = n > 1 && !track_.s.empty()
                ? track_.s.back() + std::hypot(track_.x.front() - track_.x.back(), track_.y.front() - track_.y.back())
                : 0;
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
  speed_ = speed;
  status_ = status;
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
  if (laps_ > 0) {
    // Trackdrive's loop: on past its end into the next lap; the line (s 0) crossed when the
    // nearest point comes round past it
    for (size_t k = 0; k < n; ++k) {
      const size_t j = (i_ + k) % n;
      if ((j >= i_ ? ts[j] - ts[i_] : ts[j] + length_ - ts[i_]) > kSearchAheadM) {
        break;
      }
      const double d = std::hypot(tx[j] - x, track_.y[j] - y);
      if (d < best_d) {
        best_d = d;
        best = j;
      }
    }
    if (best < i_ && start_t_) {
      ++lap_;
      lap_t_.push_back(t);
    }
  } else {
    for (size_t j = i_; j < n && ts[j] - ts[i_] <= kSearchAheadM; ++j) {
      const double d = std::hypot(tx[j] - x, track_.y[j] - y);
      if (d < best_d) {
        best_d = d;
        best = j;
      }
    }
  }
  i_ = best;
  s_ = ts[i_];
  if (laps_ == 0) {
    cross_lines(t, s_);
  } else if (!start_t_ && status == DvStatus::kDriving && speed >= kStoppedBelow) {
    start_t_ = t;  // staged on the line: the run starts as the car moves off it
  }

  // The start (DD.3.2.3, DD.3.2.4): when Driving began, where, and when the car first moved from it
  if (timed_start()) {
    if (status == DvStatus::kDriving && !driving_t_) {
      driving_t_ = t;
      xd_ = x;
      yd_ = y;
    }
    if (driving_t_ && !moving_t_ && std::hypot(x - *xd_, y - *yd_) >= kMovedM) {
      moving_t_ = t;
    }
  }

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

  if (track_.kind == "inspection") {
    if (!x0_) {
      x0_ = x;
      y0_ = y;
    }
    r_.moved_m = std::max(r_.moved_m, std::hypot(x - *x0_, y - *y0_));
    if (status == DvStatus::kDriving && !go_t_) {
      go_t_ = t;
    }
    if (status == DvStatus::kFinished && !finished_t_) {
      finished_t_ = t;
    }
    if (go_t_ && !finished_t_ && status == DvStatus::kDriving) {
      r_.steer_min_deg = std::min(r_.steer_min_deg, steer_deg_);
      r_.steer_max_deg = std::max(r_.steer_max_deg, steer_deg_);
      r_.wheel_speed_peak_ms = std::max(r_.wheel_speed_peak_ms, wheel_speed_ms_);
      // A crossing: from past +kSweepSide to past -kSweepSide or back (past, so a wobble about
      // zero isn't a sweep)
      const int side = steer_deg_ > kSweepSide ? 1 : steer_deg_ < -kSweepSide ? -1 : 0;
      if (side != 0 && steer_side_ != 0 && side != steer_side_) {
        ++r_.steer_crossings;
      }
      steer_side_ = side != 0 ? side : steer_side_;
    }
  }

  const bool ebs = track_.kind == "ebs-test";
  if (ebs &&!stop_pressed_s_ && speed >= track_.ebs_speed && !r_.reached_ebs_speed_at_m) {
    r_.reached_ebs_speed_at_m = s_;
  }

  // The stop: the first standstill past the finish, and how long it takes to be Finished. The EBS
  // test: the first standstill after the remote stop, from where it was pressed
  // Trackdrive: past the line after the last lap
  const double stop_from = ebs ? stop_pressed_s_.value_or(0) : laps_ > 0 ? 0.0 : track_.s_finish;
  const bool can_stop = ebs        ? stop_pressed_s_.has_value()
                        : laps_ > 0 ? lap_ >= laps_
                                    : track_.s_finish >= 0 && s_ > track_.s_finish;
  if (!stopped_t_ && speed < kStoppedBelow && can_stop) {
    stopped_t_ = t;
    r_.stopped_at_m = s_ - stop_from;
  }
  // Standing in Driving short of the finish (stopped off the course, or by the stack's
  // supervisor): Finished can't come, and the run ends once it would have been due (DD.2.1.3 b).
  // The start's 3 s (DD.3.2.3) and the inspection's stands are not that
  // Only once the car has first moved: a stack waiting for its map, or the start's wait, isn't it
  // (the start's own test where it's timed: kMovedM from where Driving began, so the DD.3.2.3 hold
  // and a stack waiting for its map are neither; DD.3.2.4's 30 s after Go covers a car that never
  // moves, so the two never both report a run)
  moved_ = moved_ || (timed_start() ? moving_t_.has_value()
                                    : status == DvStatus::kDriving && std::abs(speed) >= kStoppedBelow);
  const bool standing = status == DvStatus::kDriving && std::abs(speed) < kStoppedBelow && !can_stop &&
                        track_.kind != "inspection" && moved_;
  if (standing && !standing_t_) {
    standing_t_ = t;
  } else if (!standing) {
    standing_t_.reset();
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
  // The EBS test waits for the car to stop: it's still rolling when Emergency first shows.
  // Emergency before any Stop was pressed is a fault, and the end
  const bool settled = final && t - settled_since_ >= kSettleS && (!ebs || stopped_t_ || !stop_pressed_s_);
  if (settled || (go_t_ && t - *go_t_ > kInspectionMaxS + 10 && track_.kind == "inspection") ||
      (stopped_t_ && t - *stopped_t_ > kFinishedWithinS + kSettleS) ||
      (!r_.ready_after_s && t > kReadyWithinS) ||
      (timed_start() && !moving_t_ && go_time() && t - *go_time() > kStartWithinS)) {
    done_ = true;
  }
  if (standing_t_ && t - *standing_t_ > kFinishedWithinS + kSettleS) {
    r_.standing_since_s = *standing_t_;
    done_ = true;
  }
  if (laps_ > 0 && start_t_ && t - *start_t_ > laps_ * kTrackdriveLapMaxS) {
    done_ = true;
  }
}

bool DvScore::timed_start() const {
  return track_.kind != "inspection" && track_.kind != "ebs-test";
}

std::optional<double> DvScore::go_time() const {
  return go_press_t_ ? go_press_t_ : driving_t_;
}

void DvScore::go_pressed(double t) {
  if (!driving_t_) {
    go_press_t_ = t;
  }
}

void DvScore::observe(double steer_deg, double wheel_speed_ms) {
  steer_deg_ = steer_deg;
  wheel_speed_ms_ = wheel_speed_ms;
}

void DvScore::observe_reason(int reason, int abort_reason) {
  reason_ = reason;
  abort_reason_ = abort_reason;
}

// vcu_dv_status's choices (protocols/can/spec/messages.yaml)
const char* DvScore::reason_name(int reason) {
  static constexpr const char* kNames[] = {"none",          "remote stop",     "stack silent", "dsb fault",
                                           "steering fault", "dsms off",        "mission changed",
                                           "brake released", "ebs triggered",   "ts lost",      "stack abort",
                                           "inspection overrun"};
  return reason >= 0 && reason < int(std::size(kNames)) ? kNames[reason] : "?";
}

const char* DvScore::abort_reason_name(int abort_reason) {
  static constexpr const char* kNames[] = {"no reason given", "off course", "perception lost", "stack fault"};
  return abort_reason >= 0 && abort_reason < int(std::size(kNames)) ? kNames[abort_reason]
         : abort_reason < 16                                          ? "reserved"
                                                                      : "?";
}

bool DvScore::ebs_stop_due() const {
  return track_.kind == "ebs-test" && !stop_pressed_s_ && status_ == DvStatus::kDriving && s_ >= track_.s_ebs &&
         speed_ >= track_.ebs_speed;
}

void DvScore::stop_pressed() {
  if (!stop_pressed_s_) {
    stop_pressed_s_ = s_;
  }
}

DvScoreResult DvScore::result() const {
  DvScoreResult r = r_;
  r.reason = reason_;
  r.abort_reason = abort_reason_;
  r.stop_pressed_at_m = stop_pressed_s_;
  if (go_t_ && finished_t_) {
    r.go_to_finished_s = *finished_t_ - *go_t_;
  }
  const size_t expected = crossings_s_.size();
  if (laps_ > 0) {
    r.laps_done = lap_;
    for (size_t k = 0; k < lap_t_.size(); ++k) {
      r.lap_times_s.push_back(lap_t_[k] - (k == 0 ? *start_t_ : lap_t_[k - 1]));
    }
    if (lap_ >= laps_) {
      r.run_time_s = lap_t_[size_t(laps_) - 1] - *start_t_;
    }
  } else if (track_.kind == "skidpad" && crossings_t_.size() >= 2) {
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
  if (timed_start()) {
    if (moving_t_ && driving_t_) {
      r.driving_to_moving_s = *moving_t_ - *driving_t_;
      if (*r.driving_to_moving_s < kHoldS - kStatusLagS) {
        fail(std::format("moved {:.1f} s into Driving, {:.0f} s of standing still required (DD.3.2.3)",
                         *r.driving_to_moving_s, kHoldS));
      }
    }
    if (const auto go = go_time()) {
      if (moving_t_) {
        r.go_to_moving_s = *moving_t_ - *go;
        if (*r.go_to_moving_s > kStartWithinS) {
          fail(std::format("started {:.1f} s after Go, {:.0f} allowed: DNF (DD.3.2.4)", *r.go_to_moving_s,
                           kStartWithinS));
        }
      } else if (t_ - *go > kStartWithinS && r.final_status != DvStatus::kEmergency &&
                 r.final_status != DvStatus::kFinished) {  // ended another way: not also a DNF
        fail(std::format("hadn't started {:.0f} s after Go: DNF (DD.3.2.4)", kStartWithinS));
      }
    }
  }
  if (crossings_t_.size() < expected) {
    fail(std::format("crossed {} of the {} timing lines", crossings_t_.size(), expected));
  }
  if (laps_ > 0 && lap_ < laps_) {
    fail(std::format("{} of the {} laps (DNF)", lap_, laps_));
  }
  if (r.standing_since_s) {
    fail(std::format("stood in Driving from {:.1f} s, {:.0f} m along the line, and never Finished: an unsafe stop "
                     "(DD.2.1.3 b)",
                     *r.standing_since_s, s_));
  }
  if (!r.cones.empty()) {
    fail(std::format("{} cones down or out", r.cones.size()));
  }
  if (r.off_course_at_s) {
    fail(std::format("off course {:.0f} m along the line (DD.2.1.2)", *r.off_course_at_s));
  }
  if (track_.kind == "ebs-test") {
    if (!r.reached_ebs_speed_at_m) {
      fail("never reached 40 km/h (DI.2.2)");
    } else if (*r.reached_ebs_speed_at_m > track_.s_ebs) {
      fail(std::format("reached 40 km/h {:.1f} m along the line, {:.0f} allowed (DI.2.2)", *r.reached_ebs_speed_at_m,
                       track_.s_ebs));
    }
    if (!r.stop_pressed_at_m) {
      fail("the remote stop was never pressed");
    } else if (!r.stopped_at_m) {
      fail("never stopped after the remote stop");
    } else if (*r.stopped_at_m > track_.stop_within) {
      fail(std::format("stopped {:.1f} m after the remote stop, {:.1f} allowed (DI.2.2)", *r.stopped_at_m,
                       track_.stop_within));
    }
    // DO.1.1: the remote stop opened the shutdown circuit, so the EBS test ends in Emergency
    if (r.final_status != DvStatus::kEmergency) {
      fail(std::format("ended {}, not Emergency (DO.1.1: the remote stop opened the circuit)",
                       status_name(r.final_status)));
    }
  } else if (track_.kind == "inspection") {
    if (r.final_status != DvStatus::kFinished) {
      fail(std::format("ended {}, not Finished", status_name(r.final_status)));
    } else if (!r.go_to_finished_s) {
      fail("Finished without ever Driving");
    } else if (*r.go_to_finished_s < kInspectionMinS || *r.go_to_finished_s > kInspectionMaxS) {
      fail(std::format("Finished {:.1f} s after Go, {:.0f}-{:.0f} s allowed (DO.1.3.2)", *r.go_to_finished_s,
                       kInspectionMinS, kInspectionMaxS));
    }
    if (r.steer_max_deg < kSweepDeg || r.steer_min_deg > -kSweepDeg || r.steer_crossings < kSweepCrossings) {
      fail(std::format("steering swept {:.1f} to {:.1f} deg in {} crossings, {:.0f} deg either way and {} crossings "
                       "wanted (DO.1.3)",
                       r.steer_min_deg, r.steer_max_deg, r.steer_crossings, kSweepDeg, kSweepCrossings));
    }
    if (r.wheel_speed_peak_ms < kWheelsMinMs) {
      fail(std::format("the drivetrain didn't turn (fastest {:.2f} m/s, DO.1.3)", r.wheel_speed_peak_ms));
    } else if (r.wheel_speed_peak_ms > kWheelsSlowMs) {
      fail(std::format("the drivetrain turned at {:.1f} m/s, {:.0f} is slow (DO.1.3)", r.wheel_speed_peak_ms,
                       kWheelsSlowMs));
    }
    if (r.moved_m > kStaysWithinM) {
      fail(std::format("the car moved {:.2f} m (DO.1.3: wheels off the ground)", r.moved_m));
    }
  } else {
    const double stop_within = track_.stop_within > 0 ? track_.stop_within : kStopZoneM;
    if (!r.stopped_at_m) {
      fail("never stopped past the finish");
    } else if (*r.stopped_at_m > stop_within) {
      fail(std::format("stopped {:.1f} m past the finish, {:.0f} allowed: an unsafe stop (DD.2.1.3 a)",
                       *r.stopped_at_m, stop_within));
    }
    if (r.final_status == DvStatus::kEmergency && r.reason == kStackAbort) {
      fail(std::format("ended emergency, the stack's abort ({}), not Finished: DNF",
                       abort_reason_name(r.abort_reason.value_or(0))));
    } else if (r.final_status == DvStatus::kEmergency && r.reason) {
      fail(std::format("ended emergency ({}), not Finished", reason_name(*r.reason)));
    } else if (r.final_status != DvStatus::kFinished) {
      fail(std::format("ended {}, not Finished", status_name(r.final_status)));
    } else if (r.finished_after_stop_s && *r.finished_after_stop_s > kFinishedWithinS) {
      fail(std::format("Finished {:.1f} s after stopping, over {:.0f}: an unsafe stop (DD.2.1.3 b)",
                       *r.finished_after_stop_s, kFinishedWithinS));
    }
  }
  if (!done_) {
    fail(std::format("the run hadn't ended after {:.0f} s", t_));
  }
  return r;
}

}  // namespace ksu_daq::sim
