// The perception-lost faults (ksu_daq/sim/dv_fault.hpp): the sensors fall silent while the stack
// drives, and the car must slow (and, for a long loss, stop) and resume: no Emergency, the stack
// being alive on CAN.
#include <gtest/gtest.h>

#include <algorithm>

#include "ksu_daq/sim/dv_fault.hpp"

using namespace ksu_daq::sim::dv;
using ksu_daq::sim::DvStatus;

namespace {

// A car under a supervisor: it reacts `lag` after the sensors are cut, creeps for `creep_for` s,
// then stops; goes nominal `resume_lag` after the sensors are back. Speed follows the mode:
// nominal 10 m/s, creep 2, stopped 0, at 5 m/s^2 down and 3 up. The failure flags break it.
struct Car {
  PerceptionLossCheck check;
  double lag = 0.5, creep_for = 4, resume_lag = 0.3;
  bool vcu_emergency = false, supervisor_silent = false, stays_fast = false;

  double speed = 10;
  int mode = 1;
  bool had_cut = false;
  double cut_t = 0, restored_t = -1;

  void go(double end = 40) {
    for (double t = 0; t < end && !check.done(); t += 0.01) {
      if (check.cut() && !had_cut) {
        had_cut = true;
        cut_t = t;
      }
      if (had_cut && !check.cut() && restored_t < 0) {
        restored_t = t;
      }
      const double since = t - cut_t;
      if (check.cut()) {
        mode = supervisor_silent || since < lag ? 1 : since < lag + creep_for ? 2 : 3;
      } else if (restored_t >= 0 && t - restored_t >= resume_lag) {
        mode = 1;
      }
      const double target = stays_fast ? 10 : mode == 1 ? 10 : mode == 2 ? 2 : 0;
      speed += std::clamp(target - speed, -5 * 0.01, 3 * 0.01);
      check.step({t, vcu_emergency && check.cut() ? DvStatus::kEmergency : DvStatus::kDriving, speed, mode,
                  mode >= 2});
    }
  }
};

}  // namespace

TEST(PerceptionFault, NamesAndTimes) {
  const auto s = parse_perception_fault("perception-lost@3");
  ASSERT_TRUE(s);
  EXPECT_FALSE(s->node_dies);
  EXPECT_DOUBLE_EQ(s->at_s, 3);
  EXPECT_DOUBLE_EQ(s->gap_s, 2.5);
  const auto l = parse_perception_fault("perception-lost-long");
  ASSERT_TRUE(l);
  EXPECT_TRUE(l->node_dies);
  EXPECT_DOUBLE_EQ(l->gap_s, 10);
  EXPECT_FALSE(parse_perception_fault("perception"));
  EXPECT_FALSE(parse_perception_fault("perception-lost@"));
  EXPECT_FALSE(parse_perception_fault("perception-lost@-1"));
  EXPECT_FALSE(parse_fault("perception-lost")) << "not one of the Emergency faults";
}

TEST(PerceptionFault, AShortLossSlowsThenResumesAndPasses) {
  Car c{PerceptionLossCheck({false, 1, 2.5})};
  c.go();
  EXPECT_TRUE(c.check.passed()) << (c.check.failures().empty() ? "not done" : c.check.failures()[0]);
}

TEST(PerceptionFault, ALongLossStopsThenResumesAndPasses) {
  Car c{PerceptionLossCheck({true, 1, 10})};
  c.go();
  EXPECT_TRUE(c.check.passed()) << (c.check.failures().empty() ? "not done" : c.check.failures()[0]);
}

TEST(PerceptionFault, SensorsAreCutOnlyInTheGap) {
  PerceptionLossCheck check({true, 1, 2});
  for (double t = 0; t < 1.0; t += 0.01) {
    check.step({t, DvStatus::kDriving, 10, 1, false});
    EXPECT_FALSE(check.cut());
  }
  check.step({1.0, DvStatus::kDriving, 10, 1, false});
  EXPECT_TRUE(check.cut());
  EXPECT_TRUE(check.tokens_gone());
  check.step({3.0, DvStatus::kDriving, 10, 2, true});
  EXPECT_FALSE(check.cut()) << "two seconds on";
}

TEST(PerceptionFault, ACarThatKeepsDrivingFastFails) {
  Car c{PerceptionLossCheck({false, 1, 2.5})};
  c.stays_fast = true;
  c.go();
  ASSERT_FALSE(c.check.failures().empty());
  EXPECT_NE(c.check.failures()[0].find("didn't slow"), std::string::npos) << c.check.failures()[0];
}

TEST(PerceptionFault, ASilentSupervisorFails) {
  Car c{PerceptionLossCheck({false, 1, 2.5})};
  c.supervisor_silent = true;
  c.go();
  ASSERT_FALSE(c.check.failures().empty());
  EXPECT_NE(c.check.failures()[0].find("never reported creep"), std::string::npos) << c.check.failures()[0];
}

TEST(PerceptionFault, ALongLossThatNeverStopsFails) {
  Car c{PerceptionLossCheck({true, 1, 10})};
  c.creep_for = 100;  // creeps for ever
  c.go();
  ASSERT_FALSE(c.check.failures().empty());
  EXPECT_NE(c.check.failures()[0].find("didn't stop"), std::string::npos) << c.check.failures()[0];
}

TEST(PerceptionFault, AShortLossThatStopsTheCarFails) {
  Car c{PerceptionLossCheck({false, 1, 2.5})};
  c.creep_for = 0.5;  // gives up quickly: stopped inside a short loss
  c.go();
  ASSERT_FALSE(c.check.failures().empty());
  EXPECT_NE(c.check.failures()[0].find("was stopped for it"), std::string::npos) << c.check.failures()[0];
}

TEST(PerceptionFault, TheVcuGoingToEmergencyFails) {
  Car c{PerceptionLossCheck({false, 1, 2.5})};
  c.vcu_emergency = true;
  c.go();
  ASSERT_FALSE(c.check.failures().empty());
  EXPECT_NE(c.check.failures()[0].find("Emergency"), std::string::npos);
}

TEST(PerceptionFault, ACarThatDoesNotResumeFails) {
  Car c{PerceptionLossCheck({false, 1, 2.5})};
  c.resume_lag = 100;  // the supervisor never goes back to nominal
  c.go();
  ASSERT_FALSE(c.check.failures().empty());
  EXPECT_NE(c.check.failures()[0].find("isn't driving again"), std::string::npos) << c.check.failures()[0];
}
