#pragma once
// Which car the firmware is for (docs/vehicles.md). The seven cars kmslap
// simulates (five drivetrains on today's car, two on the next-gen car),
// named the same, with the same inverters as protocols/can's
// spec/cars.toml. platformio.ini picks one with -D VEHICLE_<NAME>, along
// with that car's CAN library (custom_vehicle). The node IDs are
// cars.toml's: AMK uses 1, 2, 5, 6, since node n's Actual Values 2 sits at
// n + 2 and would collide.
//
// rwd_emrax builds; 4wd_dti and ng_4wd_dti build natively (tests, SIL)
// while their VCU side is written; the others need their inverters first.
#include <stddef.h>
#include <stdint.h>

#include "motors.hpp"
#include "parameters.hpp"

namespace vehicle {

// Where a motor drives: one hub each, or the rear axle through the chain
// and diff
enum class Position : uint8_t { FL, FR, RL, RR, REAR_AXLE };
enum class InverterKind : uint8_t { CASCADIA_PM100, DTI_HV500, AMK_KW26 };

struct Drive {
  Position position;
  InverterKind inverter;
  const MotorSpec *motor;
  double gear_ratio; // motor revs per wheel rev
  double gear_eff;   // wheel torque = motor torque x gear_ratio x gear_eff
  uint8_t node;      // the inverter's CAN node ID (DTI, AMK); 0 for Cascadia
};

struct Vehicle {
  const char *name;
  const Drive *drives;
  size_t drive_count;
  // The brake pedal travel that's regen only, before the hydraulics
  // (T.3.2.4a: up to 0.9), as a fraction. 0: none (no regen, or rwd_emrax's
  // on top of the hydraulics: max_rear_brake_share). The BSE measures
  // travel; the pedal box needs that free travel before the master
  // cylinders
  double regen_brake_travel;
  // The hydraulics' front share of the brake torque (kmslap's
  // brake_bias_front, the car's vehicle_params): the stack's regen
  // (docs/regen.md, "Driverless") keeps the rear's share no bigger, so
  // regen never moves the balance rearward
  double brake_bias_front;
  // A car whose only regen is at the rear axle (the EMRAX through the
  // chain, rwd_emrax): the rear's hydraulics and its regen together at most
  // this share of all the braking (kmslap's RegenPolicy.max_rear_brake_share),
  // so regen can't move the balance far enough rearward to lock the rear
  // first (docs/regen.md, "rwd_emrax"). 0: the car has front regen, and the
  // hub cars' balance (the rear's regen no more than the bias's share of the
  // front's) holds instead
  double max_rear_brake_share;
};

// kmslap's Car.hub_ratio and hub_gear_eff: ESTIMATES until the hub
// gearbox is chosen; driveline_eff for the EMRAX's chain
constexpr double HUB_RATIO = 13.0;
constexpr double HUB_GEAR_EFF = 0.97;
constexpr double CHAIN_EFF = 0.95;

constexpr Drive RWD_EMRAX_DRIVES[] = {
    {Position::REAR_AXLE, InverterKind::CASCADIA_PM100, &motors::EMRAX_228_HV,
     GEAR_RATIO, CHAIN_EFF, 0},
};
constexpr Drive AWD_EMRAX_DTI_DRIVES[] = {
    {Position::REAR_AXLE, InverterKind::CASCADIA_PM100, &motors::EMRAX_228_HV,
     GEAR_RATIO, CHAIN_EFF, 0},
    {Position::FL, InverterKind::DTI_HV500, &motors::DTI_FMOT,
     HUB_RATIO, HUB_GEAR_EFF, 1},
    {Position::FR, InverterKind::DTI_HV500, &motors::DTI_FMOT,
     HUB_RATIO, HUB_GEAR_EFF, 2},
};
constexpr Drive AWD_EMRAX_AMK_DRIVES[] = {
    {Position::REAR_AXLE, InverterKind::CASCADIA_PM100, &motors::EMRAX_228_HV,
     GEAR_RATIO, CHAIN_EFF, 0},
    {Position::FL, InverterKind::AMK_KW26, &motors::AMK_DD5,
     HUB_RATIO, HUB_GEAR_EFF, 1},
    {Position::FR, InverterKind::AMK_KW26, &motors::AMK_DD5,
     HUB_RATIO, HUB_GEAR_EFF, 2},
};
constexpr Drive FOUR_WD_DTI_DRIVES[] = {
    {Position::FL, InverterKind::DTI_HV500, &motors::DTI_FMOT,
     HUB_RATIO, HUB_GEAR_EFF, 1},
    {Position::FR, InverterKind::DTI_HV500, &motors::DTI_FMOT,
     HUB_RATIO, HUB_GEAR_EFF, 2},
    {Position::RL, InverterKind::DTI_HV500, &motors::DTI_FMOT,
     HUB_RATIO, HUB_GEAR_EFF, 3},
    {Position::RR, InverterKind::DTI_HV500, &motors::DTI_FMOT,
     HUB_RATIO, HUB_GEAR_EFF, 4},
};
constexpr Drive FOUR_WD_AMK_DRIVES[] = {
    {Position::FL, InverterKind::AMK_KW26, &motors::AMK_DD5,
     HUB_RATIO, HUB_GEAR_EFF, 1},
    {Position::FR, InverterKind::AMK_KW26, &motors::AMK_DD5,
     HUB_RATIO, HUB_GEAR_EFF, 2},
    {Position::RL, InverterKind::AMK_KW26, &motors::AMK_DD5,
     HUB_RATIO, HUB_GEAR_EFF, 5},
    {Position::RR, InverterKind::AMK_KW26, &motors::AMK_DD5,
     HUB_RATIO, HUB_GEAR_EFF, 6},
};

template <size_t N>
constexpr Vehicle make(const char *name, const Drive (&drives)[N],
                       double regen_brake_travel, double brake_bias_front,
                       double max_rear_brake_share = 0) {
  return {name, drives, N, regen_brake_travel, brake_bias_front,
          max_rear_brake_share};
}

constexpr Vehicle ALL[] = {
    // The hub cars: kmslap's 0.9 (laptime.run's default with hub motors).
    // The brake bias: kmslap's, today's car 0.65, the next-gen car's ideal
    // for 1.3 g (car/nextgen.py ideal_brake_bias).
    // rwd_emrax: no regen travel (its pedal box works the hydraulics from
    // the start), regen on top of them at the rear, the rear's share of all
    // braking at most kmslap's 0.55 (docs/regen.md, "rwd_emrax")
    make("rwd_emrax", RWD_EMRAX_DRIVES, 0.0, 0.65, 0.55),
    make("awd_emrax_dti", AWD_EMRAX_DTI_DRIVES, 0.9, 0.65),
    make("awd_emrax_amk", AWD_EMRAX_AMK_DRIVES, 0.9, 0.65),
    make("4wd_dti", FOUR_WD_DTI_DRIVES, 0.9, 0.65),
    make("4wd_amk", FOUR_WD_AMK_DRIVES, 0.9, 0.65),
    // The next-gen car (kmslap car/nextgen.py): the 4wd drivetrains in another
    // car (its mass, geometry and tires: car_model.hpp)
    make("ng_4wd_dti", FOUR_WD_DTI_DRIVES, 0.9, 0.728),
    make("ng_4wd_amk", FOUR_WD_AMK_DRIVES, 0.9, 0.728),
};

// The one this build is for, and which inverter code it needs
#if defined(VEHICLE_RWD_EMRAX)
static constexpr const Vehicle &THIS = ALL[0];
#define VEHICLE_HAS_CASCADIA 1
#elif defined(VEHICLE_4WD_DTI)
static constexpr const Vehicle &THIS = ALL[3];
#define VEHICLE_HAS_DTI 1
#elif defined(VEHICLE_NG_4WD_DTI)
static constexpr const Vehicle &THIS = ALL[5];
#define VEHICLE_HAS_DTI 1
#define VEHICLE_NEXTGEN 1
#elif defined(VEHICLE_AWD_EMRAX_DTI) || defined(VEHICLE_AWD_EMRAX_AMK) ||      \
    defined(VEHICLE_4WD_AMK) || defined(VEHICLE_NG_4WD_AMK)
#error "only rwd_emrax, 4wd_dti and ng_4wd_dti build so far: this car's inverters aren't written yet (docs/vehicles.md)"
#else
#error "no vehicle chosen: platformio.ini sets -D VEHICLE_<NAME>"
#endif

} // namespace vehicle
