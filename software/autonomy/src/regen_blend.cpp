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
  // rwd_* and awd_emrax_* the EMRAX at the rear axle
  const std::string& v = params.vehicle();
  const bool four = v.find("4wd") != std::string::npos;
  const bool front = four || v.rfind("awd", 0) == 0;
  car.hub = {front, front, four, four};
  car.rear_axle = v.rfind("rwd", 0) == 0 || v.rfind("awd_emrax", 0) == 0;
  if (car.rear_axle) {
    const auto* ratio = params.find("final_drive");
    const auto* eff = params.find("driveline_eff");
    if (ratio == nullptr || eff == nullptr || !(ratio->value > 0) || !(eff->value > 0)) {
      error = "the car's parameters lack final_drive or driveline_eff for its rear axle motor";
      return std::nullopt;
    }
    car.final_drive = ratio->value;
    car.driveline_eff = eff->value;
  }
  return car;
}

double RegenCar::rear_axle_share() const {
  const double b = brake_bias_front, s = max_rear_brake_share;
  if (!(b > 0 && b < 1) || !(s > 0 && s < 1)) {
    return 0;
  }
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
  // The brake torque asked for at the wheels, each axle the hydraulics' share, each wheel half its
  // axle's; a motor's regen at its wheel is through the gearbox the other way (x ratio / eff)
  const double wheels_nm = bar / car.full_brake_bar * car.max_brake_torque;
  const double axle[2] = {wheels_nm * car.brake_bias_front, wheels_nm * (1 - car.brake_bias_front)};
  for (size_t w = 0; w < 4; ++w) {
    if (car.hub[w]) {
      out.regen_motor_nm[w] = axle[w / 2] / 2 * car.hub_gear_eff / car.hub_ratio;
    }
  }
  // A rear axle motor (rwd_emrax, firmware/vcu docs/regen.md "rwd_emrax"): its regen is the rear's
  // alone, rear_axle_share() of the brake, so the rear's share of all of it (its hydraulics' and
  // the regen) stays max_rear_brake_share; half in each rear slot. Not with rear hubs (no car has both)
  const bool axle_motor = car.rear_axle && !car.hub[2] && !car.hub[3];
  if (axle_motor) {
    // With front hubs (awd_emrax_*) the rear's is the bias's share, as the hub cars'
    const double share = car.any_hub() ? 1 - car.brake_bias_front : car.rear_axle_share();
    const double motor = wheels_nm * share * car.driveline_eff / car.final_drive;
    out.regen_motor_nm[2] = out.regen_motor_nm[3] = motor / 2;
  }
  // What the VCU gives (its last command), and the hydraulics the rest
  if (vcu_motor_nm) {
    for (size_t w = 0; w < 4; ++w) {
      const double m = (*vcu_motor_nm)[w];
      if (!std::isfinite(m) || !(m < 0)) {
        continue;
      }
      if (car.hub[w]) {
        out.regen_wheel_nm += -m * car.hub_ratio / car.hub_gear_eff;
      } else if (axle_motor && w >= 2) {
        out.regen_wheel_nm += -m * car.final_drive / car.driveline_eff;
      }
    }
  }
  const double rest = std::max(wheels_nm - out.regen_wheel_nm, 0.0);
  out.brake_bar = bar * rest / wheels_nm;
  return out;
}

}  // namespace ksu_autonomy
