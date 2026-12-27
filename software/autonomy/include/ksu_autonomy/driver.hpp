#pragma once

// The stack's first driver (sim/AUTONOMY.md, step 2): software/daq's path follower (kmslap's,
// on its lap plan), driving through the VCU. It knows the track, and where the car is from
// the VectorNav on the DAQ bus, which the sim sends exactly: perfect knowledge, as step 2
// has it (ksu_autonomy_driver --raw-pose). Step 3 swaps the VectorNav's pose for the stack's
// own estimate (state_estimator.hpp), which is what it drives on now.
//
// It drives only while the VCU says so (vcu_dv_status's stack_drives). On a lap plan
// (trackdrive), after its laps it brakes to a stop kStopPastM past the line and then says the
// mission is finished; the VCU finishes it. On a DV event's line (kmslap export-dv: open, from the staging
// point to past the stop), the plan itself brakes to a stop in the event's stop zone; once past the finish
// and stopped, it says the mission is finished, and the VCU finishes it.

#include <optional>
#include <string>

#include "ksu_autonomy/cone_mapper.hpp"
#include "ksu_autonomy/planner.hpp"
#include "ksu_autonomy/state_estimator.hpp"
#include "ksu_daq/models/vehicle_params.hpp"
#include "ksu_daq/sim/plan_follower.hpp"

namespace ksu_autonomy {

// The VectorNav as the car sends it: position, NED velocity, heading clockwise from north,
// body rates and accelerations (x forward, y right, z down)
struct VectorNav {
  double lat_deg = 0, lon_deg = 0;
  double v_north = 0, v_east = 0;  // m/s
  double yaw_deg = 0;
  double yaw_rate = 0;  // rad/s about z (down)
  double accel_y = 0;   // m/s^2, + right
};

// The track's frame (x east, y north, m; heading counter-clockwise from east; the body's y
// left), with its origin where the track says (tracks/<name>.json, an equirectangular
// projection as kmslap makes it)
ksu_daq::sim::DriverObs to_track_frame(const VectorNav& vn, double origin_lat_deg, double origin_lon_deg);

// The stack's own estimate (state_estimator.hpp), which is in the track's frame already
ksu_daq::sim::DriverObs to_obs(const StateEstimate& estimate);

// What goes into dv_drive_command
struct DriveCommand {
  double torque_nm = 0;  // the VCU's units: what full pedal would ask for
  double steer_deg = 0;  // the front wheels, + left
  double brake_bar = 0;
  bool mission_finished = false;
  // The run ended by the stack (#539, the supervisor's): the VCU goes to Emergency. Its reason is
  // dv_abort_reason's number (supervisor.hpp AbortReason)
  bool abort = false;
  int abort_reason = 0;
  // The yaw rate request for torque vectoring (#445, control/yaw_request): while the follower
  // drives a plan, the plan's road wheel angle (rad, + left) and yaw rate (rad/s) where the car is
  bool yaw_request = false;
  double yaw_request_steer_rad = 0, yaw_request_rate = 0;
};

// Full brake pedal, as pressure: the big sim's kFullBrakeBar (ksu_daq_plant)
constexpr double kFullBrakeBar = 100;

class Driver {
 public:
  // laps: on a lap plan, how many before the mission's done (0: done as soon as it's
  // driving). An open plan ends itself
  Driver(ksu_daq::sim::PlanFollower follower, double steer_ratio, int laps)
      : follower_(std::move(follower)), steer_ratio_(steer_ratio), laps_(laps) {}

  // Every 10 ms. driving: the VCU lets the stack drive. The follower only runs while it does
  DriveCommand step(double t, bool driving, const ksu_daq::sim::DriverObs& obs);

  bool finished() const { return finished_; }
  int laps_done() const { return follower_.laps_done(); }
  const ksu_daq::sim::PlanFollower& follower() const { return follower_; }
  // The endurance pacer's pace (pacer.hpp, #575): the plan's speeds scaled by it
  void set_pace(double pace) { follower_.set_pace(pace); }

  // A lap plan (trackdrive): after its laps the car stops this far past the line (half the
  // 30 m a DV run's stop zone allows, DD.4.5, as the DV plans stop), braking at this rate
  static constexpr double kStopPastM = 15;
  static constexpr double kStopDecel = 6;  // m/s^2, the DV plans' accelerating limit

 private:
  ksu_daq::sim::PlanFollower follower_;
  double steer_ratio_;
  int laps_;
  bool finished_ = false, stop_set_ = false;
};

// The planner's limits a DV plan may carry for a stack that maps (kmslap export-dv --profile fast,
// its plan.mapped: speed_max, lateral_accel, accel, brake; #499) put into config. A plan without
// them leaves config as it is (the planner's own). False, and why in error, if the file can't be
// read or a limit given isn't a positive number
bool planner_limits_from_plan(const std::string& plan_json_path, PlannerConfig& config, std::string& error);

// The stack's own driver on a track it has not been given (sim/AUTONOMY.md, step 3): it maps the
// cones the sensors report (cone_mapper.hpp), plans the line down the middle of them as it goes
// (planner.hpp), and follows that line with the same path follower, on its own state estimate.
// It stops past the finish line it maps, which is where the autocross lap starts, and says the
// mission is finished once it is stopped there. Only the follower's gains come from a plan file.
class MappedDriver {
 public:
  // gains: a plan with the follower's gains and no line (Plan::load(path, error, false)).
  // params: the car's (wheelbase, weight distribution, steering ratio)
  static std::optional<MappedDriver> create(ksu_daq::sim::Plan gains,
                                            const ksu_daq::models::VehicleParams& params, std::string& error,
                                            PlannerConfig planner = {}, MapperConfig mapper = {});

  ConeMapper& mapper() { return mapper_; }
  const ConeMapper& mapper() const { return mapper_; }
  const Planner& planner() const { return planner_; }

  // Every 10 ms, as Driver::step. Lays the line again from the map every kReplanS
  DriveCommand step(double t, bool driving, const ksu_daq::sim::DriverObs& obs);

  bool finished() const { return finished_; }
  // The line as laid last, and whether the last step laid a new one
  const PlannedLine& line() const { return line_; }
  bool replanned() const { return replanned_; }
  const ksu_daq::sim::PlanFollower& follower() const { return follower_; }

  static constexpr double kReplanS = 0.1;

 private:
  MappedDriver(ksu_daq::sim::PlanFollower follower, ksu_daq::sim::Plan gains, double wheelbase, double lr,
               double steer_ratio, PlannerConfig planner, MapperConfig mapper)
      : follower_(std::move(follower)),
        gains_(std::move(gains)),
        wheelbase_(wheelbase),
        lr_(lr),
        steer_ratio_(steer_ratio),
        planner_(planner),
        mapper_(mapper) {}

  ksu_daq::sim::PlanFollower follower_;
  ksu_daq::sim::Plan gains_;
  double wheelbase_, lr_, steer_ratio_;
  Planner planner_;
  ConeMapper mapper_;
  PlannedLine line_;
  bool have_line_ = false, replanned_ = false, finished_ = false;
  double replanned_at_ = -1e9;
};

// The inspection mission (DO.1.3): the car's on stands, the drivetrain turns slowly and the
// steering sweeps from side to side, in a sine whose frequency rises. The mission is the stack's
// (#543): kDriveS into its drive it stops (no torque, the steering straight, the brakes) and asks
// for Finished, which the VCU accepts at a standstill (the car on stands stands). Its drive starts
// at its first step the VCU lets it drive (vcu_dv_status's stack_drives, a frame or two after
// Driving begins; the inspection has no 3 s hold). Driving begins at Go plus at most the VCU's
// 2.15 s buzzer, so Finished comes 26-28.2 s after Go (26.0 s in the big sim): DO.1.3.2's 25-30 s.
// The VCU's backstop ends it at 29.5 s after Go if this never asks (INSPECTION_END_MS)
class InspectionDriver {
 public:
  static constexpr double kWheelRpm = 30;     // a slow drivetrain: the rear wheels' speed it holds
  static constexpr double kTorqueGain = 0.3;  // N m per rpm short of that
  static constexpr double kTorqueMaxNm = 20;
  static constexpr double kSteerDeg = 25;      // the front wheels either way (the VCU allows 30)
  static constexpr double kSweepFromHz = 0.1;  // the sweep's frequency at Go...
  static constexpr double kSweepToHz = 0.6;    // ...and 24 s later
  static constexpr double kSweepS = 24;
  static constexpr double kDriveS = 26;  // from its first driving step to asking for Finished

  // Every 10 ms. driving: the VCU lets the stack drive; the sweep runs from the first driving
  // step. rear_rpm: the rear wheels' speed (an1_rl_wheelspeed, an1_rr_wheelspeed)
  DriveCommand step(double t, bool driving, double rear_rpm);
  bool finished() const { return finished_; }

 private:
  double started_ = -1;
  bool finished_ = false;
};

}  // namespace ksu_autonomy
