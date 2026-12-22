#include "ksu_daq/sim/dv_fault.hpp"

#include <fmt/format.h>
#include <sys/types.h>

#include <charconv>
#include <csignal>

namespace ksu_daq::sim::dv {

namespace {

// In the order of FaultKind; reason is vcu_dv_reason's choice
constexpr FaultInfo kFaults[] = {
    {"remote-stop", 1, false, 2, "DT.3.3: Stop opens the shutdown circuit, and the VCU's relay follows"},
    {"stack-silent", 2, false, 2, "sim/AUTONOMY.md: a silent stack while driving opens the circuit"},
    {"dsb-fault", 3, false, 2, "DT.3.1.3: the DSB is monitored, and its fault triggers the EBS"},
    {"steering-fault", 4, false, 2, "DT.2.1.2: the steering acts only when ready to drive; a fault ends it"},
    {"dsms-off", 5, false, 2, "DO.1.1.2: the DSMS off with the circuit closed is the EBS's"},
    {"mission-changed", 6, false, 2, "DO.1.2.2: the mission can't change in a run"},
    {"brake-released", 7, true, 1, "DT.4: the relay stays closed only while the brakes hold pressure"},
    {"ebs-triggered", 8, false, 2, "DT.3.2.2: the EBS brakes on a loss of power, with the VCU opening nothing"},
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
    if (*emergency_t_ - *injected_t_ > kEmergencyWithinS) {
      failures_.push_back(fmt::format("Emergency {:.0f} ms after the fault, over {:.0f} ms",
                                      (*emergency_t_ - *injected_t_) * 1e3, kEmergencyWithinS * 1e3));
    }
  }
  if (!emergency_t_ && tick.t - *injected_t_ > kEmergencyWithinS + 1) {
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

}  // namespace ksu_daq::sim::dv
