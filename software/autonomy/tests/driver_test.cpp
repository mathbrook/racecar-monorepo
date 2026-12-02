// The stack's first driver (ksu_autonomy/driver.hpp): the VectorNav into the track's frame,
// the inverse of what ksu_daq_plant sends; and the driver driving only when the VCU lets it,
// finishing after its laps. On the real ac18 plan and the car's parameters.
#include "ksu_autonomy/driver.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

#include "ksu_daq/models/vehicle_params.hpp"
#include "ksu_daq/sim/track.hpp"

using ksu_autonomy::Driver;
using ksu_autonomy::to_track_frame;
using ksu_autonomy::VectorNav;

namespace {

constexpr double kPi = std::numbers::pi;
const std::string kData = KSU_AUTONOMY_DATA_DIR;

// What ksu_daq_plant's CanOut sends for a car at (X, Y, psi) moving (vx, vy), turning r
VectorNav as_the_plant_sends(const ksu_daq::sim::Track& track, double X, double Y, double psi, double vx,
                             double vy, double r, double ay) {
  VectorNav vn;
  track.to_lat_lon(X, Y, vn.lat_deg, vn.lon_deg);
  vn.v_east = vx * std::cos(psi) - vy * std::sin(psi);
  vn.v_north = vx * std::sin(psi) + vy * std::cos(psi);
  vn.yaw_deg = std::remainder(90 - psi * 180 / kPi, 360);
  vn.yaw_rate = -r;
  vn.accel_y = -ay;
  return vn;
}

Driver make_driver(int laps) {
  std::string error;
  auto plan = ksu_daq::sim::Plan::load(kData + "/plans/ac18_" KSU_VEHICLE ".json", error);
  const auto params =
      ksu_daq::models::VehicleParams::load(kData + "/vehicle_params/" KSU_VEHICLE ".toml", error);
  EXPECT_TRUE(plan && params) << error;
  auto follower = ksu_daq::sim::PlanFollower::create(std::move(*plan), *params, error);
  EXPECT_TRUE(follower) << error;
  return Driver(std::move(*follower), params->find("steer_ratio")->value, laps);
}

}  // namespace

TEST(Driver, TheVectorNavBackIntoTheTracksFrame) {
  std::string error;
  const auto track = ksu_daq::sim::Track::load(kData + "/tracks/ac18.json", error);
  ASSERT_TRUE(track) << error;
  for (const double psi : {0.0, 0.7, 2.5, -1.2}) {
    const VectorNav vn = as_the_plant_sends(*track, 41.5, -73.25, psi, 12.0, -0.4, 0.3, 5.0);
    const auto obs = to_track_frame(vn, track->origin_lat, track->origin_lon);
    EXPECT_NEAR(obs.X, 41.5, 1e-6);
    EXPECT_NEAR(obs.Y, -73.25, 1e-6);
    EXPECT_NEAR(std::remainder(obs.psi - psi, 2 * kPi), 0, 1e-9);
    EXPECT_NEAR(obs.vx, 12.0, 1e-9);
    EXPECT_NEAR(obs.vy, -0.4, 1e-9);
    EXPECT_NEAR(obs.r, 0.3, 1e-12);
    EXPECT_NEAR(obs.ay, 5.0, 1e-12);
  }
}

TEST(Driver, NothingUntilTheVcuLetsItDrive) {
  Driver driver = make_driver(1);
  const auto& plan = driver.follower().plan();
  ksu_daq::sim::DriverObs at_start{plan.x[0], plan.y[0], plan.heading[0], 0, 0, 0, 0};
  for (int i = 0; i < 100; ++i) {
    const auto cmd = driver.step(i * 0.01, false, at_start);
    EXPECT_EQ(cmd.torque_nm, 0);
    EXPECT_EQ(cmd.steer_deg, 0);
    EXPECT_EQ(cmd.brake_bar, 0);
    EXPECT_FALSE(cmd.mission_finished);
  }
  EXPECT_EQ(driver.follower().index(), 0u);
}

TEST(Driver, DrivesOffTheLineWhenItCan) {
  Driver driver = make_driver(1);
  const auto& plan = driver.follower().plan();
  ksu_daq::sim::DriverObs at_start{plan.x[0], plan.y[0], plan.heading[0], 0, 0, 0, 0};
  ksu_autonomy::DriveCommand cmd;
  for (int i = 0; i < 20; ++i) {
    cmd = driver.step(i * 0.01, true, at_start);
  }
  EXPECT_GT(cmd.torque_nm, 0);
  EXPECT_LE(cmd.torque_nm, plan.peak_torque);
  EXPECT_LT(std::abs(cmd.steer_deg), 30);
  EXPECT_EQ(cmd.brake_bar, 0);
  EXPECT_FALSE(cmd.mission_finished);
}

TEST(Driver, AfterItsLapsTheMissionsDoneAndItBrakes) {
  Driver driver = make_driver(0);
  const auto& plan = driver.follower().plan();
  ksu_daq::sim::DriverObs at_start{plan.x[0], plan.y[0], plan.heading[0], 5, 0, 0, 0};
  const auto cmd = driver.step(0, true, at_start);
  EXPECT_TRUE(driver.finished());
  EXPECT_TRUE(cmd.mission_finished);
  EXPECT_EQ(cmd.torque_nm, 0);
  EXPECT_GT(cmd.brake_bar, 0);
  // ...and stays done, whatever the VCU says
  EXPECT_TRUE(driver.step(0.01, false, at_start).mission_finished);
}
