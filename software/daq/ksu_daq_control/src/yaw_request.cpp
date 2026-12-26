#include "ksu_daq/control/yaw_request.hpp"

#include <cmath>

namespace ksu_daq::control {

YawRequestGate::Verdict YawRequestGate::check(const Request& r, uint64_t now_ns) {
  // Fresh: no older than max_age. Stamped ahead of now by more than max_ahead is the two
  // computers' clocks apart (no PTP), not news: counted apart, so it isn't a silent fallback
  if (r.stamp_ns > now_ns + limits_.max_ahead_ns) {
    ++clock_skew_;
    return Verdict::kClockSkew;
  }
  if (now_ns > r.stamp_ns && now_ns - r.stamp_ns > limits_.max_age_ns) {
    ++stale_;
    return Verdict::kStale;
  }
  // The next one: seq counts up (wrapping). One not newer is late or repeated, unless its stamp is
  // well past the last taken's: the stack restarted, its seq from 0 again
  if (have_last_ && int32_t(r.seq - last_seq_) <= 0 && r.stamp_ns <= last_stamp_ns_ + limits_.max_age_ns) {
    ++out_of_order_;
    return Verdict::kOutOfOrder;
  }
  if (r.active && (!std::isfinite(r.steer_rad) || !std::isfinite(r.yaw_rate) ||
                   std::abs(r.steer_rad) > limits_.max_steer_rad || std::abs(r.yaw_rate) > limits_.max_yaw_rate)) {
    ++out_of_range_;
    return Verdict::kOutOfRange;
  }
  have_last_ = true;
  last_seq_ = r.seq;
  last_stamp_ns_ = r.stamp_ns;
  if (!r.active) {
    return Verdict::kCleared;
  }
  ++accepted_;
  return Verdict::kAccepted;
}

const char* verdict_name(YawRequestGate::Verdict verdict) {
  switch (verdict) {
    case YawRequestGate::Verdict::kAccepted:
      return "accepted";
    case YawRequestGate::Verdict::kCleared:
      return "cleared";
    case YawRequestGate::Verdict::kStale:
      return "stale";
    case YawRequestGate::Verdict::kClockSkew:
      return "stamped ahead (clock skew)";
    case YawRequestGate::Verdict::kOutOfOrder:
      return "out of order";
    case YawRequestGate::Verdict::kOutOfRange:
      return "out of range";
  }
  return "?";
}

}  // namespace ksu_daq::control
