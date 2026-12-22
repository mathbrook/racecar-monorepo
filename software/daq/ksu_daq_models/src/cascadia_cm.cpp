#include "ksu_daq/models/cascadia_cm.hpp"

#include <algorithm>

namespace ksu_daq::models {

void CascadiaCm::fault(uint16_t run_lo) {
  out_.run_fault_lo |= run_lo;
  out_.vsm_state = CmVsm::Fault;
  out_.enable_state = false;
  out_.enable_lockout = true;
}

// One received M192
void CascadiaCm::command(const CmCommand& c) {
  since_command_s_ = 0;
  // A direction change, enabled or not, makes the inverter want a disable first. Enabled, it
  // disables silently (no fault).
  if (c.direction != out_.direction) {
    out_.enable_state = false;
    out_.enable_lockout = true;
  }
  out_.direction = c.direction;
  commanded_ = true;

  // The rolling counter, once the VCU uses it (a nonzero counter seen): one that stops
  // changing is a stuck sender
  if (c.counter != 0) counter_used_ = true;
  if (counter_used_ && c.counter == prev_counter_) {
    if (++same_counter_ >= p_.counter_debounce) fault(kRunFaultCommandLost);
  } else {
    same_counter_ = 0;
  }
  prev_counter_ = c.counter;

  // The lockout: enable=1 does nothing until an enable=0 has been seen
  if (!c.enable) {
    out_.enable_lockout = false;
    out_.enable_state = false;
  } else if (!out_.enable_lockout && out_.vsm_state >= CmVsm::Ready && out_.vsm_state != CmVsm::Fault) {
    out_.enable_state = true;
  }
  last_ = c;
}

const CmOutputs& CascadiaCm::step(double dt, const CmInputs& in) {
  // Faults clear only while disabled, and the VSM restarts
  if (in.clear_faults && !out_.enable_state && out_.faulted()) {
    out_.run_fault_lo = out_.run_fault_hi = out_.post_fault_lo = out_.post_fault_hi = 0;
    out_.vsm_state = CmVsm::Start;
    dwell_s_ = 0;
    same_counter_ = 0;
    since_command_s_ = 0;
    commanded_ = false;
    counter_used_ = false;
  }

  if (in.command) command(*in.command);
  since_command_s_ += dt;

  // Command lost: commanded since power-up, then silence
  if (commanded_ && since_command_s_ > p_.command_timeout_s && !(out_.run_fault_lo & kRunFaultCommandLost))
    fault(kRunFaultCommandLost);

  // The vehicle state machine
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
    t = std::clamp(last_.torque_nm, -limit, limit);
  }
  out_.torque_nm = t;
  out_.iq_a = t / (1.5 * p_.pole_pairs * p_.psi_fw);
  return out_;
}

}  // namespace ksu_daq::models
