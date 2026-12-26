// The stack's yaw rate request (#445, ksu_daq/control/yaw_request.hpp): what the controller takes
// from control/yaw_request, which comes over Zenoh with no CAN counter or CRC of its own: fresh by
// its stamp, in order by its seq, a plausible steer and yaw rate. The fallback once it isn't fresh
// (the controller's own target from the steer) is HubTorqueController's (torque_vectoring_test.cpp,
// AYawRateRequest, AClearedRequest).
#include "ksu_daq/control/yaw_request.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using ksu_daq::control::YawRequestGate;
using Verdict = YawRequestGate::Verdict;

namespace {

constexpr uint64_t kMs = 1'000'000;
constexpr uint64_t kT0 = 1'800'000'000'000'000'000ull;  // a date in 2027, as the stack stamps

YawRequestGate::Request request(uint32_t seq, uint64_t stamp_ns, double steer = 0.05, double yaw = 0.4,
                                bool active = true) {
  return {seq, stamp_ns, active, steer, yaw};
}

}  // namespace

TEST(YawRequestGate, TakesEachNewRequestInTurn) {
  YawRequestGate gate;
  for (uint32_t i = 0; i < 100; ++i) {
    // Every 10 ms, each 2 ms in flight
    ASSERT_EQ(gate.check(request(i, kT0 + i * 10 * kMs), kT0 + i * 10 * kMs + 2 * kMs), Verdict::kAccepted) << i;
  }
  EXPECT_EQ(gate.accepted(), 100u);
  EXPECT_EQ(gate.rejected(), 0u);
}

TEST(YawRequestGate, AStaleRequestIsNotTaken) {
  YawRequestGate gate;
  // 100 ms old is the most; past it, stale
  EXPECT_EQ(gate.check(request(1, kT0), kT0 + 100 * kMs), Verdict::kAccepted);
  EXPECT_EQ(gate.check(request(2, kT0), kT0 + 101 * kMs), Verdict::kStale);
  EXPECT_EQ(gate.stale(), 1u);
}

TEST(YawRequestGate, AStampFromTheFutureIsClockSkew) {
  YawRequestGate gate;
  // A little ahead (the two computers' clocks within PTP's error, or a stamp after the read) is fine
  EXPECT_EQ(gate.check(request(1, kT0 + 20 * kMs), kT0), Verdict::kAccepted);
  // Further: the clocks are apart. Counted as such, not as stale
  EXPECT_EQ(gate.check(request(2, kT0 + 21 * kMs), kT0), Verdict::kClockSkew);
  EXPECT_EQ(gate.check(request(3, kT0 + 90 * kMs), kT0), Verdict::kClockSkew);
  EXPECT_EQ(gate.clock_skew(), 2u);
  EXPECT_EQ(gate.stale(), 0u);
  EXPECT_EQ(gate.rejected(), 2u);
}

TEST(YawRequestGate, ALateOrRepeatedRequestIsNotTaken) {
  YawRequestGate gate;
  EXPECT_EQ(gate.check(request(10, kT0), kT0), Verdict::kAccepted);
  EXPECT_EQ(gate.check(request(10, kT0), kT0 + kMs), Verdict::kOutOfOrder);  // the same again
  EXPECT_EQ(gate.check(request(9, kT0 - 10 * kMs), kT0 + kMs), Verdict::kOutOfOrder);  // overtaken
  EXPECT_EQ(gate.check(request(12, kT0 + 20 * kMs), kT0 + 21 * kMs), Verdict::kAccepted);  // one lost: fine
  EXPECT_EQ(gate.out_of_order(), 2u);
}

TEST(YawRequestGate, TheSeqWrapsAndAStackThatRestartedIsFollowed) {
  YawRequestGate gate;
  const uint32_t top = std::numeric_limits<uint32_t>::max();
  EXPECT_EQ(gate.check(request(top, kT0), kT0), Verdict::kAccepted);
  EXPECT_EQ(gate.check(request(0, kT0 + 10 * kMs), kT0 + 10 * kMs), Verdict::kAccepted);
  // The stack restarted: its seq from 0 again, but stamped well after the last taken
  EXPECT_EQ(gate.check(request(0, kT0 + 2000 * kMs), kT0 + 2000 * kMs), Verdict::kAccepted);
  EXPECT_EQ(gate.check(request(1, kT0 + 2010 * kMs), kT0 + 2010 * kMs), Verdict::kAccepted);
}

TEST(YawRequestGate, NotANumberOrPastTheLimitsIsNotTaken) {
  YawRequestGate gate;
  EXPECT_EQ(gate.check(request(1, kT0, std::nan(""), 0.4), kT0), Verdict::kOutOfRange);
  EXPECT_EQ(gate.check(request(2, kT0, 0.05, INFINITY), kT0), Verdict::kOutOfRange);
  EXPECT_EQ(gate.check(request(3, kT0, 0.7, 0.4), kT0), Verdict::kOutOfRange);   // past the lock
  EXPECT_EQ(gate.check(request(4, kT0, 0.05, -3.5), kT0), Verdict::kOutOfRange);  // 200 deg/s
  EXPECT_EQ(gate.out_of_range(), 4u);
  // A rejected one doesn't move the seq on: the next good one is taken
  EXPECT_EQ(gate.check(request(5, kT0, 0.05, 0.4), kT0), Verdict::kAccepted);
}

TEST(YawRequestGate, ARequestForNothingClears) {
  YawRequestGate gate;
  EXPECT_EQ(gate.check(request(1, kT0), kT0), Verdict::kAccepted);
  // Not driving: the values don't matter, it clears
  EXPECT_EQ(gate.check(request(2, kT0 + 10 * kMs, std::nan(""), std::nan(""), false), kT0 + 10 * kMs),
            Verdict::kCleared);
  EXPECT_EQ(gate.check(request(3, kT0 + 20 * kMs), kT0 + 20 * kMs), Verdict::kAccepted);
  EXPECT_EQ(gate.accepted(), 2u);
}
