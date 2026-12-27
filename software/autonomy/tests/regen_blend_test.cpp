// The stack's braking, regen first (#557): regen_blend.hpp
#include "ksu_autonomy/regen_blend.hpp"

#include <gtest/gtest.h>

using ksu_autonomy::blend_brakes;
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
  const auto s = blend_brakes(c, 40, std::nullopt, true);  // 600 N m at the wheels
  EXPECT_NEAR(s.regen_motor_nm[0], 600 * 0.728 / 2 * 0.97 / 13, 1e-9);
  EXPECT_NEAR(s.regen_motor_nm[1], s.regen_motor_nm[0], 1e-12);
  EXPECT_NEAR(s.regen_motor_nm[2], 600 * 0.272 / 2 * 0.97 / 13, 1e-9);
  // Nothing from the VCU yet: all hydraulic
  EXPECT_DOUBLE_EQ(s.brake_bar, 40);
}

TEST(RegenBlend, TheHydraulicsTakeWhatTheVcuDoesntGive) {
  const RegenCar c = hub_car();
  // The VCU gives 300 N m at the wheels of the 600 asked for
  const double m = 300.0 / 4 * 0.97 / 13;
  const auto half = blend_brakes(c, 40, std::array<double, 4>{-m, -m, -m, -m}, true);
  EXPECT_NEAR(half.regen_wheel_nm, 300, 1e-9);
  EXPECT_NEAR(half.brake_bar, 20, 1e-9);
  // All of it: no hydraulics
  const double all = 600.0 / 4 * 0.97 / 13;
  EXPECT_NEAR(blend_brakes(c, 40, std::array<double, 4>{-all, -all, -all, -all}, true).brake_bar, 0, 1e-9);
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
  EXPECT_EQ(blend_brakes(c, 0, std::nullopt, true).regen_motor_nm[0], 0);
  // rwd_emrax: no hub motors
  c.hub = {false, false, false, false};
  const auto rwd = blend_brakes(c, 40, std::nullopt, true);
  EXPECT_DOUBLE_EQ(rwd.brake_bar, 40);
  EXPECT_EQ(rwd.regen_motor_nm[2], 0);
}

TEST(RegenBlend, FromTheCarsParameters) {
  std::string error;
  for (const char* v : {"ng_4wd_dti", "rwd_emrax", "awd_emrax_dti"}) {
    const auto params =
        ksu_daq::models::VehicleParams::load(std::string(KSU_AUTONOMY_DATA_DIR) + "/vehicle_params/" + v + ".toml", error);
    ASSERT_TRUE(params) << error;
    const auto car = RegenCar::from(*params, error);
    ASSERT_TRUE(car) << error;
    EXPECT_GT(car->max_brake_torque, 0);
    const std::string name = v;
    EXPECT_EQ(car->hub[0], name != "rwd_emrax") << v;
    EXPECT_EQ(car->hub[3], name == "ng_4wd_dti") << v;
  }
}
