#pragma once

// The stack's braking, regen first (#557, firmware/vcu/docs/regen.md "Driverless"): the brake
// torque the driver asks for (its brake pressure, at full pressure the car's max_brake_torque) goes
// to the hub motors first, each axle its hydraulic bias's share, each wheel half its axle's; the VCU
// bounds that (the speed fade, the BMS's charge limit and pack voltage, each motor's limit, each
// wheel's slip, the rear no more than the bias) and reports what it commands each motor
// (vcu_motor_torque_commands); the hydraulics take the rest. So the total stays what the driver
// asked for and the axles keep the bias, or more to the front.
//
// Regen is never the safety brake: not asked for at all while the stack doesn't drive, once it
// aborts, or while it holds the car for Finished (those brakes are hydraulic, as the EBS's), and the
// VCU takes it only while it lets the stack drive. A VCU report that's stale (30 ms) means no regen
// is asked for either (0 on dv_regen_command): the hydraulics take all of it, and the VCU gives none
// (asking for none, or its own 50 ms stale on the request), so the two never both brake in full.
// The report lags the ask by a frame: the ask ramps up from what the VCU last gave (kRegenRamp of
// the target a frame) and the hydraulics leave out only what it has given, so at a brake's onset
// they overlap by one ramp step at most.

#include <array>
#include <optional>
#include <string>

#include "ksu_daq/models/vehicle_params.hpp"

namespace ksu_autonomy {

struct RegenCar {
  double max_brake_torque = 0;  // N m at the wheels, all four, at full brake pressure
  double full_brake_bar = 100;  // that pressure
  double brake_bias_front = 0.65;
  double hub_ratio = 1, hub_gear_eff = 1;
  std::array<bool, 4> hub{};  // a hub motor at fl, fr, rl, rr

  bool any_hub() const { return hub[0] || hub[1] || hub[2] || hub[3]; }
  // From the car's parameters (car.max_brake_torque, brake_bias_front, hub_*); none, and why in
  // error, if one's missing
  static std::optional<RegenCar> from(const ksu_daq::models::VehicleParams& params, std::string& error);
};

// The regen asked of a motor rises from what the VCU last gave by this share of its target a frame
// (10 ms): full in 4 frames, inside the DSB's 50 ms
constexpr double kRegenRamp = 0.25;

struct BrakeSplit {
  std::array<double, 4> regen_motor_nm{};  // asked of each hub motor, at its shaft, >= 0
  double brake_bar = 0;                    // the hydraulics' share
  double regen_wheel_nm = 0;               // the VCU's last regen, at the wheels (>= 0)
};

// brake_bar: the pressure the driver wants, as if all hydraulic. vcu_motor_nm: what the VCU last
// commanded each motor (+ drive, - regen), fl fr rl rr, or nothing if it's stale. regen: whether
// to ask for regen at all (the stack drives, no abort, not holding for Finished)
BrakeSplit blend_brakes(const RegenCar& car, double brake_bar,
                        const std::optional<std::array<double, 4>>& vcu_motor_nm, bool regen);

}  // namespace ksu_autonomy
