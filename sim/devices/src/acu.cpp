#include "ksu_daq/models/acu.hpp"

#include <cmath>

namespace ksu_daq::models {

void Acu::open_all() {
  out_.precharge_relay = out_.air_neg = out_.air_pos = false;
}

const AcuOutputs& Acu::step(double dt, const AcuInputs& in) {
  // The IMD and AMS faults latch (EV.8: opened until a manual reset), and only reset with the
  // fault gone
  if (!in.imd_ok) imd_latched_ = true;
  if (!in.bms_ok) ams_latched_ = true;
  if (in.reset) {
    if (in.imd_ok) imd_latched_ = false;
    if (in.bms_ok) ams_latched_ = false;
  }
  out_.imd_gpio_ok = in.imd_ok;
  out_.bms_gpio_ok = in.bms_ok;
  out_.imd_relay_closed = !imd_latched_;
  out_.bms_relay_closed = !ams_latched_;
  out_.imd_pwm_hz = in.imd_ok ? 10 : 0;
  out_.imd_pwm_duty = in.imd_ok ? 5 : 0;
  out_.sdc_closed = out_.imd_relay_closed && out_.bms_relay_closed && in.bspd_ok && in.dv_ok;

  // The sequence
  t_s_ += dt;
  const bool start = in.ts_request && out_.sdc_closed;
  switch (seq_) {
    case Seq::Standby:
      if (start) {
        if (in.pack_v < p_.min_pack_v) {
          seq_ = Seq::Error;
          out_.error = AcuError::NoPackVoltage;
        } else {
          seq_ = Seq::Precharging;
          t_s_ = 0;
          out_.air_neg = out_.precharge_relay = true;
        }
      }
      break;
    case Seq::Precharging:
    case Seq::Closing:
    case Seq::Online:
      // The circuit opening or the switch off drops the AIRs and the precharge at once
      if (!start) {
        open_all();
        seq_ = Seq::Standby;
      }
      break;
    case Seq::Error:
      // Cleared by switching TS off, or the reset
      if (!in.ts_request || in.reset) {
        seq_ = Seq::Standby;
        out_.error = AcuError::None;
      }
      break;
  }

  // The bus: through the precharge resistor, hard on the pack once AIR+ is closed, or bleeding
  if (out_.air_neg && out_.air_pos) {
    out_.dc_bus_v = in.pack_v;
  } else if (out_.air_neg && out_.precharge_relay) {
    out_.dc_bus_v += (in.pack_v - out_.dc_bus_v) * (1 - std::exp(-dt / p_.precharge_tau_s));
  } else {
    out_.dc_bus_v *= std::exp(-dt / p_.discharge_tau_s);
  }

  // Precharge done: the bus at the fraction of the accumulator voltage (the rule's 90% minimum
  // plus our margin), then the AIR's closing time, then AIR+ and the precharge relay opens
  if (seq_ == Seq::Precharging) {
    if (out_.dc_bus_v >= p_.precharge_fraction * in.pack_v) {
      seq_ = Seq::Closing;
      t_s_ = 0;
    } else if (t_s_ >= p_.precharge_timeout_s) {
      open_all();
      seq_ = Seq::Error;
      out_.error = AcuError::Timeout;
    }
  } else if (seq_ == Seq::Closing && t_s_ >= p_.air_close_s) {
    out_.air_pos = true;
    out_.precharge_relay = false;
    seq_ = Seq::Online;
    out_.dc_bus_v = in.pack_v;
  }

  out_.ts_active = out_.air_neg && out_.air_pos;
  out_.precharge_state = seq_ == Seq::Online      ? AcuPrecharge::Online
                         : seq_ == Seq::Error     ? AcuPrecharge::Error
                         : seq_ == Seq::Standby   ? AcuPrecharge::Standby
                                                  : AcuPrecharge::Precharging;
  return out_;
}

}  // namespace ksu_daq::models
