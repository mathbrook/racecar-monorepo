// The stack's braking, regen first (#557): regen_blend.hpp
#include "ksu_autonomy/regen_blend.hpp"

#include <gtest/gtest.h>

#include <algorithm>

using ksu_autonomy::blend_brakes;
using ksu_autonomy::BrakeSplit;
using ksu_autonomy::RegenCar;

namespace {

RegenCar hub_car() {
  RegenCar c;
  c.max_brake_torque = 1500;
  c.full_brake_bar = 100;
  c.brake_bias_front = 0.728;
  c.hub_ratio = 13;
  c.hub_gear_eff = 0.97;
  c.hub = {true, true, true, true};
  return c;
}

}  // namespace

TEST(RegenBlend, AsksEachMotorItsAxlesBiasShare) {
  const RegenCar c = hub_car();
  // 600 N m at the wheels; the VCU gives all it was asked for, so the ask is the whole target
  const double front = 600 * 0.728 / 2 * 0.97 / 13, rear = 600 * 0.272 / 2 * 0.97 / 13;
  const auto s = blend_brakes(c, 40, std::array<double, 4>{-front, -front, -rear, -rear}, true);
  EXPECT_NEAR(s.regen_motor_nm[0], front, 1e-9);
  EXPECT_NEAR(s.regen_motor_nm[1], s.regen_motor_nm[0], 1e-12);
  EXPECT_NEAR(s.regen_motor_nm[2], rear, 1e-9);
  EXPECT_NEAR(s.brake_bar, 0, 1e-9);
}

TEST(RegenBlend, AStaleReportAsksForNoRegen) {
  // The VCU's report stale: it may still be giving what it was asked for, so none is asked (it drops
  // it) and the hydraulics take it all: never both in full
  const auto s = blend_brakes(hub_car(), 40, std::nullopt, true);
  for (double r : s.regen_motor_nm) {
    EXPECT_EQ(r, 0);
  }
  EXPECT_DOUBLE_EQ(s.brake_bar, 40);
}

TEST(RegenBlend, AtTheOnsetRegenRampsAndOverlapsTheHydraulicsByAStepAtMost) {
  // A brake from nothing; the VCU gives what it's asked for, its report a frame late
  const RegenCar c = hub_car();
  const double wheels = 600;       // 40 bar
  std::array<double, 4> report{};  // driving: no regen reported
  double worst = 0;
  BrakeSplit s;
  for (int frame = 0; frame < 8; ++frame) {
    s = blend_brakes(c, 40, report, true);
    // What brakes the car this frame: the hydraulics asked for, and the regen the VCU gives (as asked)
    double regen = 0;
    for (size_t w = 0; w < 4; ++w) {
      regen += s.regen_motor_nm[w] * c.hub_ratio / c.hub_gear_eff;
      report[w] = -s.regen_motor_nm[w];
    }
    const double total = s.brake_bar / c.full_brake_bar * c.max_brake_torque + regen;
    worst = std::max(worst, total - wheels);
    EXPECT_GE(total, wheels - 1e-9) << frame;  // never short of what's asked
  }
  EXPECT_LE(worst, ksu_autonomy::kRegenRamp * wheels + 1e-9);  // one ramp step, not the regen twice
  EXPECT_NEAR(s.brake_bar, 0, 1e-9);                           // then all regen
}

TEST(RegenBlend, TheHydraulicsTakeWhatTheVcuDoesntGive) {
  const RegenCar c = hub_car();
  // The VCU gives 300 N m at the wheels of the 600 asked for
  const double m = 300.0 / 4 * 0.97 / 13;
  const auto half = blend_brakes(c, 40, std::array<double, 4>{-m, -m, -m, -m}, true);
  EXPECT_NEAR(half.regen_wheel_nm, 300, 1e-9);
  EXPECT_NEAR(half.brake_bar, 20, 1e-9);
  // All of it (each motor its axle's share): no hydraulics
  const double f = 600.0 * 0.728 / 2 * 0.97 / 13, r = 600.0 * 0.272 / 2 * 0.97 / 13;
  EXPECT_NEAR(blend_brakes(c, 40, std::array<double, 4>{-f, -f, -r, -r}, true).brake_bar, 0, 1e-9);
  // More than asked of a motor reported counts as no more than asked: the hydraulics don't go short
  const double even = 600.0 / 4 * 0.97 / 13;  // the rears over their share, the fronts under
  EXPECT_GT(blend_brakes(c, 40, std::array<double, 4>{-even, -even, -even, -even}, true).brake_bar, 0);
  // Driving torque reported counts for nothing
  EXPECT_DOUBLE_EQ(blend_brakes(c, 40, std::array<double, 4>{5, 5, 5, 5}, true).brake_bar, 40);
}

TEST(RegenBlend, NoneWhenNotAskedForOrNoHubs) {
  RegenCar c = hub_car();
  const double m = 300.0 / 4 * 0.97 / 13;
  // The stack doesn't drive, aborted or holding for Finished: all hydraulic, nothing asked
  const auto off = blend_brakes(c, 40, std::array<double, 4>{-m, -m, -m, -m}, false);
  EXPECT_DOUBLE_EQ(off.brake_bar, 40);
  for (double r : off.regen_motor_nm) {
    EXPECT_EQ(r, 0);
  }
  // No brake: nothing
  EXPECT_EQ(blend_brakes(c, 0, std::array<double, 4>{}, true).regen_motor_nm[0], 0);
  // rwd_emrax: no hub motors
  c.hub = {false, false, false, false};
  const auto none = blend_brakes(c, 40, std::nullopt, true);
  EXPECT_DOUBLE_EQ(none.brake_bar, 40);
  EXPECT_EQ(none.regen_motor_nm[2], 0);
}

namespace {

// rwd_emrax: the EMRAX at the rear axle, through the chain (firmware/vcu docs/regen.md "rwd_emrax")
RegenCar rwd_car() {
  RegenCar c;
  c.max_brake_torque = 1500;
  c.full_brake_bar = 100;
  c.brake_bias_front = 0.65;
  c.rear_axle = true;
  c.final_drive = 4.18;
  c.driveline_eff = 0.95;
  c.front_weight = 0.5;
  c.cg_height = 0.2751;
  c.wheelbase = 1.61544;
  c.mass = 285;
  c.tire_radius = 0.229;
  return c;
}

}  // namespace

TEST(RegenBlend, RearAxleMotorKeepsTheRearUnderItsIdealShare) {
  const RegenCar c = rwd_car();
  // 10 bar: 150 N m at the wheels, 0.234 g; the rear's most share 0.45 - 0.1703 x 0.234 = 0.410,
  // so the EMRAX (0.410 - 0.35) / 0.65 of the brake and the hydraulics the rest
  const double decel_g = 150.0 / (285 * 0.229) / 9.81;
  const double s = 0.45 - 0.2751 / 1.61544 * decel_g;
  const double k = (s - 0.35) / 0.65;
  EXPECT_NEAR(c.rear_axle_share(150), k, 1e-9);
  const double motor = 150 * k * 0.95 / 4.18;
  // At the onset (the VCU giving nothing yet): a ramp step of it, the hydraulics all of the brake
  const auto first = blend_brakes(c, 10, std::array<double, 4>{}, true);
  EXPECT_NEAR(first.regen_motor_nm[2] + first.regen_motor_nm[3], ksu_autonomy::kRegenRamp * motor, 1e-9);
  EXPECT_NEAR(first.regen_motor_nm[2], first.regen_motor_nm[3], 1e-12);
  EXPECT_EQ(first.regen_motor_nm[0], 0);
  EXPECT_DOUBLE_EQ(first.brake_bar, 10);
  // The VCU gives all of it, halved in the rear slots: the hydraulics the rest, the rear's share s
  const auto given = blend_brakes(c, 10, std::array<double, 4>{0, 0, -motor / 2, -motor / 2}, true);
  EXPECT_NEAR(given.regen_motor_nm[2] + given.regen_motor_nm[3], motor, 1e-9);
  const double hydraulic = given.brake_bar / 100 * 1500;
  EXPECT_NEAR(hydraulic + given.regen_wheel_nm, 150, 1e-9);
  EXPECT_NEAR((hydraulic * 0.35 + given.regen_wheel_nm) / 150, s, 1e-9);
  // Medium braking asks less; hard (past 0.59 g, 30 bar here) none: the hydraulic bias alone
  EXPECT_LT(c.rear_axle_share(250), k);
  EXPECT_GT(c.rear_axle_share(250), 0);
  EXPECT_EQ(c.rear_axle_share(0.6 * 9.81 * 285 * 0.229), 0);
  EXPECT_EQ(blend_brakes(c, 40, std::array<double, 4>{}, true).regen_motor_nm[2], 0);
  // Stale (nothing from the VCU) or not asked: all hydraulic
  EXPECT_DOUBLE_EQ(blend_brakes(c, 10, std::nullopt, true).brake_bar, 10);
  EXPECT_EQ(blend_brakes(c, 10, std::nullopt, true).regen_motor_nm[2], 0);
  EXPECT_EQ(blend_brakes(c, 10, std::array<double, 4>{0, 0, -1, -1}, false).regen_motor_nm[2], 0);
}

TEST(RegenBlend, FromTheCarsParameters) {
  std::string error;
  for (const char* v : {"ng_4wd_dti", "rwd_emrax", "awd_emrax_dti"}) {
    const auto params = ksu_daq::models::VehicleParams::load(
        std::string(KSU_AUTONOMY_DATA_DIR) + "/vehicle_params/" + v + ".toml", error);
    ASSERT_TRUE(params) << error;
    const auto car = RegenCar::from(*params, error);
    ASSERT_TRUE(car) << error;
    EXPECT_GT(car->max_brake_torque, 0);
    const std::string name = v;
    EXPECT_EQ(car->hub[0], name != "rwd_emrax") << v;
    EXPECT_EQ(car->hub[3], name == "ng_4wd_dti") << v;
    EXPECT_EQ(car->rear_axle, name == "rwd_emrax") << v;
    EXPECT_TRUE(car->any_regen()) << v;
    if (car->rear_axle) {
      EXPECT_GT(car->final_drive, 1) << v;
      EXPECT_GT(car->driveline_eff, 0) << v;
      EXPECT_DOUBLE_EQ(car->front_weight, 0.5) << v;
      EXPECT_GT(car->cg_height, 0.2) << v;
    }
  }
}
