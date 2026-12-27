// The stack's first driver (ksu_autonomy/driver.hpp): the VectorNav into the track's frame,
// the inverse of what ksu_daq_plant sends; and the driver driving only when the VCU lets it,
// finishing after its laps. On the real ac18 plan and the car's parameters.
#include "ksu_autonomy/driver.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <fstream>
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
  // Its laps done (none), still rolling: braking to the stop past the line, not yet done
  ksu_daq::sim::DriverObs rolling{plan.x[0], plan.y[0], plan.heading[0], 5, 0, 0, 0};
  auto rolling_cmd = driver.step(0, true, rolling);
  EXPECT_FALSE(driver.finished());
  EXPECT_FALSE(rolling_cmd.mission_finished);
  ksu_daq::sim::DriverObs at_start{plan.x[0], plan.y[0], plan.heading[0], 0, 0, 0, 0};
  const auto cmd = driver.step(0.01, true, at_start);
  EXPECT_TRUE(driver.finished());
  EXPECT_TRUE(cmd.mission_finished);
  EXPECT_EQ(cmd.torque_nm, 0);
  EXPECT_GT(cmd.brake_bar, 0);
  // ...and stays done, whatever the VCU says
  EXPECT_TRUE(driver.step(0.02, false, at_start).mission_finished);
}

// Trackdrive (#537): a lap plan has no stop of its own. After its laps the driver brakes to a stop
// kStopPastM past the line, inside the 30 m zone, and only then says the mission is done
TEST(Driver, TrackdriveStopsPastTheLineAfterItsLaps) {
  std::string error;
  auto plan = ksu_daq::sim::Plan::load(kData + "/plans/ac18_trackdrive_" KSU_VEHICLE ".json", error);
  const auto params =
      ksu_daq::models::VehicleParams::load(kData + "/vehicle_params/" KSU_VEHICLE ".toml", error);
  ASSERT_TRUE(plan && params) << error;
  ASSERT_TRUE(plan->closed);
  auto follower = ksu_daq::sim::PlanFollower::create(std::move(*plan), *params, error);
  ASSERT_TRUE(follower) << error;
  Driver driver(std::move(*follower), params->find("steer_ratio")->value, 1);
  const auto& p = driver.follower().plan();
  const auto at = [&](size_t i, double v) {
    return ksu_daq::sim::DriverObs{p.x[i], p.y[i], p.heading[i], v, 0, 0, 0};
  };
  // Round the lap on the line at the plan's speed, then over the line
  double t = 0;
  for (size_t i = 0; i < p.s.size(); i += 20, t += 0.1) {
    EXPECT_FALSE(driver.step(t, true, at(i, p.v[i])).mission_finished);
  }
  const size_t past = size_t(std::lower_bound(p.s.begin(), p.s.end(), 5.0) - p.s.begin());
  auto cmd = driver.step(t, true, at(past, 15));
  EXPECT_EQ(driver.laps_done(), 1);
  // 5 m past the line at 15 m/s, 10 m from the stop: braking, no torque, not done
  EXPECT_EQ(cmd.torque_nm, 0);
  EXPECT_GT(cmd.brake_bar, 0);
  EXPECT_FALSE(cmd.mission_finished);
  // Stopped at the stop: done, braking
  const size_t stop = size_t(std::lower_bound(p.s.begin(), p.s.end(), Driver::kStopPastM) - p.s.begin());
  cmd = driver.step(t + 0.01, true, at(stop, 0));
  EXPECT_TRUE(cmd.mission_finished);
  EXPECT_GT(cmd.brake_bar, 0);
  EXPECT_LE(Driver::kStopPastM, 30 / 2);  // half the stop zone (DD.4.5), as the DV plans stop
}

TEST(InspectionDriver, NothingUntilTheVcuLetsItDrive) {
  ksu_autonomy::InspectionDriver driver;
  for (int i = 0; i < 100; ++i) {
    const auto cmd = driver.step(i * 0.01, false, 0);
    EXPECT_EQ(cmd.torque_nm, 0);
    EXPECT_EQ(cmd.steer_deg, 0);
  }
}

TEST(InspectionDriver, SweepsTheSteeringBothWaysAndTurnsTheDrivetrainSlowly_DO_1_3) {
  using ksu_autonomy::InspectionDriver;
  InspectionDriver driver;
  double lo = 0, hi = 0, last = 0;
  int crossings = 0;
  double rpm = 0;
  for (int i = 0; i < 2600; ++i) {  // its 26 s drive
    const auto cmd = driver.step(100 + i * 0.01, true, rpm);
    EXPECT_FALSE(cmd.mission_finished);
    EXPECT_EQ(cmd.brake_bar, 0);
    EXPECT_GE(cmd.torque_nm, 0);
    EXPECT_LE(cmd.torque_nm, InspectionDriver::kTorqueMaxNm);
    rpm += cmd.torque_nm * 0.5 * 0.01;  // a free-spinning drivetrain, 0.5 rpm/s per N m
    EXPECT_LE(rpm, 1.5 * InspectionDriver::kWheelRpm);
    lo = std::min(lo, cmd.steer_deg);
    hi = std::max(hi, cmd.steer_deg);
    crossings += i > 0 && (last < 0) != (cmd.steer_deg < 0);
    last = cmd.steer_deg;
  }
  EXPECT_NEAR(hi, InspectionDriver::kSteerDeg, 0.5);
  EXPECT_NEAR(lo, -InspectionDriver::kSteerDeg, 0.5);
  EXPECT_LE(InspectionDriver::kSteerDeg, 30);  // what the VCU lets through
  // A sweep of rising frequency: 0.1 to 0.6 Hz over 24 s is 8.4 cycles, 0.6 Hz for the last 2 s 1.2
  EXPECT_NEAR(crossings, 2 * 9.6, 2);
  // ...and the drivetrain settled at its slow speed, from a standstill
  EXPECT_NEAR(rpm, InspectionDriver::kWheelRpm, 2);
  EXPECT_EQ(driver.step(125, true, 2 * InspectionDriver::kWheelRpm).torque_nm, 0);  // too fast: none
}

// #543: the mission is the stack's: kDriveS into its drive it stops and asks for Finished, and
// keeps asking (with the brakes, no torque, the steering straight) whatever the VCU says
TEST(InspectionDriver, AsksForFinishedAfterItsDrive_DO_1_3_2) {
  using ksu_autonomy::InspectionDriver;
  InspectionDriver driver;
  EXPECT_FALSE(driver.step(50, false, 0).mission_finished);  // not before it has driven
  EXPECT_FALSE(driver.step(100, true, 0).mission_finished);
  EXPECT_FALSE(driver.step(100 + InspectionDriver::kDriveS - 0.01, true, 0).mission_finished);
  EXPECT_FALSE(driver.finished());
  for (const bool driving : {true, false}) {
    const auto cmd = driver.step(100 + InspectionDriver::kDriveS + (driving ? 0 : 1), driving, 30);
    EXPECT_TRUE(cmd.mission_finished);
    EXPECT_EQ(cmd.torque_nm, 0);
    EXPECT_EQ(cmd.steer_deg, 0);
    EXPECT_GT(cmd.brake_bar, 0);
  }
  EXPECT_TRUE(driver.finished());
  // 25-30 s after Go (DO.1.3.2): the drive starts with Driving, at Go to the buzzer's 2.15 s after
  EXPECT_GE(InspectionDriver::kDriveS, 25);
  EXPECT_LE(InspectionDriver::kDriveS + 2.15 + 0.5, 30);
}

// #499: a fast DV plan carries the limits the stack's own planner drives an unmapped track at;
// the conservative plans don't, and the planner keeps its own
TEST(PlannerLimits, FromTheFastPlansAndNotTheConservativeOnes) {
  using ksu_autonomy::PlannerConfig;
  std::string error;
  PlannerConfig own;
  PlannerConfig fast;
  ASSERT_TRUE(ksu_autonomy::planner_limits_from_plan(kData + "/plans/dv_autocross_1_ng_4wd_dti_fast.json",
                                                     fast, error))
      << error;
  EXPECT_GT(fast.speed_max, own.speed_max);
  EXPECT_GT(fast.lateral_accel, own.lateral_accel);
  EXPECT_GT(fast.accel, own.accel);
  EXPECT_GT(fast.brake, own.brake);
  EXPECT_EQ(fast.horizon_m, own.horizon_m);  // nothing else

  PlannerConfig conservative;
  ASSERT_TRUE(ksu_autonomy::planner_limits_from_plan(kData + "/plans/dv_autocross_1_ng_4wd_dti.json",
                                                     conservative, error))
      << error;
  EXPECT_EQ(conservative.speed_max, own.speed_max);
  EXPECT_EQ(conservative.lateral_accel, own.lateral_accel);
  EXPECT_EQ(conservative.accel, own.accel);
  EXPECT_EQ(conservative.brake, own.brake);
}

TEST(PlannerLimits, ABadLimitOrNoFileIsAnError) {
  using ksu_autonomy::PlannerConfig;
  std::string error;
  PlannerConfig config;
  EXPECT_FALSE(ksu_autonomy::planner_limits_from_plan("/nonexistent/plan.json", config, error));
  const std::string path = testing::TempDir() + "/bad_plan.json";
  {
    std::ofstream(path) << R"({"plan": {"mapped": {"speed_max": 15, "lateral_accel": -1}}})";
  }
  EXPECT_FALSE(ksu_autonomy::planner_limits_from_plan(path, config, error));
  EXPECT_NE(error.find("lateral_accel"), std::string::npos) << error;
  EXPECT_EQ(config.speed_max, PlannerConfig{}.speed_max);  // left as it was
}

// #445: while it follows the plan, the driver asks torque vectoring for the plan's yaw rate
// where the car is (its feedforward at the car's speed); not before it drives, nor once it's done
TEST(Driver, AsksForThePlansYawRateWhileItDrives) {
  Driver driver = make_driver(1);
  const auto& plan = driver.follower().plan();
  // Somewhere the plan turns, at its speed there (within the follower's first search window)
  size_t i = 0;
  for (size_t j = 0; j < std::min<size_t>(plan.k.size(), 150); ++j) {
    if (std::abs(plan.k[j]) > std::abs(plan.k[i])) {
      i = j;
    }
  }
  const ksu_daq::sim::DriverObs there{
      plan.x[i], plan.y[i], plan.heading[i] - plan.beta_ff[i], plan.v[i], 0, plan.yaw_ff[i], 0};
  EXPECT_FALSE(driver.step(0, false, there).yaw_request);
  const auto cmd = driver.step(0.01, true, there);
  ASSERT_TRUE(cmd.yaw_request);
  const size_t at = driver.follower().index();
  ASSERT_LE(at > i ? at - i : i - at, 1u);
  // The plan's yaw rate there, scaled to the car's speed (the same here)
  EXPECT_NEAR(cmd.yaw_request_rate, plan.yaw_ff[at] * plan.v[i] / std::max(plan.v[at], 1.0), 1e-9);
  EXPECT_GT(std::abs(cmd.yaw_request_steer_rad), 0.01);
  EXPECT_EQ(cmd.yaw_request_rate > 0, cmd.yaw_request_steer_rad > 0);  // the same way

  Driver done = make_driver(0);
  EXPECT_FALSE(done.step(0, true, there).yaw_request);
}
