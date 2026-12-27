#include "ksu_daq/sim/dv_fault.hpp"

#include <fmt/format.h>
#include <sys/types.h>

#include <algorithm>
#include <charconv>
#include <csignal>

namespace ksu_daq::sim::dv {

namespace {

// In the order of FaultKind; reason is vcu_dv_reason's choice
constexpr FaultInfo kFaults[] = {
    {"remote-stop", 1, false, 2, "DT.3.3: Stop opens the shutdown circuit, and the VCU's relay follows"},
    {"stack-silent", 2, false, 2, "sim/AUTONOMY.md: a silent stack while driving opens the circuit"},
    {"dsb-fault", 3, false, 2, "DT.3.1.3: the DSB is monitored, and its fault triggers the EBS"},
    {"steering-fault", 4, false, 2, "DT.2.2.2: the steering acts only when ready to drive; a fault ends it"},
    {"dsms-off", 5, false, 2, "DO.1.1.2: the DSMS off with the circuit closed is the EBS's"},
    {"mission-changed", 6, false, 2, "DO.1.2.2: the mission can't change in a run"},
    {"brake-released", 7, true, 1, "DT.4: the relay stays closed only while the brakes hold pressure"},
    {"ebs-triggered", 8, false, 2, "DT.3.2.2: the EBS brakes on a loss of power, with the VCU opening nothing"},
    {"off-course", 10, false, 5,
     "#539: the stack ends a run off its line (dv_abort), and the VCU opens the circuit for it", 1, 6.0},  // 3 s to see it, after up to DD.3.2.3's 3 s hold (the steering waits it out)
    {"links-dead", 2, false, 2,
     "#582: the stack's commands lost on its link and on CAN are a silent stack: the circuit opens"},
};

}  // namespace

const FaultInfo& info(FaultKind k) { return kFaults[size_t(k)]; }

std::optional<FaultSpec> parse_fault(std::string_view text) {
  const auto at = text.find('@');
  const auto name = text.substr(0, at);
  for (size_t i = 0; i < std::size(kFaults); ++i) {
    if (kFaults[i].name != name) {
      continue;
    }
    FaultSpec spec{FaultKind(i), kFaults[i].default_at_s};
    if (at != std::string_view::npos) {
      const auto sec = text.substr(at + 1);
      const auto [end, err] = std::from_chars(sec.data(), sec.data() + sec.size(), spec.at_s);
      if (err != std::errc() || end != sec.data() + sec.size() || spec.at_s < 0) {
        return std::nullopt;
      }
    }
    return spec;
  }
  return std::nullopt;
}

bool inject(FaultKind k, DvHardware& hw, int stack_pid) {
  switch (k) {
    case FaultKind::kRemoteStop: hw.press_stop(); return true;
    case FaultKind::kStackSilent: return stack_pid > 0 && kill(pid_t(stack_pid), SIGKILL) == 0;
    case FaultKind::kDsbFault: hw.faults.dsb_fault = true; return true;
    case FaultKind::kSteeringFault: hw.faults.steering_stuck = true; return true;
    case FaultKind::kDsmsOff: hw.set_dsms(false); return true;
    case FaultKind::kMissionChanged: hw.select(Mission::kManual); return true;
    case FaultKind::kBrakeReleased: hw.faults.brake_released = true; return true;
    case FaultKind::kEbsTriggered: hw.faults.ebs_power_loss = true; return true;
    case FaultKind::kOffCourse: hw.faults.steering_runaway = true; return true;
    case FaultKind::kLinksDead: return true;  // the stack cuts its own paths (--link-fault both-dead)
  }
  return false;
}

bool FaultCheck::inject_now(const Tick& tick) {
  if (injected_sent_ || done_) {
    return false;
  }
  const auto& i = info(spec_.kind);
  if (tick.status == (i.while_ready ? DvStatus::kReady : DvStatus::kDriving)) {
    if (!phase_since_) {
      phase_since_ = tick.t;
    }
    if (tick.t - *phase_since_ >= spec_.at_s) {
      injected_sent_ = true;
      injected_t_ = tick.t;
      return true;
    }
  } else if (tick.status == DvStatus::kEmergency || tick.status == DvStatus::kFinished) {
    failures_.push_back(fmt::format("{} at {:.2f} s, before the fault went in",
                                    tick.status == DvStatus::kEmergency ? "Emergency" : "Finished", tick.t));
    done_ = true;
  } else if (tick.t > kPhaseWithinS) {
    failures_.push_back(fmt::format("never {} within {:.0f} s", i.while_ready ? "Ready" : "Driving", kPhaseWithinS));
    done_ = true;
  }
  return false;
}

void FaultCheck::step(const Tick& tick) {
  if (!injected_t_ || done_) {
    return;
  }
  if (!opened_t_ && (!tick.circuit_closed || tick.ebs_activated)) {
    opened_t_ = tick.t;
  }
  if (opened_t_ && !brakes_t_ && tick.brakes_engaged) {
    brakes_t_ = tick.t;
  }
  if (!emergency_t_ && tick.status == DvStatus::kEmergency) {
    emergency_t_ = tick.t;
    const auto& i = info(spec_.kind);
    if (tick.reason != i.reason) {
      failures_.push_back(fmt::format("Emergency with vcu_dv_reason {}, not {} ({})", tick.reason, i.reason, i.name));
    }
    if (i.abort_reason != 0 && tick.abort_reason != i.abort_reason) {
      failures_.push_back(fmt::format("Emergency with vcu_dv_abort_reason {}, not {} ({})", tick.abort_reason,
                                      i.abort_reason, i.name));
    }
    if (*emergency_t_ - *injected_t_ > within_s()) {
      failures_.push_back(fmt::format("Emergency {:.0f} ms after the fault, over {:.0f} ms",
                                      (*emergency_t_ - *injected_t_) * 1e3, within_s() * 1e3));
    }
  }
  if (!emergency_t_ && tick.t - *injected_t_ > within_s() + 1) {
    failures_.push_back(fmt::format("no Emergency {:.1f} s after the fault (status {})", tick.t - *injected_t_,
                                    int(tick.status)));
    done_ = true;
    return;
  }
  // Over once Emergency and the brakes are known, or the brakes' time is up
  if (emergency_t_ && (brakes_t_ || tick.t - *emergency_t_ > kBrakesWithinS + 0.1)) {
    if (!opened_t_) {
      failures_.push_back("Emergency, but the shutdown circuit never opened and the EBS never activated");
    } else if (!brakes_t_ || *brakes_t_ - *opened_t_ > kBrakesWithinS) {
      failures_.push_back(
          fmt::format("the brakes not engaged within {:.0f} ms of the EBS (DT.3.2)", kBrakesWithinS * 1e3));
    }
    done_ = true;
  }
}

std::optional<double> FaultCheck::to_emergency_s() const {
  return emergency_t_ && injected_t_ ? std::optional(*emergency_t_ - *injected_t_) : std::nullopt;
}

std::optional<double> FaultCheck::to_brakes_s() const {
  return brakes_t_ && opened_t_ ? std::optional(*brakes_t_ - *opened_t_) : std::nullopt;
}

std::optional<PerceptionFaultSpec> parse_perception_fault(std::string_view text) {
  const auto at = text.find('@');
  const auto name = text.substr(0, at);
  PerceptionFaultSpec spec{};
  if (name == "perception-lost") {
    spec = {false, 8, 2.5};
  } else if (name == "perception-lost-long") {
    spec = {true, 8, 10};
  } else {
    return std::nullopt;
  }
  if (at != std::string_view::npos) {
    const auto sec = text.substr(at + 1);
    const auto [end, err] = std::from_chars(sec.data(), sec.data() + sec.size(), spec.at_s);
    if (err != std::errc() || end != sec.data() + sec.size() || spec.at_s < 0) {
      return std::nullopt;
    }
  }
  return spec;
}

void PerceptionLossCheck::step(const Tick& tick) {
  if (done_) {
    return;
  }
  if (phase_ != Phase::kWaiting && tick.status == DvStatus::kEmergency) {
    fail(fmt::format("the VCU went to Emergency at {:.2f} s: the stack is alive on CAN, so it should only slow",
                     tick.t));
    return;
  }
  switch (phase_) {
    case Phase::kWaiting:
      if (tick.status == DvStatus::kDriving) {
        if (!driving_since_) {
          driving_since_ = tick.t;
        }
        if (tick.t - *driving_since_ >= spec_.at_s) {
          phase_ = Phase::kCut;
          cut_t_ = tick.t;
          speed_at_cut_ = tick.speed_mps;
          if (speed_at_cut_ < 3) {
            fail(fmt::format("only {:.1f} m/s when perception went: too slow for the fault to show anything",
                             speed_at_cut_));
          }
        }
      } else if (tick.status == DvStatus::kEmergency || tick.status == DvStatus::kFinished) {
        fail(fmt::format("{} at {:.2f} s, before the fault went in",
                         tick.status == DvStatus::kEmergency ? "Emergency" : "Finished", tick.t));
      } else if (tick.t > kPhaseWithinS) {
        fail(fmt::format("never Driving within {:.0f} s", kPhaseWithinS));
      }
      break;
    case Phase::kCut:
      min_speed_ = std::min(min_speed_, tick.speed_mps);
      saw_creep_ = saw_creep_ || tick.mode == 2;
      if (tick.mode == 3) {
        saw_stopped_ = true;
        reached_stop_ = reached_stop_ || tick.speed_mps < kStoppedMps;
      }
      saw_reason_ = saw_reason_ || (tick.mode >= 2 && tick.reason_given);
      if (tick.status == DvStatus::kFinished) {
        fail(fmt::format("the mission finished at {:.2f} s, inside the fault", tick.t));
      } else if (tick.t - cut_t_ >= spec_.gap_s) {
        phase_ = Phase::kRestored;
        restored_t_ = tick.t;
        if (!saw_creep_) {
          fail("the supervisor never reported creep while perception was gone");
        } else if (!saw_reason_) {
          fail("the supervisor reported no reason");
        } else if (spec_.node_dies && !(saw_stopped_ && reached_stop_)) {
          fail(fmt::format("perception gone {:.0f} s and the car didn't stop (lowest {:.1f} m/s)", spec_.gap_s,
                           min_speed_));
        } else if (!spec_.node_dies && saw_stopped_) {
          fail(fmt::format("perception gone only {:.1f} s and the car was stopped for it", spec_.gap_s));
        } else if (!spec_.node_dies && min_speed_ > speed_at_cut_ - kSlowedByMps) {
          fail(fmt::format("perception gone {:.1f} s and the car didn't slow ({:.1f} m/s to {:.1f})", spec_.gap_s,
                           speed_at_cut_, min_speed_));
        }
      }
      break;
    case Phase::kRestored:
      saw_nominal_ = saw_nominal_ || tick.mode == 1;
      if (saw_nominal_ && tick.speed_mps >= min_speed_ + kResumedByMps) {
        done_ = true;
      } else if (tick.t - restored_t_ > kResumeWithinS) {
        fail(fmt::format("perception back {:.0f} s and the car {} ({:.1f} m/s, the supervisor {})", kResumeWithinS,
                         saw_nominal_ ? "didn't speed up" : "isn't driving again", tick.speed_mps,
                         saw_nominal_ ? "nominal" : "not nominal"));
      }
      break;
  }
}

std::string PerceptionLossCheck::summary() const {
  return fmt::format("{:.1f} m/s at the cut, {:.1f} at the lowest; supervisor: creep {}, stopped {}",
                     speed_at_cut_, min_speed_ > 1e8 ? 0.0 : min_speed_, saw_creep_ ? "seen" : "not seen",
                     saw_stopped_ ? "seen" : "not seen");
}

}  // namespace ksu_daq::sim::dv
