// The injected faults (ksu_daq/sim/dv_fault.hpp): the names, what each does to the stub
// hardware, and the check's timeline: the reason, the time to Emergency and the EBS's brakes
// (DT.3.2).
#include "ksu_daq/sim/dv_fault.hpp"

#include <gtest/gtest.h>

using namespace ksu_daq::sim::dv;
using Tick = FaultCheck::Tick;
using ksu_daq::sim::DvStatus;

namespace {

Tick tick(double t, DvStatus status, uint8_t reason = 0, bool closed = true, bool ebs = false,
          bool brakes = false) {
  return {t, status, reason, closed, ebs, brakes};
}

// Driving from 0, the fault in at 1 s (0.5 s into Driving), the circuit opening at open, the
// VCU's Emergency at emergency with reason, and the brakes at brakes
struct Timeline {
  FaultCheck check;
  double open, emergency, brakes;
  uint8_t reason;

  void go(double end = 3) {
    for (double t = 0; t < end && !check.done(); t += 0.001) {
      const auto status = t < emergency ? DvStatus::kDriving : DvStatus::kEmergency;
      const Tick k = tick(t, status, t < emergency ? 0 : reason, t < open, false, t >= brakes);
      if (check.inject_now(k)) {
        EXPECT_NEAR(t, 0.5, 0.002);
      }
      check.step(k);
    }
  }
};

}  // namespace

TEST(DvFault, NamesAndTimes) {
  const auto s = parse_fault("dsb-fault@3.5");
  ASSERT_TRUE(s);
  EXPECT_EQ(s->kind, FaultKind::kDsbFault);
  EXPECT_DOUBLE_EQ(s->at_s, 3.5);
  EXPECT_DOUBLE_EQ(parse_fault("stack-silent")->at_s, 2);
  EXPECT_EQ(parse_fault("brake-released")->kind, FaultKind::kBrakeReleased);
  EXPECT_FALSE(parse_fault("dsb"));
  EXPECT_FALSE(parse_fault("dsb-fault@"));
  EXPECT_FALSE(parse_fault("dsb-fault@-1"));
  EXPECT_FALSE(parse_fault("dsb-fault@2s"));
}

TEST(DvFault, EachFaultHasItsOwnReasonAndARule) {
  uint8_t seen = 0;
  for (uint8_t k = 0; k <= uint8_t(FaultKind::kEbsTriggered); ++k) {
    const auto& i = info(FaultKind(k));
    EXPECT_EQ(parse_fault(i.name)->kind, FaultKind(k));
    EXPECT_FALSE(i.rule.empty());
    seen |= uint8_t(1 << (i.reason - 1));  // vcu_dv_reason 1..8
  }
  EXPECT_EQ(seen, 0xFF);
}

TEST(DvFault, InjectingBreaksTheStubHardware) {
  DvHardware hw;
  EXPECT_TRUE(inject(FaultKind::kDsbFault, hw, 0));
  EXPECT_TRUE(hw.faults.dsb_fault);
  EXPECT_TRUE(inject(FaultKind::kSteeringFault, hw, 0));
  EXPECT_TRUE(hw.faults.steering_stuck);
  EXPECT_TRUE(inject(FaultKind::kEbsTriggered, hw, 0));
  EXPECT_TRUE(hw.faults.ebs_power_loss);
  EXPECT_TRUE(inject(FaultKind::kBrakeReleased, hw, 0));
  EXPECT_TRUE(hw.faults.brake_released);
  EXPECT_TRUE(inject(FaultKind::kRemoteStop, hw, 0));
  EXPECT_TRUE(hw.stopped());
  hw.set_dsms(true);
  EXPECT_TRUE(inject(FaultKind::kDsmsOff, hw, 0));
  EXPECT_FALSE(hw.dsms());
  hw.select(Mission::kSkidpad);
  EXPECT_TRUE(inject(FaultKind::kMissionChanged, hw, 0));
  EXPECT_NE(hw.mission(), Mission::kSkidpad);
  EXPECT_FALSE(inject(FaultKind::kStackSilent, hw, 0)) << "no stack to silence";
}

TEST(DvFault, BrakeReleasedLosesThePressureButNotTheMonitoring) {
  DvHardware hw;
  hw.select(Mission::kAcceleration);
  hw.set_dsms(true);
  VcuCommands vcu;
  vcu.actuators_fresh = true;
  vcu.brake_target_bar = 20;
  for (int i = 0; i < 1000; ++i) hw.step(0.001, vcu);
  EXPECT_TRUE(hw.brakes_engaged());
  inject(FaultKind::kBrakeReleased, hw, 0);
  for (int i = 0; i < 500; ++i) hw.step(0.001, vcu);
  EXPECT_FALSE(hw.brakes_engaged());
  EXPECT_TRUE(hw.vcu_inputs()[1] & 2) << "the DSB still says it's good";
}

TEST(DvFault, AFaultInTimeWithTheRightReasonPasses) {
  Timeline r{FaultCheck({FaultKind::kDsmsOff, 0.5}), 0.52, 0.53, 0.55, 5};
  // The check waits for Driving: it's Driving from the start here, so 0.5 s in is 0.5 s
  r.go();
  EXPECT_TRUE(r.check.passed()) << (r.check.failures().empty() ? "" : r.check.failures()[0]);
  EXPECT_NEAR(*r.check.to_emergency_s(), 0.03, 0.002);
  EXPECT_NEAR(*r.check.to_brakes_s(), 0.03, 0.002);
}

TEST(DvFault, TheWrongReasonFails) {
  Timeline r{FaultCheck({FaultKind::kDsmsOff, 0.5}), 0.52, 0.53, 0.55, 6};
  r.go();
  ASSERT_EQ(r.check.failures().size(), 1u);
  EXPECT_NE(r.check.failures()[0].find("reason 6, not 5"), std::string::npos);
}

TEST(DvFault, SlowToEmergencyFails) {
  Timeline r{FaultCheck({FaultKind::kDsmsOff, 0.5}), 0.52, 0.9, 0.55, 5};
  r.go();
  EXPECT_FALSE(r.check.passed());
}

TEST(DvFault, BrakesLateFailDT32) {
  Timeline r{FaultCheck({FaultKind::kDsmsOff, 0.5}), 0.52, 0.53, 0.8, 5};
  r.go();
  ASSERT_EQ(r.check.failures().size(), 1u);
  EXPECT_NE(r.check.failures()[0].find("DT.3.2"), std::string::npos);
}

TEST(DvFault, NoEmergencyFails) {
  FaultCheck c({FaultKind::kDsmsOff, 0.5});
  for (double t = 0; t < 3 && !c.done(); t += 0.001) {
    const Tick k = tick(t, DvStatus::kDriving);
    c.inject_now(k);
    c.step(k);
  }
  EXPECT_TRUE(c.done());
  EXPECT_FALSE(c.passed());
}

TEST(DvFault, EmergencyBeforeTheFaultFailsAndNeverDrivingFails) {
  FaultCheck early({FaultKind::kDsmsOff, 0.5});
  early.inject_now(tick(1, DvStatus::kEmergency));
  EXPECT_TRUE(early.done());
  EXPECT_FALSE(early.passed());

  FaultCheck never({FaultKind::kDsmsOff, 0.5});
  EXPECT_FALSE(never.inject_now(tick(31, DvStatus::kReady)));
  EXPECT_FALSE(never.passed());
  EXPECT_TRUE(never.done());
}

TEST(DvFault, BrakeReleasedGoesInWhileReady) {
  FaultCheck c({FaultKind::kBrakeReleased, 1});
  EXPECT_FALSE(c.inject_now(tick(5, DvStatus::kDriving)));
  EXPECT_FALSE(c.inject_now(tick(6, DvStatus::kReady)));
  EXPECT_TRUE(c.inject_now(tick(7, DvStatus::kReady)));
  EXPECT_FALSE(c.inject_now(tick(8, DvStatus::kReady))) << "once";
}
