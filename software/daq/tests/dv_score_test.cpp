// A driverless run scored as the officials would (ksu_daq/sim/dv_score.hpp): a car driven
// along the exported DV tracks' lines at a set speed, then each of the rules broken in turn.
#include "ksu_daq/sim/dv_score.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

using ksu_daq::sim::DvScore;
using ksu_daq::sim::DvScoreResult;
using ksu_daq::sim::DvStatus;
using ksu_daq::sim::Track;

namespace {

Track load(const std::string& name) {
  std::string error;
  auto t = Track::load(std::string(KSU_DAQ_DATA) + "/tracks/" + name + ".json", error);
  EXPECT_TRUE(t) << error;
  return *t;
}

// The value of `ys` at `s` along the track's centerline
double at(const Track& t, double s, const std::vector<double>& ys) {
  const auto it = std::lower_bound(t.s.begin(), t.s.end(), s);
  if (it == t.s.begin()) {
    return ys.front();
  }
  if (it == t.s.end()) {
    return ys.back();
  }
  const size_t i = size_t(it - t.s.begin());
  const double f = (s - t.s[i - 1]) / (t.s[i] - t.s[i - 1]);
  return ys[i - 1] + f * (ys[i] - ys[i - 1]);
}

// How a run goes: Ready at `ready_at`, Go pressed at 5 s, Driving at 7 s, the car standing for
// `hold` s (DD.3.2.3 wants 3), then along the line at `speed`, off it by `lateral(s)`, stopping
// `stop_past` m past the finish, the VCU's final status after `finished_after_stop`
struct Drive {
  double speed = 10;
  double stop_past = 10;
  double ready_at = 1;
  double hold = 3.1;
  double finished_after_stop = 0.5;
  DvStatus final_status = DvStatus::kFinished;
  double wait = 0;  // s standing in Driving before moving off (a mapping stack waiting for its map)
  std::function<double(double)> lateral = [](double) { return 0.0; };

  DvScoreResult drive(const Track& t) const {
    DvScore score(t);
    const double dt = 0.01, go = 7;
    const double s_end = t.s_finish + stop_past;
    double s = t.s.front();
    double stopped_at = -1;
    score.go_pressed(go - 2);
    for (double time = 0; time < 200 && !score.done(); time += dt) {
      DvStatus status = time < ready_at ? DvStatus::kOff : DvStatus::kReady;
      double v = 0;
      if (time >= go && ready_at < go) {
        status = DvStatus::kDriving;
        if (time < go + hold + wait) {
          // standing still: the hold, and any wait after it
        } else if (s < s_end) {
          v = speed;
          s = std::min(s + v * dt, s_end);
        } else if (stopped_at < 0) {
          stopped_at = time;
        }
        if (stopped_at >= 0 && time - stopped_at >= finished_after_stop) {
          status = final_status;
        }
      }
      const double h = at(t, s, t.heading), e = lateral(s);
      score.step(time, at(t, s, t.x) - e * std::sin(h), at(t, s, t.y) + e * std::cos(h), h, v, status);
    }
    return score.result();
  }
};

std::string failures(const DvScoreResult& r) {
  std::string out;
  for (const auto& f : r.failures) {
    out += f + "; ";
  }
  return out;
}

}  // namespace

TEST(DvScore, ACleanAccelerationRunPasses) {
  const Track t = load("dv_acceleration");
  const auto r = Drive{}.drive(t);
  EXPECT_TRUE(r.passed()) << failures(r);
  ASSERT_TRUE(r.run_time_s);
  EXPECT_NEAR(*r.run_time_s, 75.0 / 10, 0.05);  // the 75 m at 10 m/s
  ASSERT_TRUE(r.stopped_at_m);
  EXPECT_NEAR(*r.stopped_at_m, 10, 0.5);
  EXPECT_NEAR(*r.ready_after_s, 1, 0.02);
  EXPECT_TRUE(r.cones.empty());
}

TEST(DvScore, TheCarStandsForThreeSecondsInDrivingBeforeMoving_DD_3_2_3) {
  for (const char* name : {"dv_acceleration", "dv_skidpad", "dv_autocross_1"}) {
    const Track t = load(name);
    const auto clean = Drive{}.drive(t);
    EXPECT_TRUE(clean.passed()) << name << ": " << failures(clean);
    ASSERT_TRUE(clean.driving_to_moving_s) << name;
    EXPECT_NEAR(*clean.driving_to_moving_s, 3.1, 0.05) << name;

    Drive early;
    early.hold = 2.5;  // moving half a second early
    const auto r = early.drive(t);
    EXPECT_FALSE(r.passed()) << name;
    EXPECT_NE(failures(r).find("(DD.3.2.3)"), std::string::npos) << name << ": " << failures(r);

    Drive at_once;
    at_once.hold = 0;
    EXPECT_NE(failures(at_once.drive(t)).find("(DD.3.2.3)"), std::string::npos) << name;
  }
}

TEST(DvScore, StatusLagDoesntFailACleanHold_DD_3_2_3) {
  // Seen 2.95 s after Driving: the status reached the scorer a little late
  const Track t = load("dv_acceleration");
  Drive lagged;
  lagged.hold = 2.95;
  const auto r = lagged.drive(t);
  EXPECT_EQ(failures(r).find("(DD.3.2.3)"), std::string::npos) << failures(r);
}

TEST(DvScore, ARunThatEndedInEmergencyBeforeStartingIsNotAlsoADnf_DD_3_2_4) {
  const Track t = load("dv_acceleration");
  DvScore score(t);
  score.go_pressed(5);
  for (double time = 0; time < 100 && !score.done(); time += 0.01) {
    const DvStatus s = time < 1 ? DvStatus::kOff : time < 7 ? DvStatus::kReady
                       : time < 12                         ? DvStatus::kDriving
                                                           : DvStatus::kEmergency;
    score.step(time, t.x.front(), t.y.front(), t.heading.front(), 0, s);
  }
  const auto r = score.result();
  EXPECT_EQ(r.final_status, DvStatus::kEmergency);
  EXPECT_EQ(failures(r).find("(DD.3.2.4)"), std::string::npos) << failures(r);
}

TEST(DvScore, ARunNotStartedWithin30sOfGoIsADnf_DD_3_2_4) {
  for (const char* name : {"dv_acceleration", "dv_skidpad", "dv_autocross_1"}) {
    const Track t = load(name);
    // Go at 5 s, Driving at 7 s. Not moving by 35 s is a DNF, and the scorer ends the run there
    Drive late;
    late.hold = 29;  // would move at 36 s: 31 s after Go
    const auto r = late.drive(t);
    EXPECT_FALSE(r.passed()) << name;
    EXPECT_FALSE(r.go_to_moving_s) << name;  // the run was over at 35 s
    EXPECT_NE(failures(r).find("hadn't started 30 s after Go: DNF (DD.3.2.4)"), std::string::npos)
        << name << ": " << failures(r);

    Drive never;
    never.hold = 1e6;
    const auto stuck = never.drive(t);
    EXPECT_FALSE(stuck.passed()) << name;
    EXPECT_NE(failures(stuck).find("(DD.3.2.4)"), std::string::npos) << name << ": " << failures(stuck);

    Drive in_time;
    in_time.hold = 27;  // moving at 34 s: 29 s after Go
    const auto ok = in_time.drive(t);
    EXPECT_EQ(failures(ok).find("(DD.3.2.4)"), std::string::npos) << name << ": " << failures(ok);
    ASSERT_TRUE(ok.go_to_moving_s) << name;
    EXPECT_NEAR(*ok.go_to_moving_s, 29, 0.05) << name;
  }
}

TEST(DvScore, StoppingPastTheZoneIsAnUnsafeStop_DD_2_1_3_a) {
  const Track t = load("dv_acceleration");
  Drive run;
  run.stop_past = 76;  // 75 allowed (DD.4.2.4)
  const auto r = run.drive(t);
  EXPECT_FALSE(r.passed());
  EXPECT_NE(failures(r).find("unsafe stop (DD.2.1.3 a)"), std::string::npos) << failures(r);
}

TEST(DvScore, NotFinishedWithin30sOfStoppingIsAnUnsafeStop_DD_2_1_3_b) {
  const Track t = load("dv_acceleration");
  Drive run;
  run.finished_after_stop = 31;
  const auto r = run.drive(t);
  EXPECT_FALSE(r.passed());
  EXPECT_NE(failures(r).find("unsafe stop (DD.2.1.3 b)"), std::string::npos) << failures(r);
}

TEST(DvScore, AllFourWheelsOutIsOffCourse_DD_2_1_2) {
  const Track t = load("dv_acceleration");
  Drive run;
  // Across the right edge (2.56 m to the cones' centres) for 10 m mid-run, wheels and all
  run.lateral = [](double s) { return s > 40 && s < 50 ? -3.5 : 0.0; };
  const auto r = run.drive(t);
  ASSERT_TRUE(r.off_course_at_s);
  EXPECT_NEAR(*r.off_course_at_s, 40, 1);
  EXPECT_FALSE(r.passed());
}

TEST(DvScore, BrushingTheEdgeKnocksConesDown) {
  const Track t = load("dv_acceleration");
  Drive run;
  run.lateral = [](double s) { return s > 20 && s < 60 ? 2.0 : 0.0; };  // its side on the blue cones
  const auto r = run.drive(t);
  EXPECT_FALSE(r.cones.empty());
  EXPECT_FALSE(r.off_course_at_s);
  EXPECT_NE(failures(r).find("cones down"), std::string::npos) << failures(r);
}

TEST(DvScore, ASpareConeUnderTheCarIsntACourseCone_DD_1_2_1) {
  Track t = load("dv_acceleration");
  const size_t mid = t.x.size() / 2;
  t.cones.push_back({t.x[mid], t.y[mid], "", "spare", "orange"});
  EXPECT_TRUE(t.cones_touching(t.x[mid], t.y[mid], t.heading[mid], 1.4, 0.7).empty());
  t.cones.back().role = "course";
  EXPECT_EQ(t.cones_touching(t.x[mid], t.y[mid], t.heading[mid], 1.4, 0.7).size(), 1u);
  t.cones.back().role = "spare";
  const auto r = Drive{}.drive(t);
  EXPECT_TRUE(r.passed()) << failures(r);
  EXPECT_TRUE(r.cones.empty());
}

TEST(DvScore, AnEmergencyIsntAFinish) {
  const Track t = load("dv_acceleration");
  Drive run;
  run.final_status = DvStatus::kEmergency;
  const auto r = run.drive(t);
  EXPECT_NE(failures(r).find("ended emergency"), std::string::npos) << failures(r);
}

TEST(DvScore, ReadyWithinAMinuteOfStaging_DD_3_1_5) {
  const Track t = load("dv_acceleration");
  Drive run;
  run.ready_at = 1e9;
  const auto r = run.drive(t);
  EXPECT_NE(failures(r).find("not Ready within 60 s"), std::string::npos) << failures(r);
}

TEST(DvScore, SkidpadTimesItsFourLapsAndTheTimedTwo_D_10_2_3) {
  const Track t = load("dv_skidpad");
  const auto r = Drive{}.drive(t);
  EXPECT_TRUE(r.passed()) << failures(r);
  ASSERT_EQ(r.lap_times_s.size(), 4u);
  const double lap = 2 * M_PI * 9.125 / 10;  // the driven circle at 10 m/s
  for (const double l : r.lap_times_s) {
    EXPECT_NEAR(l, lap, 0.05);
  }
  ASSERT_TRUE(r.run_time_s);
  EXPECT_NEAR(*r.run_time_s, lap, 0.05);
}

TEST(DvScore, SkidpadNeverFinishingItsLapsFails) {
  const Track t = load("dv_skidpad");
  Drive run;
  run.stop_past = -60;  // stops a lap short
  const auto r = run.drive(t);
  EXPECT_FALSE(r.passed());
  EXPECT_NE(failures(r).find("timing lines"), std::string::npos) << failures(r);
}

namespace {

// An EBS test (DI.2.2): from the line's start, accelerating at `accel` to `top` m/s and holding
// it; the plant presses Stop when the score says it's due; the car then slows at `decel` (after
// `delay` s, the EBS building pressure), and the VCU says Emergency (or `final_status`)
struct EbsDrive {
  double accel = 6;
  double top = 11.4;
  double decel = 12;
  double delay = 0.15;
  bool press_stop = true;
  DvStatus final_status = DvStatus::kEmergency;

  DvScoreResult drive(const Track& t) const {
    DvScore score(t);
    const double dt = 0.001, go = 7;
    double s = t.s.front(), v = 0;
    double pressed_t = -1;
    for (double time = 0; time < 100 && !score.done(); time += dt) {
      DvStatus status = time < 1 ? DvStatus::kOff : DvStatus::kReady;
      if (time >= go) {
        status = DvStatus::kDriving;
        if (pressed_t < 0) {
          v = std::min(v + accel * dt, top);
        } else {
          status = final_status;
          if (time - pressed_t >= delay) {
            v = std::max(v - decel * dt, 0.0);
          }
        }
        s += v * dt;
      }
      const double h = at(t, s, t.heading);
      score.step(time, at(t, s, t.x), at(t, s, t.y), h, v, status);
      if (press_stop && pressed_t < 0 && score.ebs_stop_due()) {
        score.stop_pressed();
        pressed_t = time;
      }
    }
    return score.result();
  }
};

}  // namespace

TEST(DvScore, AnEbsTestStopsWithin8_5mOfTheRemoteStop_DI_2_2) {
  const Track t = load("dv_ebs_test");
  ASSERT_EQ(t.kind, "ebs-test");
  const auto r = EbsDrive{}.drive(t);
  EXPECT_TRUE(r.passed()) << failures(r);
  ASSERT_TRUE(r.reached_ebs_speed_at_m && r.stop_pressed_at_m && r.stopped_at_m);
  EXPECT_LE(*r.reached_ebs_speed_at_m, 20);
  EXPECT_GE(*r.stop_pressed_at_m, 20);  // not before the 20 m
  EXPECT_NEAR(*r.stopped_at_m, 11.4 * 0.15 + 11.4 * 11.4 / 24, 0.3);
  EXPECT_EQ(r.final_status, DvStatus::kEmergency);
}

TEST(DvScore, AnEbsTestStoppingPast8_5mFails_DI_2_2) {
  const Track t = load("dv_ebs_test");
  EbsDrive run;
  run.decel = 7;  // 11.4 m/s takes 9.3 m after the 0.15 s delay's 1.7
  const auto r = run.drive(t);
  EXPECT_FALSE(r.passed());
  EXPECT_NE(failures(r).find("after the remote stop, 8.5 allowed (DI.2.2)"), std::string::npos) << failures(r);
}

TEST(DvScore, AnEbsTestNotAt40kmhWithin20mFails_DI_2_2) {
  const Track t = load("dv_ebs_test");
  EbsDrive run;
  run.accel = 1.5;  // 40 km/h takes 41 m
  const auto r = run.drive(t);
  EXPECT_FALSE(r.passed());
  EXPECT_NE(failures(r).find("km/h"), std::string::npos) << failures(r);
  EXPECT_NE(failures(r).find("(DI.2.2)"), std::string::npos) << failures(r);
}

TEST(DvScore, AnEbsTestThatNeverGetsToSpeedFails_DI_2_2) {
  const Track t = load("dv_ebs_test");
  EbsDrive run;
  run.top = 8;  // under 40 km/h: the plant never presses Stop, and the run times out
  const auto r = run.drive(t);
  EXPECT_FALSE(r.passed());
  EXPECT_NE(failures(r).find("never reached 40 km/h"), std::string::npos) << failures(r);
}

TEST(DvScore, AnEbsTestEndingFinishedIsWrong_DO_1_1) {
  // The remote stop opens the shutdown circuit: Emergency, never Finished
  const Track t = load("dv_ebs_test");
  EbsDrive run;
  run.final_status = DvStatus::kFinished;
  const auto r = run.drive(t);
  EXPECT_FALSE(r.passed());
  EXPECT_NE(failures(r).find("not Emergency"), std::string::npos) << failures(r);
}

namespace {

// An inspection (DO.1.3): Ready at 1 s, Go at 7, then `duration` s of the steering swinging
// `steer_deg` either way at `cycles_per_s` and the wheels turning at `wheels_ms`, the car
// staying at `stray` m off its place, then Finished (or `final_status`)
struct InspectionDrive {
  double duration = 26.5;
  double steer_deg = 25;
  double cycles_per_s = 0.3;
  double wheels_ms = 0.8;
  double stray = 0;
  DvStatus final_status = DvStatus::kFinished;

  DvScoreResult drive(const Track& t) const {
    DvScore score(t);
    const double dt = 0.01, go = 7, pi = 3.14159265358979;
    for (double time = 0; time < 100 && !score.done(); time += dt) {
      const double since_go = time - go;
      DvStatus status = time < 1 ? DvStatus::kOff : DvStatus::kReady;
      double steer = 0, wheels = 0;
      if (since_go >= 0) {
        status = since_go < duration ? DvStatus::kDriving : final_status;
        if (status == DvStatus::kDriving) {
          steer = steer_deg * std::sin(2 * pi * cycles_per_s * since_go);
          wheels = wheels_ms;
        }
      }
      score.observe(steer, wheels);
      score.step(time, t.x.front() + (since_go > 5 ? stray : 0), t.y.front(), t.heading.front(), 0, status);
    }
    return score.result();
  }
};

}  // namespace

TEST(DvScore, ACleanInspectionPasses_DO_1_3) {
  const Track t = load("dv_inspection");
  ASSERT_EQ(t.kind, "inspection");
  const auto r = InspectionDrive{}.drive(t);
  EXPECT_TRUE(r.passed()) << failures(r);
  ASSERT_TRUE(r.go_to_finished_s);
  EXPECT_NEAR(*r.go_to_finished_s, 26.5, 0.05);
  EXPECT_NEAR(r.steer_max_deg, 25, 0.5);
  EXPECT_NEAR(r.steer_min_deg, -25, 0.5);
  EXPECT_GE(r.steer_crossings, 14);  // 26.5 s at 0.3 Hz is 8 cycles
  EXPECT_NEAR(r.wheel_speed_peak_ms, 0.8, 1e-9);
}

TEST(DvScore, TheStartRulesDontApplyToTheInspection_DD_3_2_3) {
  // The inspection's car stays put by design (DO.1.3), and its wheels turn from Driving on
  const Track t = load("dv_inspection");
  const auto r = InspectionDrive{}.drive(t);
  EXPECT_EQ(failures(r).find("DD.3.2"), std::string::npos) << failures(r);
  EXPECT_FALSE(r.driving_to_moving_s);
}

TEST(DvScore, AnInspectionFinishedTooSoonOrTooLateFails_DO_1_3_2) {
  const Track t = load("dv_inspection");
  for (const double duration : {24.0, 31.0}) {
    InspectionDrive run;
    run.duration = duration;
    const auto r = run.drive(t);
    EXPECT_FALSE(r.passed()) << duration;
    EXPECT_NE(failures(r).find("(DO.1.3.2)"), std::string::npos) << failures(r);
  }
}

TEST(DvScore, AnInspectionThatDoesntSweepTheSteeringFails_DO_1_3) {
  const Track t = load("dv_inspection");
  InspectionDrive small;
  small.steer_deg = 8;  // either way, but not far
  EXPECT_NE(failures(small.drive(t)).find("steering swept"), std::string::npos);
  InspectionDrive one_way;
  one_way.cycles_per_s = 0.01;  // 0.27 cycles: out and back
  EXPECT_NE(failures(one_way.drive(t)).find("steering swept"), std::string::npos);
}

TEST(DvScore, AnInspectionDrivetrainThatIsntTurningSlowlyFails_DO_1_3) {
  const Track t = load("dv_inspection");
  InspectionDrive still, fast;
  still.wheels_ms = 0;
  fast.wheels_ms = 6;
  EXPECT_NE(failures(still.drive(t)).find("didn't turn"), std::string::npos);
  EXPECT_NE(failures(fast.drive(t)).find("is slow"), std::string::npos);
}

TEST(DvScore, AnInspectionCarThatMovesFails_DO_1_3) {
  const Track t = load("dv_inspection");
  InspectionDrive run;
  run.stray = 0.5;
  EXPECT_NE(failures(run.drive(t)).find("wheels off the ground"), std::string::npos);
}

TEST(DvScore, AnInspectionEndingInEmergencyFails) {
  const Track t = load("dv_inspection");
  InspectionDrive run;
  run.final_status = DvStatus::kEmergency;
  EXPECT_NE(failures(run.drive(t)).find("not Finished"), std::string::npos);
}

namespace {

double loop_length(const Track& t) {
  return t.s.back() + std::hypot(t.x.front() - t.x.back(), t.y.front() - t.y.back());
}

// Trackdrive (#537): laps of ac18's loop from the line at `speed`, stopping `stop_past` m past it
// after `drive_laps`, the VCU Finished `finished_after_stop` later. Or standing `stand_at` m into
// the run in Driving (the stack's supervisor stopping a car that has lost the line)
struct LapDrive {
  int laps = 2;
  double drive_laps = 2;
  double speed = 15;
  double stop_past = 12;
  double stand_at = -1;
  double finished_after_stop = 0.5;
  // Standing: the stack aborts (#539) and the VCU goes to Emergency this long after, saying why
  double abort_after_stop = -1;
  int reason = 10, abort_reason = 1;
  double hold = 3.1;  // standing in Driving first (DD.3.2.3), Go pressed 2 s before Driving

  DvScoreResult drive(const Track& t) const {
    DvScore score(t);
    score.set_laps(laps);
    const double length = loop_length(t);
    const double end = stand_at >= 0 ? stand_at : drive_laps * length + stop_past;
    const double dt = 0.01, go = 7;
    double d = 0, stopped_at = -1;
    score.go_pressed(go - 2);
    for (double time = 0; time < laps * 400.0 && !score.done(); time += dt) {
      DvStatus status = time < 1 ? DvStatus::kOff : DvStatus::kReady;
      double v = 0;
      if (time >= go) {
        status = DvStatus::kDriving;
        if (time < go + hold) {
          // the hold
        } else if (d < end) {
          v = speed;
          d = std::min(d + v * dt, end);
        } else if (stopped_at < 0) {
          stopped_at = time;
        }
        if (stand_at < 0 && stopped_at >= 0 && time - stopped_at >= finished_after_stop) {
          status = DvStatus::kFinished;
        }
        if (stand_at >= 0 && abort_after_stop >= 0 && stopped_at >= 0 && time - stopped_at >= abort_after_stop) {
          status = DvStatus::kEmergency;
          score.observe_reason(reason, abort_reason);
        }
      }
      const double s = std::fmod(d, length);
      const double h = at(t, s, t.heading);
      score.step(time, at(t, s, t.x), at(t, s, t.y), h, v, status);
    }
    return score.result();
  }
};

}  // namespace

TEST(DvScore, TrackdriveLapsOfTheLoopAndTheStopPastTheLinePass) {
  const Track t = load("ac18");
  const auto r = LapDrive{}.drive(t);
  EXPECT_TRUE(r.passed()) << failures(r);
  EXPECT_EQ(r.laps_done, 2);
  ASSERT_EQ(r.lap_times_s.size(), 2u);
  const double lap = loop_length(t) / 15;
  EXPECT_NEAR(r.lap_times_s[0], lap, 0.1);
  EXPECT_NEAR(r.lap_times_s[1], lap, 0.1);
  ASSERT_TRUE(r.run_time_s);
  EXPECT_NEAR(*r.run_time_s, 2 * lap, 0.1);
  ASSERT_TRUE(r.stopped_at_m);
  EXPECT_NEAR(*r.stopped_at_m, 12, 1);
  EXPECT_TRUE(r.cones.empty());
}

TEST(DvScore, TrackdriveShortOfItsLapsIsADnf) {
  const Track t = load("ac18");
  LapDrive run;
  run.laps = 3;  // two driven, then the stop
  const auto r = run.drive(t);
  EXPECT_FALSE(r.passed());
  EXPECT_EQ(r.laps_done, 2);
  EXPECT_NE(failures(r).find("2 of the 3 laps (DNF)"), std::string::npos) << failures(r);
}

TEST(DvScore, TrackdriveStoppingPastTheZoneIsAnUnsafeStop_DD_2_1_3_a) {
  const Track t = load("ac18");
  LapDrive run;
  run.stop_past = 35;  // 30 allowed where the track gives no zone (DD.4.5)
  const auto r = run.drive(t);
  EXPECT_NE(failures(r).find("unsafe stop (DD.2.1.3 a)"), std::string::npos) << failures(r);
}

// A car standing mid-course in Driving (its stack's supervisor stopped it: the line lost) never
// Finishes: the run ends once Finished would have been due, and fails, rather than running on
TEST(DvScore, StandingInDrivingShortOfTheFinishEndsTheRunAndFails_DD_2_1_3_b) {
  const Track t = load("ac18");
  LapDrive run;
  run.stand_at = 700;
  const auto r = run.drive(t);
  ASSERT_TRUE(r.standing_since_s);
  EXPECT_FALSE(r.passed());
  EXPECT_NE(failures(r).find("never Finished"), std::string::npos) << failures(r);
  EXPECT_NE(failures(r).find("0 of the 2 laps"), std::string::npos) << failures(r);
  EXPECT_EQ(failures(r).find("hadn't ended"), std::string::npos) << failures(r);
}

// The stack ends the run (#539): the VCU's Emergency for its abort is a DNF with the stack's reason,
// and it ends the run at once rather than once Finished would have been due
TEST(DvScore, TheStacksAbortIsADnfWithItsReason) {
  const Track t = load("ac18");
  LapDrive run;
  run.stand_at = 700;
  run.abort_after_stop = 0.1;
  const auto r = run.drive(t);
  EXPECT_FALSE(r.passed());
  EXPECT_EQ(r.final_status, DvStatus::kEmergency);
  EXPECT_FALSE(r.standing_since_s);
  ASSERT_TRUE(r.reason);
  EXPECT_EQ(*r.reason, 10);
  EXPECT_NE(failures(r).find("the stack's abort (off course), not Finished: DNF"), std::string::npos)
      << failures(r);
  EXPECT_NE(failures(r).find("0 of the 2 laps (DNF)"), std::string::npos) << failures(r);
  // Another reason says so
  run.reason = 1;
  run.abort_reason = 0;
  EXPECT_NE(failures(run.drive(t)).find("ended emergency (remote stop)"), std::string::npos);
}

TEST(DvScore, StandingInDrivingBeforeFirstMovingOffIsNotAnUnsafeStop) {
  const Track t = load("dv_autocross_1");
  Drive run;
  run.wait = 20;  // with the 3 s hold and Go 2 s before Driving, moving 25 s after Go: inside DD.3.2.4's 30 s
  const auto r = run.drive(t);
  EXPECT_FALSE(r.standing_since_s);
  EXPECT_TRUE(r.passed()) << failures(r);
}

// A car that never moves off after Go is DD.3.2.4's DNF (30 s), once, and not also an unsafe stop
TEST(DvScore, NeverMovingOffIsTheGoDnfAndNotAlsoAnUnsafeStop) {
  const Track t = load("dv_autocross_1");
  Drive run;
  run.wait = 1000;
  const auto r = run.drive(t);
  EXPECT_FALSE(r.standing_since_s);
  const std::string f = failures(r);
  EXPECT_NE(f.find("DD.3.2.4"), std::string::npos) << f;
  EXPECT_EQ(f.find("unsafe stop (DD.2.1.3 b)"), std::string::npos) << f;
}

TEST(DvScore, StandingInDrivingOnAnOpenTrackEndsTheRunToo) {
  const Track t = load("dv_autocross_1");
  Drive run;
  run.stop_past = -200;  // stands 200 m short of the finish, in Driving
  run.finished_after_stop = 1000;
  const auto r = run.drive(t);
  ASSERT_TRUE(r.standing_since_s);
  EXPECT_NE(failures(r).find("never Finished"), std::string::npos) << failures(r);
}
