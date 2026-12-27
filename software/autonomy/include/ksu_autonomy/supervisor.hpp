#pragma once

// The driver's supervisor (sim/AUTONOMY.md "Beyond pub/sub", supervision): what the driver does
// when the perception it drives on goes away. It watches two things:
//   - the perception nodes' liveliness tokens (liveliness.hpp): a node that dies is seen at once;
//   - the perception messages: a node that is alive but silent is seen after `lost_after_s`.
// And it degrades:
//   NOMINAL  drive as planned.
//   CREEP    perception is gone: the speed is held to `creep_mps` (torque cut, brakes on above
//            it), for a budget of `creep_budget_s` seconds and `creep_budget_m` metres.
//   STOPPED  the budget is spent: brake to a stop and hold, until perception is back.
// Perception back (a token alive, `recover_messages` messages in a row) is NOMINAL again.
// And a third thing, on every line it drives, mapped or given (#537): the car off the line or
// turned from it (a spin, off the course) is STOPPED for good, whatever perception does.
//
// And when the run can't go on (#539), it ends it: the stack decides every driving matter, the VCU
// only supervises, so the stack is what knows the car is off the course. An abort is latched for
// the program's life and goes to the VCU in every dv_drive_command (dv_abort, dv_abort_reason),
// which opens the DV relay: the EBS brakes, Emergency. The aborts:
//   off course       the line lost (above);
//   perception lost  stopped, and perception gone without a break for `perception_abort_after_s`
//                    while the VCU lets the stack drive (DD.2.1.3 b: a car stopped in Driving
//                    must be Finished within 30 s); never while staging;
//   stack fault      the driver's own (fault()): no pose while the VCU lets it drive.
// Until the VCU's Emergency the brakes stay held (limit(), whether the VCU lets the stack drive or
// not): belt and braces.
//
// It is the driver's own layer: it only lowers what the driver asks for, never raises it. It does
// not touch the VCU's stack-alive check (DD.3.2.2): dv_drive_command still goes out at 100 Hz,
// with its rolling counter and CRC, in every mode, so the VCU hears a stack that is alive and
// drives it as asked. The safety path stays on CAN: the abort is a request in that frame, which
// the VCU acts on as one more fault; this layer only has the car slow and stop in good order.
//
// Pure logic, no Zenoh: the driver feeds it the time, the messages and the tokens.

#include <deque>
#include <string>

#include "ksu_autonomy/driver.hpp"

namespace ksu_autonomy {

struct SupervisorConfig {
  // No perception message for this long is perception lost. The OS1 scans at 10 Hz, the ZED at
  // 30 Hz: this is five scans of the slower
  double lost_after_s = 0.5;
  // The speed held to while perception is gone, m/s
  double creep_mps = 2.0;
  // The creep ends in a stop after this long, or this far (from the loss: the slowing down counts,
  // 30 m is the braking from the car's top speed and a creep after), whichever first
  double creep_budget_s = 4.0;
  double creep_budget_m = 30.0;
  // Perception must be back for this many messages in a row before nominal again (a flaky link
  // doesn't flip the car between creep and driving)
  int recover_messages = 3;
  // A budget spent by a loss that ended refills only after perception has been healthy this long
  // (burst-and-gap perception can't cycle between creep and nominal for ever), and this many
  // losses within the window go straight to a stop
  double refill_after_s = 2.0;
  int max_losses = 3;
  double loss_window_s = 10.0;
  // Over the creep speed: brake this hard per m/s over, up to a maximum (bar, as dv_brake_pressure)
  double brake_bar_per_mps = 8;
  double brake_bar_max = 40;
  // Stopped: held at this pressure (the same as a finished mission's)
  double stop_brake_bar = kFullBrakeBar / 2;
  // The line lost (#537): the car this far off the line it follows (its centre: past the edge of
  // any course, which is at least 3 m wide, DD.4.4.1), or turned this far from it (a spin: a
  // controlled slide is well inside it, ac18's lap slides to 14 deg), for this long
  double line_lost_m = 3.0;
  double line_lost_heading_rad = 1.0472;  // 60 deg
  double line_lost_after_s = 0.1;
  // Perception lost this long without a break while driving (the creep and the stop count), and
  // stopped: the run ends (#539). Under DD.2.1.3 b's 30 s from stopping to Finished, and well past
  // a short gap; a series of short losses doesn't add up to it
  double perception_abort_after_s = 20;
};

enum class SupervisorMode { kNominal = 1, kCreep = 2, kStopped = 3 };
const char* mode_name(SupervisorMode mode);

// Why the stack ended the run: dv_drive_command's dv_abort_reason and SupervisorStatus.abort
enum class AbortReason { kNone = 0, kOffCourse = 1, kPerceptionLost = 2, kStackFault = 3 };
const char* abort_name(AbortReason reason);

struct SupervisorStatus {
  SupervisorMode mode = SupervisorMode::kNominal;
  std::string reason;                      // empty when nominal
  double perception_age_s = -1;            // since the last message; negative before the first
  int perception_nodes = 0;                // tokens alive
  double degraded_s = 0, degraded_m = 0;   // since perception was lost
  double speed_limit_mps = -1;             // the speed it is held to; negative: none
  AbortReason abort = AbortReason::kNone;  // the run ended (#539): stopped for good
};

class Supervisor {
 public:
  explicit Supervisor(SupervisorConfig config = {}) : config_(config) {}

  // A perception message arrived at time t (s)
  void on_message(double t);

  // Every driver step: the time, how many perception nodes hold a token, the car's speed (m/s),
  // and whether the VCU lets the stack drive (Driving: only then can perception's loss end the
  // run). True if the mode changed (the reason says why)
  bool update(double t, int perception_nodes, double speed_mps, bool driving = true);

  // Every step the driver drives a line: how far the car is off it (m, + left) and how far its
  // heading is from the line's (rad). Off it by more than line_lost_m, or turned from it by more
  // than line_lost_heading_rad, for line_lost_after_s, and the line is lost: a spin or the car off
  // the course, which no follower should be left to steer back from (it had both cars circling
  // at full lock, #537). The car is STOPPED for good: nothing brings it back to nominal, and
  // update() keeps it stopped. True if the mode changed
  bool on_line(double t, double lateral_error_m, double heading_error_rad);
  bool line_lost() const { return line_lost_; }

  // The driver's own fault, which it can't drive on (no pose while the VCU lets it drive): the run
  // ends, stack fault. True if it changed anything (the first abort's reason is kept)
  bool fault(double t, const std::string& why);

  // The run ended (#539): stopped for good, and dv_drive_command asks the VCU for Emergency
  bool aborted() const { return status_.abort != AbortReason::kNone; }
  AbortReason abort_reason() const { return status_.abort; }

  // What the driver asks for, held to the mode: nominal leaves it; creep cuts torque and brakes
  // above the creep speed; stopped cuts torque and holds the brakes. Steering and the mission's
  // end are the driver's, unchanged. Aborted: also the abort and its reason
  DriveCommand limit(DriveCommand cmd, double speed_mps) const;

  const SupervisorStatus& status() const { return status_; }
  SupervisorMode mode() const { return status_.mode; }
  const SupervisorConfig& config() const { return config_; }

 private:
  // Is perception there: messages fresh, and no token gone that was there
  bool perception_ok(double t, int nodes) const;
  // End the run for `reason`: stopped for good, the reason said. False if it already was
  bool abort(double t, AbortReason reason, std::string why);

  SupervisorConfig config_;
  SupervisorStatus status_;
  double last_message_t_ = -1;
  bool seen_message_ = false, seen_token_ = false;
  bool started_ = false;
  double last_t_ = 0, lost_t_ = 0;
  double spent_s_ = 0, spent_m_ = 0;  // the creep budget used by losses that ended, until refilled
  double healthy_since_ = -1;
  std::deque<double> losses_;       // when each recent loss began
  int messages_since_lost_ = 0;     // while degraded: messages in a row since perception was last not ok
  double lost_driving_since_ = -1;  // perception lost without a break while driving, since
  double off_line_since_ = -1;      // on_line: since when the car has been off the line or turned from it
  bool line_lost_ = false;
};

}  // namespace ksu_autonomy
