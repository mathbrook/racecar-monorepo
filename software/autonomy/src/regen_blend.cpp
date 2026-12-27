#include "ksu_autonomy/regen_blend.hpp"

#include <algorithm>
#include <cmath>

namespace ksu_autonomy {

std::optional<RegenCar> RegenCar::from(const ksu_daq::models::VehicleParams& params, std::string& error) {
  RegenCar car;
  const std::pair<const char*, double*> need[] = {{"max_brake_torque", &car.max_brake_torque},
                                                  {"brake_bias_front", &car.brake_bias_front},
                                                  {"hub_ratio", &car.hub_ratio},
                                                  {"hub_gear_eff", &car.hub_gear_eff}};
  for (const auto& [name, value] : need) {
    const auto* p = params.find(name);
    if (p == nullptr || !std::isfinite(p->value)) {
      error = std::string("the car's parameters lack ") + name;
      return std::nullopt;
    }
    *value = p->value;
  }
  if (!(car.max_brake_torque > 0) || !(car.brake_bias_front > 0 && car.brake_bias_front < 1) ||
      !(car.hub_ratio > 0) || !(car.hub_gear_eff > 0)) {
    error = "the car's brake or hub parameters are out of range";
    return std::nullopt;
  }
  // kmslap's variants (car/drivetrain.py VARIANTS): *4wd_* a hub at every wheel, awd_* the front two
  const std::string& v = params.vehicle();
  const bool four = v.find("4wd") != std::string::npos;
  const bool front = four || v.rfind("awd", 0) == 0;
  car.hub = {front, front, four, four};
  return car;
}

BrakeSplit blend_brakes(const RegenCar& car, double brake_bar,
                        const std::optional<std::array<double, 4>>& vcu_motor_nm, bool regen) {
  BrakeSplit out;
  const double bar = std::isfinite(brake_bar) ? std::max(brake_bar, 0.0) : 0.0;
  out.brake_bar = bar;
  if (!regen || !(bar > 0) || !car.any_hub()) {
    return out;
  }
  // No word from the VCU (its report stale): no regen asked for either, the hydraulics take it all.
  // The VCU, not hearing dv_regen_command's regen, drops any it still gives
  if (!vcu_motor_nm) {
    return out;
  }
  // The brake torque asked for at the wheels, each axle the hydraulics' share, each wheel half its
  // axle's; a motor's regen at its wheel is through the gearbox the other way (x ratio / eff)
  const double wheels_nm = bar / car.full_brake_bar * car.max_brake_torque;
  const double axle[2] = {wheels_nm * car.brake_bias_front, wheels_nm * (1 - car.brake_bias_front)};
  for (size_t w = 0; w < 4; ++w) {
    if (!car.hub[w]) {
      continue;
    }
    const double target = axle[w / 2] / 2 * car.hub_gear_eff / car.hub_ratio;
    // What the VCU gave last frame (its report lags the ask by one): the ask rises from it by
    // kRegenRamp of the target a frame, and the hydraulics leave out only what it has given (no
    // more than is asked now). At the onset, then, the regen and the hydraulics overlap by at most
    // one ramp step, not the whole regen; past its bounds the VCU's report is what counts
    const double m = (*vcu_motor_nm)[w];
    const double given = std::isfinite(m) && m < 0 ? -m : 0.0;
    out.regen_motor_nm[w] = std::min(target, given + kRegenRamp * target);
    out.regen_wheel_nm += std::min(out.regen_motor_nm[w], given) * car.hub_ratio / car.hub_gear_eff;
  }
  const double rest = std::max(wheels_nm - out.regen_wheel_nm, 0.0);
  out.brake_bar = bar * rest / wheels_nm;
  return out;
}

}  // namespace ksu_autonomy
