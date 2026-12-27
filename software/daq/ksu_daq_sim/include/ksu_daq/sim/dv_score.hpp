#pragma once

// A driverless run scored as the officials would (FSAE Driverless 2026), from the truth the
// plant has: where the car is, the track's cones, lines and stop zone (a DV track from kmslap
// export-dv), and the VCU's Driverless System Status. For big-sim --mission --check.
//
//   - Ready within 1 min of staging (DD.3.1.5)
//   - the time: the starting line to the finish (acceleration, autocross); skidpad's four
//     laps from the start/stop line, in order, laps 2 and 4 timed (D.10.2.3)
//   - cones down or out (DOO): any the car's footprint touches
//   - off course (OC, DD.2.1.2): all four wheels outside the track's edges
//   - the stop (DD.2.1.3): stopped in the stop zone past the finish, and Finished within 30 s
//     of stopping; otherwise an unsafe stop
//
// The EBS test (DI.2.2) is scored on its own terms: 40 km/h reached within 20 m of staging, the
// remote stop pressed (the plant decides when: ebs_stop_due), stopped within 8.5 m of where it was
// pressed, and ended in Emergency. DO.1.1: the remote stop opening the shutdown circuit is
// Emergency, never Finished.
//
// The start of every run but the inspection and the EBS test (DD.3.2.3, DD.3.2.4): the car
// doesn't move until it has been Driving for 3 s, and it moves within 30 s of Go (go_pressed():
// the plant says when). A car still at the end of the 30 s is a DNF.
//
// The inspection (DO.1.3) goes nowhere: Finished 25-30 s after Go, the steering swept both ways
// and the drivetrain turning slowly while the car stays put (observe() gives it the steering
// and the wheels).
//
// Trackdrive (set_laps, on a closed track: ac18) is laps of the loop from where the car is staged
// on the line: the time from moving off to the last lap's crossing, each lap's, cones, off course,
// and the stop within the stop zone past the line after the last lap (the track's, else
// autocross's 30 m, DD.4.5) and Finished within 30 s of it. DD.4.6: no trackdrive event in 2027,
// so this is the FS Germany shape (ten laps) on our own track.
//
// Any run ends, and fails, if the car, having moved off, stands in Driving for longer than Finished may take
// (DD.2.1.3 b: stopped off the course, a supervisor's stop), or trackdrive runs past
// kTrackdriveLapMaxS a lap.
//
// A run passes when it's Finished (the EBS test: Emergency) with none of these wrong and no
// cones down. A run that ends in Emergency says why (observe_reason): the stack's own abort
// (#539: off course, perception lost, its fault) is a DNF with the stack's reason.

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "ksu_daq/sim/track.hpp"

namespace ksu_daq::sim {

// The VCU's Driverless System Status (vcu_dv_status's vcu_dv_state)
enum class DvStatus { kOff = 0, kReady = 1, kDriving = 2, kEmergency = 3, kFinished = 4 };

struct DvScoreResult {
  std::optional<double> ready_after_s;  // staging to Ready
  std::optional<double> run_time_s;     // start to finish (skidpad: the timed laps' mean)
  std::vector<double> lap_times_s;      // skidpad: its four laps; trackdrive: each lap done
  int laps_done = 0;                    // trackdrive
  std::optional<double> standing_since_s;  // stood in Driving, not past the finish, from (the end)
  std::set<size_t> cones;               // down or out, by index in the track's cones
  std::optional<double> off_course_at_s;  // along the line, the first time
  std::optional<double> stopped_at_m;   // along the line, past the finish
  std::optional<double> finished_after_stop_s;
  std::optional<double> reached_ebs_speed_at_m;  // ebs-test: along the line, first at 40 km/h
  std::optional<double> stop_pressed_at_m;        // ebs-test: along the line
  // inspection: Go (Driving) to Finished, the front wheels' angle either way and its zero
  // crossings while Driving, the drivetrain's fastest wheel speed, and how far the car strayed
  std::optional<double> go_to_finished_s;
  double steer_min_deg = 0, steer_max_deg = 0;
  int steer_crossings = 0;
  double wheel_speed_peak_ms = 0;
  double moved_m = 0;
  // acceleration, skidpad, autocross: Driving, and Go, to the car starting to move
  std::optional<double> driving_to_moving_s;
  std::optional<double> go_to_moving_s;
  DvStatus final_status = DvStatus::kOff;
  // The VCU's last vcu_dv_reason and vcu_dv_abort_reason (observe_reason): why an Emergency was
  std::optional<int> reason, abort_reason;
  std::vector<std::string> failures;
  bool passed() const { return failures.empty(); }
};

class DvScore {
 public:
  // half_length, half_width: the car's footprint for cones; wheel_half_track: its wheels'
  // offset from the centre, for off course
  DvScore(const Track& track, double half_length = 1.4, double half_width = 0.7,
          double wheel_half_track = 0.61);

  // Trackdrive: score laps of a closed track instead of a DV track's lines. Before the first step
  void set_laps(int laps);
  int laps() const { return laps_; }
  int laps_done() const { return lap_; }
  double lap_length() const { return length_; }  // a closed track's lap (m)

  // Every step of the run: the time since staging, the car's pose and speed, the VCU's status
  void step(double t, double x, double y, double psi, double speed, DvStatus status);

  // The run's over: Finished or Emergency for a while, or no Finished within 30 s of
  // stopping, or not Ready within the minute
  bool done() const { return done_; }
  // The result so far (and its failures, once done)
  DvScoreResult result() const;

  double along() const { return s_; }  // m along the line, where the car is

  // ebs-test: the remote stop is due: Driving, past the 20 m and at 40 km/h, and not yet
  // pressed. The plant then presses Stop and says so
  bool ebs_stop_due() const;
  void stop_pressed();

  // inspection: before each step, the front wheels' angle (deg) and the drivetrain's wheel speed
  // (m/s at the tire), which the track and the VCU's status can't show
  void observe(double steer_deg, double wheel_speed_ms);
  // Before each step, when heard: the VCU's vcu_dv_reason and vcu_dv_abort_reason. An Emergency
  // the stack asked for (#539, stack abort) is a DNF with the stack's reason
  void observe_reason(int reason, int abort_reason);
  static const char* reason_name(int reason);
  static const char* abort_reason_name(int abort_reason);

  // The remote stop's Go was pressed at time t (step()'s clock). The last press before Driving
  // counts; without one, Driving is the Go (DD.3.2.4)
  void go_pressed(double t);

  static constexpr double kReadyWithinS = 60;     // DD.3.1.5
  // The scorer sees Driving a status frame and a plant tick after the VCU's hold began, and it
  // can't see the VCU's stack_drives edge, so a clean run can measure just under 3 s
  static constexpr double kStatusLagS = 0.1;
  static constexpr double kHoldS = 3;            // DD.3.2.3: no moving for this long in Driving
  static constexpr double kStartWithinS = 30;     // DD.3.2.4: moving this soon after Go
  static constexpr double kMovedM = 0.02;         // moved: this far from where Driving began
  static constexpr double kFinishedWithinS = 30;  // DD.2.1.3 b
  static constexpr double kStoppedBelow = 0.1;    // m/s
  // The inspection: Finished this long after Go (DO.1.3.2); the steering swept at least this far
  // either way, in at least this many crossings; the drivetrain turning between these (the rules
  // say slowly, with no figure) with the car staying within kStaysWithinM
  static constexpr double kInspectionMinS = 25, kInspectionMaxS = 30;
  static constexpr double kSweepDeg = 15, kSweepSide = 5;  // a side counts past kSweepSide
  static constexpr int kSweepCrossings = 4;
  static constexpr double kWheelsMinMs = 0.1, kWheelsSlowMs = 2.0;
  static constexpr double kStaysWithinM = 0.1;
  static constexpr double kSettleS = 1;          // Finished or Emergency this long: the end
  static constexpr double kStopZoneM = 30;       // a stop zone where the track gives none (DD.4.5)
  static constexpr double kTrackdriveLapMaxS = 180;  // trackdrive's whole run: this a lap at most
  static constexpr int kStackAbort = 10;             // vcu_dv_reason's stack abort (#539)

 private:
  int laps_ = 0;          // trackdrive's
  double length_ = 0;     // a closed track's lap
  int lap_ = 0;           // the line crossed since the start
  std::optional<double> start_t_;
  std::vector<double> lap_t_;  // each crossing
  std::optional<double> standing_t_;  // standing in Driving since, not past the finish
  bool moved_ = false;                // the car has moved off in Driving
  void cross_lines(double t, double s_after);
  bool timed_start() const;  // the start's rules (DD.3.2.3, DD.3.2.4) apply to this track
  std::optional<double> go_time() const;

  const Track& track_;
  double half_length_, half_width_, wheel_half_track_;
  size_t i_ = 0;     // the nearest centerline point, searching forward
  double s_ = 0;     // ...and how far along that is
  std::vector<double> crossings_t_;  // each timing-line crossing, in order along the line
  std::vector<double> crossings_s_;
  size_t next_crossing_ = 0;
  std::optional<double> stopped_t_;
  std::optional<double> stop_pressed_s_;
  double speed_ = 0;
  DvStatus status_ = DvStatus::kOff;
  double steer_deg_ = 0, wheel_speed_ms_ = 0;  // observe()
  std::optional<int> reason_, abort_reason_;    // observe_reason()
  int steer_side_ = 0;                         // the side the steering last swung past kSweepSide
  std::optional<double> go_t_, finished_t_, x0_, y0_;
  // The start (DD.3.2.3, DD.3.2.4)
  std::optional<double> go_press_t_, driving_t_, moving_t_, xd_, yd_;
  double settled_since_ = -1;
  DvStatus last_status_ = DvStatus::kOff;
  bool done_ = false;
  double t_ = 0;
  DvScoreResult r_;
};

}  // namespace ksu_daq::sim
