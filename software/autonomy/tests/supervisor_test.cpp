#include "ksu_autonomy/supervisor.hpp"

#include <gtest/gtest.h>

#include <cmath>

using namespace ksu_autonomy;

namespace {

// Steps the supervisor every 10 ms from `from` to `to` s with perception messages every 0.1 s
// until `silent_from` (none after, up to `silent_to`), `nodes` tokens, at `speed`
struct Scene {
  Supervisor sup;
  double t = 0;
  int nodes = 2;
  double speed = 2;  // m/s: a creep, so the time budget decides unless a test sets a speed
  double last_message = -1;
  bool driving = true;  // the VCU lets the stack drive

  explicit Scene(SupervisorConfig config = {}) : sup(config) {}

  void advance(double seconds, bool messages) {
    const double end = t + seconds;
    while (t < end - 1e-9) {
      t += 0.01;
      if (messages && (last_message < 0 || t - last_message >= 0.1 - 1e-9)) {
        sup.on_message(t);
        last_message = t;
      }
      sup.update(t, nodes, speed, driving);
    }
  }
};

}  // namespace

TEST(Supervisor, NominalWhileConesComeAndLeavesTheCommandAlone) {
  Scene r;
  r.advance(5, true);
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kNominal);
  EXPECT_TRUE(r.sup.status().reason.empty());
  DriveCommand cmd;
  cmd.torque_nm = 50;
  cmd.steer_deg = 7;
  cmd.brake_bar = 3;
  const auto out = r.sup.limit(cmd, 10);
  EXPECT_EQ(out.torque_nm, 50);
  EXPECT_EQ(out.brake_bar, 3);
}

TEST(Supervisor, NothingToSuperviseBeforePerceptionIsFirstSeen) {
  Scene r;
  r.nodes = 0;
  r.advance(10, false);
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kNominal);
}

TEST(Supervisor, SilentNodeCreepsAfterTheLostTimeNotBefore) {
  Scene r;
  r.advance(1, true);
  r.advance(0.4, false);  // under lost_after_s (0.5) since the last message
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kNominal);
  r.advance(0.3, false);
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kCreep);
  EXPECT_NE(r.sup.status().reason.find("no cones for"), std::string::npos) << r.sup.status().reason;
  EXPECT_DOUBLE_EQ(r.sup.status().speed_limit_mps, r.sup.config().creep_mps);
}

TEST(Supervisor, ATokenGoingIsSeenAtOnceWhileMessagesAreStillFresh) {
  Scene r;
  r.advance(1, true);
  r.nodes = 0;  // the node died; its last message is a few ms old
  r.advance(0.02, false);
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kCreep);
  EXPECT_NE(r.sup.status().reason.find("liveliness token is gone"), std::string::npos)
      << r.sup.status().reason;
}

TEST(Supervisor, OneNodeOfTwoGoingIsNotLoss) {
  Scene r;
  r.advance(1, true);
  r.nodes = 1;
  r.advance(2, true);
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kNominal);
}

TEST(Supervisor, ShortLossResumes) {
  Scene r;
  r.advance(1, true);
  r.advance(2, false);  // 2 s with none: creeping, inside the 4 s budget
  ASSERT_EQ(r.sup.mode(), SupervisorMode::kCreep);
  r.speed = 2;
  r.advance(0.1, true);  // back: but not for long enough yet
  r.advance(0.5, true);
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kNominal);
  EXPECT_TRUE(r.sup.status().reason.empty());
  EXPECT_EQ(r.sup.status().degraded_s, 0);
}

TEST(Supervisor, LongLossStopsAndThenResumes) {
  Scene r;
  r.advance(1, true);
  r.advance(1, false);
  r.speed = 2;
  r.advance(5, false);  // past the 4 s budget (time)
  ASSERT_EQ(r.sup.mode(), SupervisorMode::kStopped);
  EXPECT_NE(r.sup.status().reason.find("budget"), std::string::npos) << r.sup.status().reason;
  EXPECT_DOUBLE_EQ(r.sup.status().speed_limit_mps, 0);
  r.speed = 0;
  r.advance(3, false);
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kStopped);  // it stays stopped without perception
  r.advance(1, true);
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kNominal);
}

TEST(Supervisor, TheCreepBudgetIsDistanceToo) {
  SupervisorConfig config;
  config.creep_budget_s = 100;
  config.creep_budget_m = 10;
  Scene r(config);
  r.advance(1, true);
  r.speed = 5;
  r.advance(1.5, false);  // 0.5 s lost already + 1 s: ~5 m
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kCreep);
  r.advance(2, false);  // ~10 m by now
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kStopped);
}

TEST(Supervisor, AFlickerDoesNotRefillTheBudget) {
  Scene r;
  r.advance(1, true);
  r.advance(3.0, false);
  ASSERT_EQ(r.sup.mode(), SupervisorMode::kCreep);
  r.advance(0.1, true);  // under recover_s (0.2): still creeping
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kCreep);
  r.advance(1.5, false);  // gone again: the 4 s count never restarted
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kStopped);
}

TEST(Supervisor, CreepCutsTorqueAndBrakesAboveTheCreepSpeedOnly) {
  Scene r;
  r.advance(1, true);
  r.advance(1, false);
  ASSERT_EQ(r.sup.mode(), SupervisorMode::kCreep);
  DriveCommand cmd;
  cmd.torque_nm = 80;
  cmd.steer_deg = -12;
  cmd.brake_bar = 0;
  // Fast: no torque, brakes in proportion to the excess, steering untouched
  auto out = r.sup.limit(cmd, 10);
  EXPECT_EQ(out.torque_nm, 0);
  EXPECT_GT(out.brake_bar, 0);
  EXPECT_LE(out.brake_bar, r.sup.config().brake_bar_max);
  EXPECT_EQ(out.steer_deg, -12);
  // Well under the creep speed: the line's torque stands and there is no brake
  out = r.sup.limit(cmd, 0.5);
  EXPECT_EQ(out.torque_nm, 80);
  EXPECT_EQ(out.brake_bar, 0);
  // Near it: the torque fades
  out = r.sup.limit(cmd, 2.25 - 0.5);
  EXPECT_GT(out.torque_nm, 0);
  EXPECT_LT(out.torque_nm, 80);
  // A brake the line asked for is never lowered
  cmd.brake_bar = 60;
  EXPECT_EQ(r.sup.limit(cmd, 10).brake_bar, 60);
  EXPECT_EQ(r.sup.limit(cmd, 0.5).brake_bar, 60);
}

TEST(Supervisor, StoppedHoldsTheBrakesAndNeverRaisesWhatWasAsked) {
  Scene r;
  r.advance(1, true);
  r.speed = 2;
  r.advance(6, false);
  ASSERT_EQ(r.sup.mode(), SupervisorMode::kStopped);
  DriveCommand cmd;
  cmd.torque_nm = 80;
  cmd.mission_finished = true;
  auto out = r.sup.limit(cmd, 0);
  EXPECT_EQ(out.torque_nm, 0);
  EXPECT_EQ(out.brake_bar, r.sup.config().stop_brake_bar);
  EXPECT_TRUE(out.mission_finished);  // the driver's, unchanged
  cmd.brake_bar = 90;
  EXPECT_EQ(r.sup.limit(cmd, 0).brake_bar, 90);
}

TEST(Supervisor, UpdateReportsChangesOfMode) {
  Supervisor sup;
  sup.on_message(0);
  EXPECT_FALSE(sup.update(0.1, 1, 5));
  EXPECT_TRUE(sup.update(1.0, 1, 5));   // creep
  EXPECT_FALSE(sup.update(1.1, 1, 5));  // still
  sup.on_message(1.2);
  EXPECT_FALSE(sup.update(1.2, 1, 5));  // just back: not yet recovered
  sup.on_message(1.3);
  sup.on_message(1.4);
  EXPECT_TRUE(sup.update(1.4, 1, 5));  // three messages in a row: recovered
  EXPECT_EQ(sup.mode(), SupervisorMode::kNominal);
}

// Perception that comes in bursts with gaps just over the lost time must not cycle between creep
// and nominal for ever: the spent budget stays spent, and repeated losses stop the car
TEST(Supervisor, BurstAndGapPerceptionEndsStopped) {
  Scene r;
  r.advance(1, true);
  bool stopped = false;
  for (int i = 0; i < 20 && !stopped; ++i) {
    r.advance(0.3, true);   // a burst: three or more messages
    r.advance(0.7, false);  // then a gap past the lost time
    stopped = r.sup.mode() == SupervisorMode::kStopped;
  }
  EXPECT_TRUE(stopped);
}

TEST(Supervisor, TheBudgetRefillsOnlyAfterPerceptionStaysHealthy) {
  Scene r;
  r.advance(1, true);
  r.advance(3, false);  // 2.5 s creeping
  r.advance(0.5, true);
  ASSERT_EQ(r.sup.mode(), SupervisorMode::kNominal);
  r.advance(1, true);   // healthy 1 s: not refilled
  r.advance(2, false);  // lost again: only ~1.5 s of budget left, so it stops
  EXPECT_EQ(r.sup.mode(), SupervisorMode::kStopped);

  Scene q;
  q.advance(1, true);
  q.advance(3, false);
  q.advance(0.5, true);
  q.advance(3, true);   // healthy long enough: refilled
  q.advance(2, false);  // 1.5 s of creep, inside a fresh budget
  EXPECT_EQ(q.sup.mode(), SupervisorMode::kCreep);
}

// The line lost (#537): both cars spun on trackdrive and circled off the course at full lock, one at
// 27.6 m/s until its pack was empty, with nothing to stop them. Off the line or turned from it past
// the limits, for long enough, stops the car for good
TEST(Supervisor, OffTheLineStopsTheCarForGood) {
  Supervisor sup;
  double t = 0;
  for (; t < 1; t += 0.01) {
    EXPECT_FALSE(sup.on_line(t, 0.4, 0.2));  // a slide on the line: nominal
    sup.update(t, 0, 20);
  }
  EXPECT_EQ(sup.mode(), SupervisorMode::kNominal);
  EXPECT_FALSE(sup.on_line(t, 3.5, 0.3));  // off: not yet for long enough
  EXPECT_FALSE(sup.on_line(t + 0.05, 3.5, 0.3));
  EXPECT_TRUE(sup.on_line(t + 0.1, 3.5, 0.3));
  EXPECT_EQ(sup.mode(), SupervisorMode::kStopped);
  EXPECT_TRUE(sup.line_lost());
  EXPECT_NE(sup.status().reason.find("the line is lost"), std::string::npos) << sup.status().reason;
  EXPECT_EQ(sup.status().speed_limit_mps, 0);
  // Stopped: no torque, the brakes held, whatever the follower asks
  DriveCommand cmd;
  cmd.torque_nm = 500;
  cmd.steer_deg = 26.7;
  const auto out = sup.limit(cmd, 27.6);
  EXPECT_EQ(out.torque_nm, 0);
  EXPECT_EQ(out.brake_bar, sup.config().stop_brake_bar);
  // ...and nothing brings it back: back on the line, perception healthy
  for (double u = t + 0.2; u < t + 10; u += 0.01) {
    sup.on_message(u);
    EXPECT_FALSE(sup.on_line(u, 0, 0));
    EXPECT_FALSE(sup.update(u, 2, 0));
  }
  EXPECT_EQ(sup.mode(), SupervisorMode::kStopped);
}

TEST(Supervisor, ASpinIsTheLineLostAndABriefExcursionIsNot) {
  Supervisor spin;
  // Turned 90 deg from the line, on it: a spin
  EXPECT_FALSE(spin.on_line(0, 0.5, 1.6));
  EXPECT_TRUE(spin.on_line(0.1, 0.5, 1.6));
  EXPECT_EQ(spin.mode(), SupervisorMode::kStopped);
  // A heading wrapped past pi either way counts the same
  Supervisor wrapped;
  wrapped.on_line(0, 0, -3.0);
  EXPECT_TRUE(wrapped.on_line(0.1, 0, -3.0));
  // Off for less than line_lost_after_s, then back: nominal
  Supervisor brief;
  EXPECT_FALSE(brief.on_line(0, 3.2, 0));
  EXPECT_FALSE(brief.on_line(0.05, 3.2, 0));
  EXPECT_FALSE(brief.on_line(0.06, 1.0, 0));
  EXPECT_FALSE(brief.on_line(0.2, 3.2, 0));  // the time starts again
  EXPECT_EQ(brief.mode(), SupervisorMode::kNominal);
  // Not a number: no verdict, the state holds (neither latches nor clears an excursion)
  Supervisor nan;
  EXPECT_FALSE(nan.on_line(0, std::nan(""), 0));
  EXPECT_FALSE(nan.on_line(0.2, std::nan(""), 0));
  EXPECT_EQ(nan.mode(), SupervisorMode::kNominal);
  EXPECT_FALSE(nan.on_line(0.3, 3.5, 0));
  EXPECT_FALSE(nan.on_line(0.35, 0, std::nan("")));
  EXPECT_TRUE(nan.on_line(0.4, 3.5, 0));  // the excursion from 0.3 s, held through the NaN
}

// An excursion is only timed while the line is checked: a step not checked (the VCU not letting the
// stack drive, the mission over) forgets it
TEST(Supervisor, AStepNotCheckedForgetsTheExcursion) {
  Supervisor sup;
  EXPECT_FALSE(sup.on_line(0, 3.5, 0));
  sup.line_unchecked();
  EXPECT_FALSE(sup.on_line(0.2, 3.5, 0));  // the time starts again
  EXPECT_EQ(sup.mode(), SupervisorMode::kNominal);
  EXPECT_TRUE(sup.on_line(0.3, 3.5, 0));
}

// The follower's place on its line jumping further than the car could go is the line lost at once
TEST(Supervisor, TheFollowersPlaceJumpingIsTheLineLostAtOnce) {
  Supervisor sup;
  EXPECT_TRUE(sup.on_line(0, 0.1, 0.05, false));
  EXPECT_EQ(sup.mode(), SupervisorMode::kStopped);
  EXPECT_NE(sup.status().reason.find("jumped"), std::string::npos) << sup.status().reason;
}

// Stopped for a lost line, the steering goes from where it was to straight, at its rate, rather
// than the follower's full lock
TEST(Supervisor, StoppedForALostLineTheSteeringGoesStraight) {
  Supervisor sup;
  sup.on_line(1.0, 3.5, 0);
  ASSERT_TRUE(sup.on_line(1.1, 3.5, 0));
  DriveCommand cmd;
  cmd.steer_deg = -12;  // what the follower asked for when it was lost
  EXPECT_DOUBLE_EQ(sup.limit(cmd, 15, 1.1).steer_deg, -12);
  cmd.steer_deg = -26.7;  // the follower at full lock after
  const double rate = sup.config().stop_steer_rate_deg_s;
  EXPECT_NEAR(sup.limit(cmd, 12, 1.1 + 0.3).steer_deg, -12 + 0.3 * rate, 1e-9);
  EXPECT_EQ(sup.limit(cmd, 0, 1.1 + 1.0).steer_deg, 0);
  EXPECT_EQ(sup.limit(cmd, 0).steer_deg, -12);  // without the time: held
}

namespace {

// A straight corridor along +x, 4 m wide: blue cones on the left (y 2), yellow on the right (y -2),
// every 5 m from x 0 to `to`
std::vector<MapCone> corridor_cones(double to) {
  std::vector<MapCone> cones;
  for (double x = 0; x <= to; x += 5) {
    cones.push_back({x, 2, Colour::kBlue});
    cones.push_back({x, -2, Colour::kYellow});
  }
  return cones;
}

}  // namespace

TEST(Supervisor, TheCorridorTheMappedConesMake) {
  Supervisor sup;
  const auto cones = corridor_cones(100);
  using S = CorridorVerdict::State;
  EXPECT_EQ(sup.corridor(cones, 50, 0, 0).state, S::kInside);
  EXPECT_EQ(sup.corridor(cones, 50, 1.9, 0.5).state, S::kInside);  // near the blue, turned 29 deg
  EXPECT_EQ(sup.corridor(cones, 50, 3.4, 0).state, S::kInside);    // 1.4 m past the blue: in the margin
  EXPECT_EQ(sup.corridor(cones, 50, 3.6, 0).state, S::kOff);       // 1.6 m past it
  EXPECT_EQ(sup.corridor(cones, 50, -3.6, 0).state, S::kOff);      // past the yellow
  EXPECT_EQ(sup.corridor(cones, 50, 0, 1.2).state, S::kOff);       // 69 deg from the way through
  EXPECT_EQ(sup.corridor(cones, 50, 0, 3.1).state, S::kOff);       // the wrong way
  // No map yet, or one side only: no verdict
  EXPECT_EQ(sup.corridor({}, 50, 0, 0).state, S::kUnknown);
  std::vector<MapCone> blue_only;
  for (const auto& c : cones) {
    if (c.colour == Colour::kBlue) {
      blue_only.push_back(c);
    }
  }
  EXPECT_EQ(sup.corridor(blue_only, 50, 0, 0).state, S::kUnknown);
}

TEST(Supervisor, OffTheMappedCorridorStopsTheCarAndNoMapIsNoVerdict) {
  Supervisor sup;
  const auto cones = corridor_cones(100);
  // No cones yet (the map's start): nothing, however the car is turned
  for (double t = 0; t < 1; t += 0.01) {
    EXPECT_FALSE(sup.on_corridor(t, {}, 0, 0, 2.0));
  }
  // In the corridor, then drifting out past the blue cones
  double t = 1;
  for (double y = 0; y < 3.4; y += 0.02, t += 0.01) {
    EXPECT_FALSE(sup.on_corridor(t, cones, 50, y, 0)) << y;
  }
  bool stopped = false;
  for (double y = 3.4; y < 6 && !stopped; y += 0.02, t += 0.01) {
    stopped = sup.on_corridor(t, cones, 50, y, 0);
  }
  EXPECT_TRUE(stopped);
  EXPECT_EQ(sup.mode(), SupervisorMode::kStopped);
  EXPECT_NE(sup.status().reason.find("past the blue cones"), std::string::npos) << sup.status().reason;
}

TEST(Supervisor, LeavingEverythingMappedIsOffTheCorridor) {
  Supervisor sup;
  const auto cones = corridor_cones(20);
  sup.on_corridor(0, cones, 10, 0, 0);  // a corridor seen
  sup.on_corridor(0.1, cones, 60, 30, 0);
  EXPECT_TRUE(sup.on_corridor(0.2, cones, 60, 30, 0));
  EXPECT_NE(sup.status().reason.find("no mapped blue or yellow cone"), std::string::npos);
}

// The run ended by the stack (#539): the stopped-for-good paths ask the VCU for Emergency, in every
// command from then on, with the brakes held whether the VCU still lets the stack drive or not
TEST(Supervisor, TheLineLostAbortsTheRunOffCourse) {
  Supervisor sup;
  EXPECT_FALSE(sup.aborted());
  DriveCommand cmd;
  cmd.torque_nm = 300;
  EXPECT_FALSE(sup.limit(cmd, 20).abort);
  sup.on_line(0, 4, 0);
  ASSERT_TRUE(sup.on_line(0.1, 4, 0));
  EXPECT_TRUE(sup.aborted());
  EXPECT_EQ(sup.abort_reason(), AbortReason::kOffCourse);
  EXPECT_EQ(sup.status().abort, AbortReason::kOffCourse);
  EXPECT_NE(sup.status().reason.find("the line is lost"), std::string::npos) << sup.status().reason;
  EXPECT_NE(sup.status().reason.find("Emergency"), std::string::npos) << sup.status().reason;
  const auto out = sup.limit(cmd, 20);
  EXPECT_TRUE(out.abort);
  EXPECT_EQ(out.abort_reason, 1);  // dv_abort_reason's off course
  EXPECT_EQ(out.torque_nm, 0);
  EXPECT_EQ(out.brake_bar, sup.config().stop_brake_bar);
  // Latched: nothing clears it or changes its reason
  EXPECT_FALSE(sup.fault(1, "no pose"));
  for (double u = 0.2; u < 30; u += 0.01) {
    sup.on_message(u);
    sup.update(u, 2, 0);
  }
  EXPECT_EQ(sup.abort_reason(), AbortReason::kOffCourse);
  EXPECT_TRUE(sup.limit(DriveCommand{}, 0).abort);
}

TEST(Supervisor, PerceptionGoneForGoodAbortsTheRun) {
  Scene s;
  s.advance(2, true);
  s.advance(s.sup.config().perception_abort_after_s - 0.5, false);
  EXPECT_EQ(s.sup.mode(), SupervisorMode::kStopped);
  EXPECT_FALSE(s.sup.aborted());  // stopped, and it may come back yet (lost 0.5 s after the last)
  s.advance(1.5, false);
  EXPECT_TRUE(s.sup.aborted());
  EXPECT_EQ(s.sup.abort_reason(), AbortReason::kPerceptionLost);
  EXPECT_EQ(s.sup.limit(DriveCommand{}, 0).abort_reason, 2);
  // Back now: too late, the run is over
  s.advance(5, true);
  EXPECT_EQ(s.sup.mode(), SupervisorMode::kStopped);
  EXPECT_TRUE(s.sup.aborted());
}

TEST(Supervisor, PerceptionLostWhileStagingNeverAborts) {
  // A perception restart in Ready (the VCU not letting the stack drive) mustn't end the run
  Scene s;
  s.driving = false;
  s.advance(2, true);
  s.advance(60, false);
  EXPECT_FALSE(s.sup.aborted());
  // Driving now, still without perception: its own 20 s from here, not from the loss
  s.driving = true;
  s.advance(s.sup.config().perception_abort_after_s - 1, false);
  EXPECT_FALSE(s.sup.aborted());
  s.advance(1.5, false);
  EXPECT_TRUE(s.sup.aborted());
}

TEST(Supervisor, ShortLossesDontAddUpToAnAbort) {
  // Losses of 8 s, each back for 0.5 s: 40 s lost in all, never 20 s without a break
  Scene s;
  s.advance(2, true);
  for (int i = 0; i < 5; ++i) {
    s.advance(8, false);
    s.advance(0.5, true);
  }
  EXPECT_FALSE(s.sup.aborted());
}

TEST(Supervisor, PerceptionBackInTimeIsNoAbort) {
  // The perception-lost-long fault: 10 s without it, stopped, then back and driving
  Scene s;
  s.advance(2, true);
  s.advance(10, false);
  EXPECT_EQ(s.sup.mode(), SupervisorMode::kStopped);
  s.advance(2, true);
  EXPECT_EQ(s.sup.mode(), SupervisorMode::kNominal);
  EXPECT_FALSE(s.sup.aborted());
  EXPECT_FALSE(s.sup.limit(DriveCommand{}, 0).abort);
}

TEST(Supervisor, AStackFaultAbortsTheRun) {
  Supervisor sup;
  ASSERT_TRUE(sup.fault(3, "no pose for 1.0 s"));
  EXPECT_EQ(sup.abort_reason(), AbortReason::kStackFault);
  EXPECT_EQ(sup.mode(), SupervisorMode::kStopped);
  EXPECT_NE(sup.status().reason.find("no pose"), std::string::npos) << sup.status().reason;
  EXPECT_FALSE(sup.fault(4, "again"));
  // The line lost after it changes nothing: the first reason is kept
  sup.on_line(5, 10, 0);
  EXPECT_FALSE(sup.on_line(5.2, 10, 0));
  EXPECT_EQ(sup.abort_reason(), AbortReason::kStackFault);
  const auto out = sup.limit(DriveCommand{}, 5);
  EXPECT_TRUE(out.abort);
  EXPECT_EQ(out.abort_reason, 3);
}
