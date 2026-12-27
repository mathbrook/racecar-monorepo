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
// It is the driver's own layer: it only lowers what the driver asks for, never raises it. It does
// not touch the VCU's stack-alive check (DD.3.2.2): dv_drive_command still goes out at 100 Hz,
// with its rolling counter and CRC, in every mode, so the VCU hears a stack that is alive and
// drives it as asked. The safety path stays on CAN, and this layer is not part of it: it only
// has the car slow and stop in good order before the VCU's own checks would.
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
};

enum class SupervisorMode { kNominal = 1, kCreep = 2, kStopped = 3 };
const char* mode_name(SupervisorMode mode);

struct SupervisorStatus {
  SupervisorMode mode = SupervisorMode::kNominal;
  std::string reason;                     // empty when nominal
  double perception_age_s = -1;           // since the last message; negative before the first
  int perception_nodes = 0;               // tokens alive
  double degraded_s = 0, degraded_m = 0;  // since perception was lost
  double speed_limit_mps = -1;            // the speed it is held to; negative: none
};

class Supervisor {
 public:
  explicit Supervisor(SupervisorConfig config = {}) : config_(config) {}

  // A perception message arrived at time t (s)
  void on_message(double t);

  // Every driver step: the time, how many perception nodes hold a token, the car's speed (m/s).
  // True if the mode changed (the reason says why)
  bool update(double t, int perception_nodes, double speed_mps);

  // Every step the driver drives a line: how far the car is off it (m, + left) and how far its
  // heading is from the line's (rad). Off it by more than line_lost_m, or turned from it by more
  // than line_lost_heading_rad, for line_lost_after_s, and the line is lost: a spin or the car off
  // the course, which no follower should be left to steer back from (it had both cars circling
  // at full lock, #537). The car is STOPPED for good: nothing brings it back to nominal, and
  // update() keeps it stopped. True if the mode changed
  bool on_line(double t, double lateral_error_m, double heading_error_rad);
  bool line_lost() const { return line_lost_; }

  // What the driver asks for, held to the mode: nominal leaves it; creep cuts torque and brakes
  // above the creep speed; stopped cuts torque and holds the brakes. Steering and the mission's
  // end are the driver's, unchanged
  DriveCommand limit(DriveCommand cmd, double speed_mps) const;

  const SupervisorStatus& status() const { return status_; }
  SupervisorMode mode() const { return status_.mode; }
  const SupervisorConfig& config() const { return config_; }

 private:
  // Is perception there: messages fresh, and no token gone that was there
  bool perception_ok(double t, int nodes) const;

  SupervisorConfig config_;
  SupervisorStatus status_;
  double last_message_t_ = -1;
  bool seen_message_ = false, seen_token_ = false;
  bool started_ = false;
  double last_t_ = 0, lost_t_ = 0;
  double spent_s_ = 0, spent_m_ = 0;  // the creep budget used by losses that ended, until refilled
  double healthy_since_ = -1;
  std::deque<double> losses_;    // when each recent loss began
  int messages_since_lost_ = 0;  // while degraded: messages in a row since perception was last not ok
  double off_line_since_ = -1;   // on_line: since when the car has been off the line or turned from it
  bool line_lost_ = false;
};

}  // namespace ksu_autonomy
