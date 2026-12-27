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
  // kmslap's variants (car/drivetrain.py VARIANTS): *4wd_* a hub at every wheel, awd_* the front two;
  // rwd_* the EMRAX at the rear axle, regenerating (the awd_emrax_* cars' EMRAX doesn't)
  const std::string& v = params.vehicle();
  const bool four = v.find("4wd") != std::string::npos;
  const bool front = four || v.rfind("awd", 0) == 0;
  car.hub = {front, front, four, four};
  car.rear_axle = v.rfind("rwd", 0) == 0;
  if (car.rear_axle) {
    const std::pair<const char*, double*> rear[] = {
        {"final_drive", &car.final_drive},   {"driveline_eff", &car.driveline_eff},
        {"front_weight", &car.front_weight}, {"cg_height", &car.cg_height},
        {"wheelbase", &car.wheelbase},       {"mass", &car.mass},
        {"tire_radius", &car.tire_radius}};
    for (const auto& [name, value] : rear) {
      const auto* p = params.find(name);
      if (p == nullptr || !(p->value > 0)) {
        error = std::string("the car's parameters lack ") + name + " for its rear axle motor";
        return std::nullopt;
      }
      *value = p->value;
    }
  }
  return car;
}

double RegenCar::rear_axle_share(double wheels_nm) const {
  constexpr double kG = 9.81;
  const double b = brake_bias_front;
  if (!(b > 0 && b < 1) || !(mass > 0) || !(tire_radius > 0) || !(wheelbase > 0)) {
    return 0;
  }
  const double decel = std::max(wheels_nm, 0.0) / (mass * tire_radius);
  const double s = (1 - front_weight) - cg_height / wheelbase * decel / kG - rear_share_margin;
  return std::max((s - (1 - b)) / b, 0.0);
}

BrakeSplit blend_brakes(const RegenCar& car, double brake_bar,
                        const std::optional<std::array<double, 4>>& vcu_motor_nm, bool regen) {
  BrakeSplit out;
  const double bar = std::isfinite(brake_bar) ? std::max(brake_bar, 0.0) : 0.0;
  out.brake_bar = bar;
  if (!regen || !(bar > 0) || !car.any_regen()) {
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
  // A rear axle motor (rwd_emrax, firmware/vcu docs/regen.md "rwd_emrax"): its regen is the rear's
  // alone, rear_axle_share() of the brake, so the rear's share of all of it (its hydraulics' and
  // the regen) stays under the ideal at the deceleration; half in each rear slot, through the
  // chain. The VCU bounds it the same way, on what VectorNav measures
  const bool axle_motor = car.rear_axle && !car.hub[2] && !car.hub[3];
  const double axle_share = car.rear_axle_share(wheels_nm);
  for (size_t w = 0; w < 4; ++w) {
    const bool hub = car.hub[w];
    if (!hub && !(axle_motor && w >= 2)) {
      continue;
    }
    const double ratio = hub ? car.hub_ratio : car.final_drive;
    const double eff = hub ? car.hub_gear_eff : car.driveline_eff;
    const double target = hub ? axle[w / 2] / 2 * eff / ratio : wheels_nm * axle_share / 2 * eff / ratio;
    // What the VCU gave last frame (its report lags the ask by one): the ask rises from it by
    // kRegenRamp of the target a frame, and the hydraulics leave out only what it has given (no
    // more than is asked now). At the onset, then, the regen and the hydraulics overlap by at most
    // one ramp step, not the whole regen; past its bounds the VCU's report is what counts
    const double m = (*vcu_motor_nm)[w];
    const double given = std::isfinite(m) && m < 0 ? -m : 0.0;
    out.regen_motor_nm[w] = std::min(target, given + kRegenRamp * target);
    out.regen_wheel_nm += std::min(out.regen_motor_nm[w], given) * ratio / eff;
  }
  const double rest = std::max(wheels_nm - out.regen_wheel_nm, 0.0);
  out.brake_bar = bar * rest / wheels_nm;
  return out;
}

}  // namespace ksu_autonomy
