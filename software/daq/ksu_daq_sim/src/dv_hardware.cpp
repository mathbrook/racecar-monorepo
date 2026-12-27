#include "ksu_daq/sim/dv_hardware.hpp"

#include <algorithm>
#include <cmath>

namespace ksu_daq::sim::dv {

namespace {

constexpr std::array<std::string_view, 8> kMissionNames = {
    "none", "manual", "inspection", "ebs-test", "acceleration", "skidpad", "autocross", "trackdrive"};

// x after dt of a first-order lag with time constant tau toward target
double lag(double x, double target, double dt, double tau) {
  return x + (target - x) * std::min(1.0, dt / tau);
}

}  // namespace

std::optional<Mission> mission_from_name(std::string_view name) {
  for (size_t i = 1; i < kMissionNames.size(); ++i) {
    if (kMissionNames[i] == name) {
      return Mission(i);
    }
  }
  return std::nullopt;
}

std::string_view mission_name(Mission m) {
  const auto i = size_t(m);
  return i < kMissionNames.size() ? kMissionNames[i] : "?";
}

VcuOutputs decode_vcu_outputs(const uint8_t data[8]) {
  VcuOutputs o;
  o.relay_closed = (data[0] & 1) != 0;
  o.light_lit = (data[0] & 2) != 0;
  o.alert_sound = (data[0] & 4) != 0;
  o.light = data[1] <= uint8_t(Light::kBlue) ? Light(data[1]) : Light::kOff;
  return o;
}

void DvHardware::release() {
  ebs_ = Ebs::kUnavailable;
  stopped_ = false;
  held_s_ = 0;
  was_closed_ = false;
}

double DvHardware::brake_bar() const { return std::max(dsb_bar_, ebs_bar_); }

void DvHardware::step(double dt, const VcuCommands& vcu) {
  go_left_s_ = std::max(0.0, go_left_s_ - dt);

  // The steering: slews to the VCU's target while enabled (and the command's fresh), held to
  // its lock. Not enabled, it idles and the wheel is the driver's. Stuck, it holds where it is.
  // Running away, it slews to full lock left whatever the VCU asks
  steering_engaged_ = vcu.actuators_fresh && vcu.steering_enable;
  if (steering_engaged_ && !faults.steering_stuck) {
    const double target = faults.steering_runaway
                              ? p_.steer_max_deg
                              : std::clamp(vcu.steering_target_deg, -p_.steer_max_deg, p_.steer_max_deg);
    const double most = p_.steer_rate_deg_s * dt;
    steering_deg_ += std::clamp(target - steering_deg_, -most, most);
  }

  // The DSB: builds the VCU's pressure with a lag; releases without a fresh command, or when it
  // faults
  const double dsb_target =
      vcu.actuators_fresh && !faults.dsb_fault && !faults.brake_released ? std::max(0.0, vcu.brake_target_bar) : 0.0;
  dsb_bar_ = lag(dsb_bar_, dsb_target, dt, p_.dsb_tau_s);

  // The shutdown circuit, as far as the Driverless System goes: the DV relay and the remote
  // stop's relay
  shutdown_closed_ = vcu.relay_closed && !stopped_;

  // The EBS (DO.1.1.2, DT.3.2)
  switch (ebs_) {
    case Ebs::kUnavailable: {
      // The startup check: the DSB holds pressure for a while, in Driverless Mode
      const bool holding =
          dsms_ && !faults.dsb_fault && !faults.ebs_power_loss && dsb_bar_ >= p_.engaged_bar;
      held_s_ = holding ? held_s_ + dt : 0;
      if (held_s_ >= p_.startup_check_s) {
        ebs_ = Ebs::kArmed;
        was_closed_ = false;
      }
      break;
    }
    case Ebs::kArmed:
      if (!dsms_ && !was_closed_) {
        // Switched off before a run: disarmed
        ebs_ = Ebs::kUnavailable;
        held_s_ = 0;
        break;
      }
      was_closed_ = was_closed_ || shutdown_closed_;
      // It brakes the moment there's a reason: losing power, the DSB failing, or the circuit
      // opening after it was closed. What takes time is the pressure (ebs_tau_s), not deciding
      if (faults.ebs_power_loss || faults.dsb_fault || (was_closed_ && !shutdown_closed_)) {
        ebs_ = Ebs::kActivated;
      }
      break;
    case Ebs::kActivated:
      break;  // until release()
  }
  ebs_bar_ = lag(ebs_bar_, ebs_ == Ebs::kActivated ? p_.ebs_bar : 0.0, dt, p_.ebs_tau_s);
}

std::array<uint8_t, 8> DvHardware::vcu_inputs() const {
  std::array<uint8_t, 8> out{};
  out[0] = uint8_t(mission_);
  out[1] = uint8_t((dsms_ ? 1 : 0) | (!faults.dsb_fault ? 2 : 0) | (brakes_engaged() ? 4 : 0) |
                   (go_left_s_ > 0 ? 8 : 0) | (stopped_ ? 16 : 0) | (!faults.steering_stuck ? 32 : 0));
  out[2] = uint8_t(ebs_);
  return out;
}

}  // namespace ksu_daq::sim::dv
