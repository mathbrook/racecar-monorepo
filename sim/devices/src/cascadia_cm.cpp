#include "ksu_daq/models/cascadia_cm.hpp"

#include <algorithm>
#include <cmath>

namespace ksu_daq::models {

void CascadiaCm::fault(uint16_t run_lo) {
  out_.run_fault_lo |= run_lo;
  out_.vsm_state = CmVsm::Fault;
  out_.enable_state = false;
  if (p_.lockout_on_fault) out_.enable_lockout = true;
}

// One received M192
void CascadiaCm::command(const CmCommand& c) {
  since_command_s_ = 0;
  // 8.7.1 Sudden Reversal of the Direction Command: while enabled, the inverter disables
  // without a fault and sets the lockout again
  if (c.direction != out_.direction) {
    out_.enable_state = false;
    out_.enable_lockout = true;
  }
  out_.direction = c.direction;
  commanded_ = true;

  // 8.12 Rolling Counter. The first message sets the expected value to received + 1, and so
  // does every message, right or wrong.
  if (have_expected_ && p_.debounce_max > 0) {
    if (c.counter != expected_)
      debounce_ = std::min(debounce_ + p_.debounce_up, p_.debounce_max);
    else
      debounce_ = std::max(debounce_ - p_.debounce_down, 0);
    if (debounce_ >= p_.debounce_max) fault(kRunFaultCommandLost);  // held at the max
  }
  have_expected_ = true;
  expected_ = (c.counter + 1) & 15;

  // 8.7.1 Inverter Enable Lockout: an Enable is ignored until a Disable has been seen
  if (!c.enable) {
    out_.enable_lockout = false;
    out_.enable_state = false;
  } else if (!out_.enable_lockout && out_.vsm_state >= CmVsm::Ready && out_.vsm_state != CmVsm::Fault) {
    out_.enable_state = true;
  }
  last_ = c;
}

const CmOutputs& CascadiaCm::step(double dt, const CmInputs& in) {
  // 5.6.2 Clear Faults Command: clears the faults, with no condition on the inverter being
  // disabled, but not the hardware gate fault (Appendix D.2). Resets the rolling counter
  // and its debounce (8.12). The VSM restarts.
  if (in.clear_faults && out_.faulted()) {
    out_.run_fault_lo &= kRunFaultHardwareGate;
    out_.run_fault_hi = out_.post_fault_lo = out_.post_fault_hi = 0;
    if (!out_.faulted()) {
      out_.vsm_state = CmVsm::Start;
      dwell_s_ = 0;
    }
    have_expected_ = false;
    debounce_ = 0;
    since_command_s_ = 0;
    commanded_ = false;
  }

  if (in.command) command(*in.command);
  since_command_s_ += dt;

  // 8.7.1: CAN Command Message Lost after the CAN timeout, once commanded
  if (p_.command_message_active && commanded_ && since_command_s_ > p_.command_timeout_s &&
      !(out_.run_fault_lo & kRunFaultCommandLost))
    fault(kRunFaultCommandLost);

  // The vehicle state machine (5)
  if (out_.vsm_state != CmVsm::Fault) {
    if (in.dc_bus_v < p_.hv_present_v) {
      out_.vsm_state = CmVsm::Start;  // no HV: nothing delivered
      out_.enable_state = false;
      dwell_s_ = 0;
    } else if (out_.vsm_state < CmVsm::Ready) {
      dwell_s_ += dt;
      if (dwell_s_ >= p_.state_dwell_s) {
        dwell_s_ = 0;
        out_.vsm_state = static_cast<CmVsm>(static_cast<uint8_t>(out_.vsm_state) + 1);
      }
    } else {
      out_.vsm_state = out_.enable_state ? CmVsm::Running : CmVsm::Ready;
    }
  }

  const bool running = out_.vsm_state == CmVsm::Running;
  out_.inverter_state = running ? 3 : out_.vsm_state >= CmVsm::Ready ? 1 : 0;
  double t = 0;
  if (running) {
    const double limit = last_.torque_limit_nm > 0 ? std::min(last_.torque_limit_nm, p_.default_torque_limit_nm)
                                                    : p_.default_torque_limit_nm;
    const double iq_torque = p_.iq_limit_a * 1.5 * p_.pole_pairs * p_.psi_fw;
    t = std::clamp(last_.torque_nm, -std::min(limit, iq_torque), std::min(limit, iq_torque));
    // The above-peak time cap (an estimate, see CascadiaCmParams::peak_budget_s)
    if (p_.peak_budget_s >= 0) {
      if (peak_left_s_ < 0) peak_left_s_ = p_.peak_budget_s;
      if (std::fabs(t) > p_.peak_hold_nm) {
        peak_left_s_ -= dt;
        if (peak_left_s_ <= 0) {
          peak_left_s_ = 0;
          peak_derated_ = true;
        }
      } else {
        peak_left_s_ = std::min(p_.peak_budget_s, peak_left_s_ + dt * p_.peak_refill_rate);
        if (peak_left_s_ >= 0.5 * p_.peak_budget_s) peak_derated_ = false;
      }
      if (peak_derated_) t = std::clamp(t, -p_.peak_hold_nm, p_.peak_hold_nm);
    }
  }
  out_.torque_nm = t;
  out_.iq_a = t / (1.5 * p_.pole_pairs * p_.psi_fw);
  return out_;
}

}  // namespace ksu_daq::models
