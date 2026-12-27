// MappedDriver (ksu_autonomy/driver.hpp) end to end on the real dv_autocross_1: a kinematic
// car, a perfect cone sensor with a field of view and range, no true track given to the driver.
// It must map, plan, drive the lap and stop past the finish line, without touching a cone.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>

#include "ksu_autonomy/driver.hpp"
#include "ksu_autonomy/supervisor.hpp"
#include "ksu_daq/models/vehicle_params.hpp"
#include "ksu_daq/sim/track.hpp"

using namespace ksu_autonomy;

namespace {

const std::string kData = KSU_AUTONOMY_DATA_DIR;

struct Result {
  bool finished = false;
  double t = 0, off_line = 0, final_speed = 0, x = 0, y = 0;
  size_t cones_hit = 0, mapped = 0;
  double stopped_past_finish_m = 0;
  // The supervisor's corridor check alongside (only watching: the car drives on), and the
  // largest change of the follower's lateral error at a replan (the line jumping)
  bool line_lost = false;
  double line_lost_at = -1;
  std::string line_lost_why;
  double replan_jump_m = 0;
};

// What the test changes about the run: cones the sensor never sees, and where the car is staged
struct Options {
  std::function<bool(const ksu_daq::sim::Cone&)> hidden;  // cones the sensor never reports
  double stage_m = 0;                                     // the car starts this far along its heading
  double steering_stuck_at = -1;                          // from then on the front wheels stay straight
};

Result drive(const std::string& track_name, double seconds, const Options& options = {}) {
  std::string error;
  auto track = ksu_daq::sim::Track::load(kData + "/tracks/" + track_name + ".json", error);
  auto gains =
      ksu_daq::sim::Plan::load(kData + "/plans/" + track_name + "_" KSU_VEHICLE ".json", error, false);
  const auto params =
      ksu_daq::models::VehicleParams::load(kData + "/vehicle_params/" KSU_VEHICLE ".toml", error);
  EXPECT_TRUE(track && gains && params) << error;
  auto driver = MappedDriver::create(std::move(*gains), *params, error);
  EXPECT_TRUE(driver) << error;
  const double wheelbase = params->find("wheelbase")->value, ratio = params->find("steer_ratio")->value;
  (void)ratio;

  ksu_daq::sim::DriverObs obs{track->x[0] + options.stage_m * std::cos(track->heading[0]),
                              track->y[0] + options.stage_m * std::sin(track->heading[0]),
                              track->heading[0],
                              0,
                              0,
                              0,
                              0};
  std::cout << "start " << obs.X << ", " << obs.Y << " heading " << obs.psi << "\n";
  Result result;
  Supervisor supervisor;
  std::vector<size_t> hit;
  const double dt = 0.01;
  double v = 0, last_scan = -1;
  for (double t = 0; t < seconds; t += dt) {
    if (t - last_scan >= 0.05) {  // a 20 Hz sensor, 20 m range, 90 deg each way
      last_scan = t;
      std::vector<Detection> d;
      const double c = std::cos(obs.psi), s = std::sin(obs.psi);
      for (const auto& k : track->cones) {
        if (k.role == "spare" || (options.hidden && options.hidden(k))) {
          continue;
        }
        const double dx = k.x - obs.X, dy = k.y - obs.Y, x = c * dx + s * dy, y = -s * dx + c * dy;
        if (x > 0.5 && std::hypot(x, y) < 20 && std::abs(std::atan2(y, x)) < 1.4) {
          const Colour col = k.color == "blue"     ? Colour::kBlue
                             : k.color == "yellow" ? Colour::kYellow
                             : k.color == "orange" ? Colour::kOrange
                                                   : Colour::kOrangeLarge;
          d.push_back({x, y, col, 1.0f});
        }
      }
      driver->mapper().update(uint64_t(t * 1e9), {obs.X, obs.Y, obs.psi, 0.05, 0.05, 0.01}, d);
    }
    const double e_before = driver->follower().lateral_error();
    const DriveCommand cmd = driver->step(t, true, obs);
    if (driver->replanned()) {
      result.replan_jump_m =
          std::max(result.replan_jump_m, std::abs(driver->follower().lateral_error() - e_before));
    }
    if (!driver->finished() && !result.line_lost &&
        supervisor.on_corridor(t, driver->mapper().cones(), obs.X, obs.Y, obs.psi)) {
      result.line_lost = true;
      result.line_lost_at = t;
      result.line_lost_why = supervisor.status().reason;
    }
    // A kinematic car: the torque and brake accelerate it crudely, the front wheels steer it
    const bool stuck = options.steering_stuck_at >= 0 && t >= options.steering_stuck_at;
    const double delta = stuck ? 0.0 : cmd.steer_deg * M_PI / 180;
    const double a = cmd.torque_nm / 55.0 - cmd.brake_bar / 100.0 * 10.0 - 0.01 * v * v / 20;
    v = std::max(0.0, v + a * dt);
    obs.psi += v * std::tan(delta) / wheelbase * dt;
    obs.X += v * std::cos(obs.psi) * dt;
    obs.Y += v * std::sin(obs.psi) * dt;
    obs.vx = v;
    obs.r = v * std::tan(delta) / wheelbase;
    obs.ay = v * obs.r;
    for (const size_t i : track->cones_touching(obs.X, obs.Y, obs.psi, 1.6, 0.7)) {
      hit.push_back(i);
    }
    if (driver->finished()) {
      result.finished = true;
      result.t = t;
      if (v < 0.05) {
        break;
      }
    }
  }
  std::sort(hit.begin(), hit.end());
  result.cones_hit = size_t(std::unique(hit.begin(), hit.end()) - hit.begin());
  result.final_speed = v;
  result.x = obs.X;
  result.y = obs.Y;
  result.mapped = driver->mapper().cones().size();
  return result;
}

}  // namespace

TEST(MappedDriver, DrivesAnAutocrossLapOnTheMapItMakesAndStopsPastTheFinish) {
  const Result r = drive("dv_autocross_1", 120);
  std::cout << "finished " << r.finished << " t " << r.t << " v " << r.final_speed << " at " << r.x << ", "
            << r.y << " hit " << r.cones_hit << " mapped " << r.mapped << "\n";
  EXPECT_TRUE(r.finished) << "t " << r.t;
  EXPECT_LT(r.final_speed, 0.1);
  EXPECT_EQ(r.cones_hit, 0u);
  EXPECT_GT(r.mapped, 150u);  // the course's 206 and the start line's 4, most of them
  // The corridor check on a map growing from nothing: no false stop
  EXPECT_FALSE(r.line_lost) << "at " << r.line_lost_at << ": " << r.line_lost_why;
  std::cout << "largest replan jump " << r.replan_jump_m << " m\n";
  // The line is where it stops: on the start line's side, within the stop (DD.4.4: 30 m)
  EXPECT_LT(r.x, 40);
  EXPECT_LT(r.t, 110);
}

TEST(MappedDriver, DoesNothingUntilTheVcuLetsItDriveAndThereIsALine) {
  std::string error;
  auto gains = ksu_daq::sim::Plan::load(kData + "/plans/dv_autocross_1_" KSU_VEHICLE ".json", error, false);
  const auto params =
      ksu_daq::models::VehicleParams::load(kData + "/vehicle_params/" KSU_VEHICLE ".toml", error);
  ASSERT_TRUE(gains && params) << error;
  auto driver = MappedDriver::create(std::move(*gains), *params, error);
  ASSERT_TRUE(driver) << error;
  const ksu_daq::sim::DriverObs obs{0, 0, 0, 0, 0, 0, 0};
  for (const bool driving : {false, true}) {
    const DriveCommand cmd = driver->step(1.0, driving, obs);
    EXPECT_EQ(cmd.torque_nm, 0);
    EXPECT_FALSE(cmd.mission_finished);
  }
  EXPECT_FALSE(driver->finished());
}

TEST(MappedDriver, FinishesAndStopsWhenTheStartLineIsNeverMapped) {
  // The detector never calls the large orange cones: no start line to finish on (DD.2.1.3)
  Options options;
  options.hidden = [](const ksu_daq::sim::Cone& k) { return k.color == "orange_large"; };
  const Result r = drive("dv_autocross_1", 140, options);
  std::cout << "no line: finished " << r.finished << " t " << r.t << " v " << r.final_speed << " at " << r.x
            << ", " << r.y << " hit " << r.cones_hit << "\n";
  EXPECT_TRUE(r.finished) << "t " << r.t;
  EXPECT_LT(r.final_speed, 0.1);
  EXPECT_EQ(r.cones_hit, 0u);
}

TEST(MappedDriver, StagedPastTheStartLineItRunsOneLapAndNotTwo) {
  Options options;
  options.stage_m = 7.5;  // the start line is at the origin; the car starts at x = -6.8: this is 0.7 m past
  const Result r = drive("dv_autocross_1", 140, options);
  std::cout << "staged: finished " << r.finished << " t " << r.t << " at " << r.x << ", " << r.y << "\n";
  EXPECT_TRUE(r.finished) << "t " << r.t;
  EXPECT_LT(r.t, 110);
  EXPECT_EQ(r.cones_hit, 0u);
}

TEST(MappedDriver, DrivesThroughAStretchWhereOneSidesConesAreMissing) {
  Options options;
  // The yellow cones of the first long stretch are never seen
  options.hidden = [](const ksu_daq::sim::Cone& k) { return k.color == "yellow" && k.x > 20 && k.x < 70; };
  const Result r = drive("dv_autocross_1", 140, options);
  std::cout << "one side: finished " << r.finished << " t " << r.t << " hit " << r.cones_hit << "\n";
  EXPECT_TRUE(r.finished) << "t " << r.t;
  EXPECT_EQ(r.cones_hit, 0u);
  // No corridor where one side is missing: no verdict there, and no false stop
  EXPECT_FALSE(r.line_lost) << "at " << r.line_lost_at << ": " << r.line_lost_why;
}

// The corridor check on the other courses and the other ways a map grows: no false stop, whatever
// the line does at a replan (#537 review: the mapped line is laid again every 0.1 s)
TEST(MappedDriver, TheCorridorCheckNeverStopsACarOnItsCourse) {
  Options no_line;
  no_line.hidden = [](const ksu_daq::sim::Cone& k) { return k.color == "orange_large"; };
  Options staged;
  staged.stage_m = 7.5;
  const std::pair<std::string, Options> runs[] = {{"dv_autocross_2", {}},
                                                  {"dv_autocross_3", {}},
                                                  {"dv_autocross_1", no_line},
                                                  {"dv_autocross_1", staged}};
  for (const auto& [track, options] : runs) {
    const Result r = drive(track, 140, options);
    EXPECT_TRUE(r.finished) << track;
    EXPECT_FALSE(r.line_lost) << track << " at " << r.line_lost_at << ": " << r.line_lost_why;
    std::cout << track << ": largest replan jump " << r.replan_jump_m << " m\n";
  }
}

// A car that drifts off its mapped course (its steering stuck straight into a corner) is off the
// corridor and the supervisor stops it, though the line laid from its pose goes with it
TEST(MappedDriver, ACarDriftingOffItsMappedCourseIsStopped) {
  Options options;
  options.steering_stuck_at = 8;
  const Result r = drive("dv_autocross_1", 40, options);
  std::cout << "stuck: line lost at " << r.line_lost_at << ": " << r.line_lost_why << "\n";
  EXPECT_TRUE(r.line_lost);
  EXPECT_GT(r.line_lost_at, 8);
  EXPECT_FALSE(r.finished);
}
