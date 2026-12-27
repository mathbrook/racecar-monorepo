#include "ksu_autonomy/supervisor.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <cmath>

namespace ksu_autonomy {

const char* mode_name(SupervisorMode mode) {
  switch (mode) {
    case SupervisorMode::kNominal:
      return "nominal";
    case SupervisorMode::kCreep:
      return "creep";
    case SupervisorMode::kStopped:
      return "stopped";
  }
  return "?";
}

const char* abort_name(AbortReason reason) {
  switch (reason) {
    case AbortReason::kNone:
      return "none";
    case AbortReason::kOffCourse:
      return "off course";
    case AbortReason::kPerceptionLost:
      return "perception lost";
    case AbortReason::kStackFault:
      return "stack fault";
  }
  return "?";
}

bool Supervisor::abort(double t, AbortReason reason, std::string why) {
  if (aborted()) {
    return false;
  }
  if (status_.mode == SupervisorMode::kNominal) {
    lost_t_ = t;  // degraded from now
    status_.degraded_s = 0;
  }
  status_.abort = reason;
  status_.mode = SupervisorMode::kStopped;
  status_.speed_limit_mps = 0;
  status_.reason = std::move(why) + ": the run ends, the VCU asked for Emergency";
  return true;
}

bool Supervisor::fault(double t, const std::string& why) {
  return abort(t, AbortReason::kStackFault, "stack fault: " + why);
}

void Supervisor::on_message(double t) {
  last_message_t_ = t;
  ++messages_since_lost_;
  seen_message_ = true;
}

bool Supervisor::perception_ok(double t, int nodes) const {
  // Before the first message there is nothing to supervise: the driver has no map, so no line, so
  // it doesn't drive. A token that was there and is gone is lost at once, a node that is alive
  // and silent after lost_after_s
  const bool fresh = !seen_message_ || t - last_message_t_ <= config_.lost_after_s;
  const bool token = nodes > 0 || !seen_token_;
  return fresh && token;
}

bool Supervisor::update(double t, int perception_nodes, double speed_mps, bool driving) {
  const double dt = started_ ? std::max(t - last_t_, 0.0) : 0.0;
  started_ = true;
  last_t_ = t;
  if (perception_nodes > 0) {
    seen_token_ = true;
  }
  status_.perception_nodes = perception_nodes;
  status_.perception_age_s = seen_message_ ? t - last_message_t_ : -1;

  if (line_lost_ || aborted()) {
    // Stopped for good: perception coming and going changes nothing
    status_.degraded_s = t - lost_t_;
    status_.speed_limit_mps = 0;
    return false;
  }
  const bool ok = perception_ok(t, perception_nodes);
  if (!ok) {
    messages_since_lost_ = 0;
  }
  // The perception abort's clock: one unbroken loss while the VCU lets the stack drive (not a
  // total over losses, and nothing while staging: a restart in Ready mustn't end the run)
  if (ok || !driving) {
    lost_driving_since_ = -1;
  } else if (lost_driving_since_ < 0) {
    lost_driving_since_ = t;
  }
  const SupervisorMode before = status_.mode;
  if (status_.mode == SupervisorMode::kNominal) {
    if (!ok) {
      status_.mode = SupervisorMode::kCreep;
      // A budget spent before is still spent unless perception was healthy for refill_s since
      lost_t_ = t - spent_s_;
      status_.degraded_s = spent_s_;
      status_.degraded_m = spent_m_;
      status_.reason = (perception_nodes == 0 && seen_token_)
                           ? "perception lost: no perception node is alive (its liveliness token is gone)"
                           : fmt::format("perception lost: no cones for {:.2f} s", status_.perception_age_s);
      // Losses coming again and again are a perception that can't be relied on: stop
      losses_.push_back(t);
      while (!losses_.empty() && t - losses_.front() > config_.loss_window_s) {
        losses_.pop_front();
      }
      if (int(losses_.size()) >= config_.max_losses) {
        status_.mode = SupervisorMode::kStopped;
        status_.reason = fmt::format("perception lost {} times in {:.0f} s: stopping", losses_.size(),
                                     config_.loss_window_s);
      }
    } else if (ok && (spent_s_ > 0 || spent_m_ > 0)) {
      // Healthy again after a loss: the spent budget refills only once it has stayed so
      if (healthy_since_ < 0) {
        healthy_since_ = t;
      } else if (t - healthy_since_ >= config_.refill_after_s) {
        spent_s_ = spent_m_ = 0;
        losses_.clear();
      }
    }
    if (!ok) {
      healthy_since_ = -1;
    }
  } else {
    healthy_since_ = -1;
    status_.degraded_s = t - lost_t_;
    if (status_.mode == SupervisorMode::kCreep) {
      status_.degraded_m += std::abs(speed_mps) * dt;
    }
    if (ok && messages_since_lost_ >= config_.recover_messages) {
      status_.mode = SupervisorMode::kNominal;
      status_.reason.clear();
      spent_s_ = status_.degraded_s;  // what the loss cost stays spent for a while
      spent_m_ = status_.degraded_m;
      status_.degraded_s = status_.degraded_m = 0;
    } else if (status_.mode == SupervisorMode::kCreep && (status_.degraded_s >= config_.creep_budget_s ||
                                                          status_.degraded_m >= config_.creep_budget_m)) {
      status_.mode = SupervisorMode::kStopped;
      status_.reason = fmt::format(
          "perception lost for {:.1f} s: the creep budget ({:.0f} s, {:.0f} m) is spent, stopping ({:.1f} m "
          "crept)",
          status_.degraded_s, config_.creep_budget_s, config_.creep_budget_m, status_.degraded_m);
    }
    // Stopped, and perception gone for too long without a break while driving: the run can't go on
    // (#539)
    if (status_.mode == SupervisorMode::kStopped && lost_driving_since_ >= 0 &&
        t - lost_driving_since_ >= config_.perception_abort_after_s) {
      return abort(t, AbortReason::kPerceptionLost,
                   fmt::format("perception lost for {:.1f} s without a break while driving (past {:.0f} s)",
                               t - lost_driving_since_, config_.perception_abort_after_s));
    }
  }
  status_.speed_limit_mps = status_.mode == SupervisorMode::kCreep     ? config_.creep_mps
                            : status_.mode == SupervisorMode::kStopped ? 0.0
                                                                       : -1.0;
  return status_.mode != before;
}

bool Supervisor::on_line(double t, double lateral_error_m, double heading_error_rad) {
  if (line_lost_ || aborted()) {
    return false;
  }
  const bool off = std::abs(lateral_error_m) > config_.line_lost_m ||
                   std::abs(heading_error_rad) > config_.line_lost_heading_rad ||
                   !std::isfinite(lateral_error_m) || !std::isfinite(heading_error_rad);
  if (!off) {
    off_line_since_ = -1;
    return false;
  }
  if (off_line_since_ < 0) {
    off_line_since_ = t;
  }
  if (t - off_line_since_ < config_.line_lost_after_s - 1e-9) {
    return false;
  }
  line_lost_ = true;
  status_.mode = SupervisorMode::kNominal;  // degraded from now, whatever it was
  abort(t, AbortReason::kOffCourse,
        fmt::format(
            "the line is lost: {:.2f} m off it, heading {:.0f} deg from it (past {:.1f} m or {:.0f} deg): "
            "stopping for good",
            lateral_error_m, heading_error_rad * 180 / 3.141592653589793, config_.line_lost_m,
            config_.line_lost_heading_rad * 180 / 3.141592653589793));
  return true;  // stopped now, or stopped for another reason before (a new one: for good)
}

DriveCommand Supervisor::limit(DriveCommand cmd, double speed_mps) const {
  switch (status_.mode) {
    case SupervisorMode::kNominal:
      break;
    case SupervisorMode::kCreep: {
      // Torque fades out over the last half metre per second below the creep speed, and the
      // brakes come on above it, in proportion
      const double over = speed_mps - config_.creep_mps;
      cmd.torque_nm *= std::clamp(-over / 0.5, 0.0, 1.0);
      if (over > 0) {
        cmd.brake_bar =
            std::max(cmd.brake_bar, std::min(config_.brake_bar_max, config_.brake_bar_per_mps * over));
      }
      break;
    }
    case SupervisorMode::kStopped:
      cmd.torque_nm = 0;
      cmd.brake_bar = std::max(cmd.brake_bar, config_.stop_brake_bar);
      break;
  }
  if (aborted()) {
    cmd.abort = true;
    cmd.abort_reason = int(status_.abort);
  }
  return cmd;
}

}  // namespace ksu_autonomy
