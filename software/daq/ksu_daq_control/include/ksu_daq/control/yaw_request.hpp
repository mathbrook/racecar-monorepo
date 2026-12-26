#pragma once

// The stack's yaw rate request (#445), checked before torque vectoring takes it. It comes over the
// stack's transport (Zenoh, control/yaw_request, ksu.autonomy.v1.YawRequest), not CAN, so the
// controller checks what CAN's counter and CRC would: that it is fresh (its stamp no more than
// max_age before the controller's clock, the sim's or CLOCK_REALTIME, and no more than max_ahead
// after it: further ahead is clocks out of sync, counted apart), that it is the next and not a
// late or repeated one (seq counts up; a stack that restarted, its seq from 0 again with a newer
// stamp, is followed), and that it is a plausible steer and yaw rate. What passes goes to
// HubTorqueController::set_yaw_request, which holds it until 100 ms after its stamp and then aims for
// its own target from the steer again; a request that isn't active clears it at once. The VCU's
// supervisor bounds the motors' torques whatever the request (firmware/vcu/docs/pi-supervisor.md).

#include <cstdint>

namespace ksu_daq::control {

class YawRequestGate {
 public:
  struct Limits {
    uint64_t max_age_ns = 100'000'000;  // older than this is stale
    uint64_t max_ahead_ns = 20'000'000;  // stamped further ahead than this: the clocks are apart
    double max_steer_rad = 0.6;         // past the steering's lock: not a plan's
    double max_yaw_rate = 3.0;          // rad/s: 170 deg/s, past anything the car does
  };

  struct Request {
    uint32_t seq = 0;
    uint64_t stamp_ns = 0;
    bool active = false;
    double steer_rad = 0, yaw_rate = 0;
  };

  enum class Verdict {
    kAccepted,    // take it: set_yaw_request
    kCleared,     // the stack asks for nothing (active false): clear_yaw_request
    kStale,       // too old
    kClockSkew,   // stamped more than max_ahead in the future: the clocks aren't synced
    kOutOfOrder,  // not newer than the last taken: late, or repeated
    kOutOfRange,  // not a number, or past the limits
  };

  YawRequestGate() = default;
  explicit YawRequestGate(const Limits& limits) : limits_(limits) {}

  // A request as it came, at now_ns (the same clock as its stamp)
  Verdict check(const Request& request, uint64_t now_ns);

  // How many of each, for the run's summary
  uint64_t accepted() const { return accepted_; }
  uint64_t rejected() const { return stale_ + clock_skew_ + out_of_order_ + out_of_range_; }
  uint64_t stale() const { return stale_; }
  uint64_t clock_skew() const { return clock_skew_; }
  uint64_t out_of_order() const { return out_of_order_; }
  uint64_t out_of_range() const { return out_of_range_; }

 private:
  Limits limits_;
  bool have_last_ = false;
  uint32_t last_seq_ = 0;
  uint64_t last_stamp_ns_ = 0;
  uint64_t accepted_ = 0, stale_ = 0, clock_skew_ = 0, out_of_order_ = 0, out_of_range_ = 0;
};

const char* verdict_name(YawRequestGate::Verdict verdict);

}  // namespace ksu_daq::control
