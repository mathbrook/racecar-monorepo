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

// How a run goes: Ready at `ready_at`, Go at 7 s, along the line at `speed`, off it by
// `lateral(s)`, stopping `stop_past` m past the finish, the VCU's final status after
// `finished_after_stop`
struct Drive {
  double speed = 10;
  double stop_past = 10;
  double ready_at = 1;
  double finished_after_stop = 0.5;
  DvStatus final_status = DvStatus::kFinished;
  std::function<double(double)> lateral = [](double) { return 0.0; };

  DvScoreResult drive(const Track& t) const {
    DvScore score(t);
    const double dt = 0.01, go = 7;
    const double s_end = t.s_finish + stop_past;
    double s = t.s.front();
    double stopped_at = -1;
    for (double time = 0; time < 200 && !score.done(); time += dt) {
      DvStatus status = time < ready_at ? DvStatus::kOff : DvStatus::kReady;
      double v = 0;
      if (time >= go && ready_at < go) {
        status = DvStatus::kDriving;
        if (s < s_end) {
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
