#pragma once
// What the VCU believes about the car, for what needs a model of it
// (traction control's controller, the torque split by axle load): kmslap's
// numbers (python-data-analysis, FirmwareController.config, Car; the
// next-gen car's from car/nextgen.py NextGen, with the DTI hubs)
namespace car_model {

constexpr double G = 9.81;
#if defined(VEHICLE_NG_4WD_DTI) || defined(VEHICLE_NG_4WD_AMK)
constexpr double MASS_KG = 292.5;
constexpr double CG_HEIGHT_M = 0.292;
constexpr double WHEELBASE_M = 1.55;
constexpr double CG_TO_FRONT_M = 0.802; // front axle to CG
#else
constexpr double MASS_KG = 285.0;
constexpr double CG_HEIGHT_M = 0.2751;
constexpr double WHEELBASE_M = 1.61544;
constexpr double CG_TO_FRONT_M = 0.80772; // front axle to CG
#endif
// Static weight on the front axle, as a fraction
constexpr double FRONT_WEIGHT = 1.0 - CG_TO_FRONT_M / WHEELBASE_M;
constexpr double CLA = 1.69;        // lift coefficient x area, m^2
constexpr double CDA = 1.3;         // drag coefficient x area, m^2
constexpr double RHO = 1.226;       // air, kg/m^3
constexpr double CRR = 0.015;       // rolling resistance
constexpr double AERO_FRONT = 0.45; // share of downforce on the front axle
// The hydraulic brakes' torque at full pressure, all four wheels (kmslap's
// max_brake_torque, an ESTIMATE on both cars), and that pressure: the stack's
// dv_brake_pressure scale (its RegenCar.full_brake_bar). The rear-only regen
// balance (docs/regen.md, "rwd_emrax") reads the hydraulics' torque from these
constexpr double MAX_BRAKE_TORQUE_NM = 1500.0;
constexpr double FULL_BRAKE_BAR = 100.0;

} // namespace car_model
