// The ACU model against the rules it follows (Formula SAE Rules 2027 v1.0 as
// firmware/vcu/docs/requirements.md cites them: EV.8 the shutdown circuit, EV.10.4.2 TS active;
// the precharge 90% and discharge 60 V in 5 s rules, whose numbers aren't in the repo) and
// what the VCU needs of it.
#include "ksu_daq/models/acu.hpp"

#include <gtest/gtest.h>

#include <cmath>

using namespace ksu_daq::models;

namespace {

struct Rig {
  Acu acu;
  AcuInputs in;
  explicit Rig(AcuParams p = {}) : acu(p) { in.pack_v = 450; }
  const AcuOutputs& run(double s, double dt = 0.001) {
    for (double t = 0; t < s; t += dt) acu.step(dt, in);
    return acu.out();
  }
  // The reset pressed for one step, then released
  void press_reset() {
    in.reset = true;
    acu.step(0.001, in);
    in.reset = false;
    acu.step(0.001, in);
  }
};

}  // namespace

TEST(Acu, StartsInStandbyWithTheCircuitClosed) {
  Rig r;
  const auto& o = r.run(0.1);
  EXPECT_EQ(o.precharge_state, AcuPrecharge::Standby);
  EXPECT_TRUE(o.imd_relay_closed);
  EXPECT_TRUE(o.bms_relay_closed);
  EXPECT_FALSE(o.ts_active);
  EXPECT_EQ(o.dc_bus_v, 0);
}

// Precharge: the AIRs close only once the bus is at 90% of the accumulator voltage or more
TEST(Acu, AirPositiveClosesOnlyAfterNinetyPercent) {
  Rig r;
  r.in.ts_request = true;
  bool closed = false;
  for (double t = 0; t < 3 && !closed; t += 0.001) {
    const auto& o = r.acu.step(0.001, r.in);
    if (o.air_pos) {
      closed = true;
      EXPECT_GE(o.dc_bus_v, 0.9 * r.in.pack_v);
    } else {
      EXPECT_TRUE(o.air_neg);  // precharging: AIR- and the precharge relay, never AIR+ alone
      EXPECT_TRUE(o.precharge_relay);
      EXPECT_EQ(o.precharge_state, AcuPrecharge::Precharging);
    }
  }
  EXPECT_TRUE(closed);
}

TEST(Acu, PrechargeFollowsTheRcCurve) {
  AcuParams p;
  p.precharge_tau_s = 0.5;
  p.precharge_fraction = 0.99;  // so that it hasn't finished at 1 tau
  Rig r(p);
  r.in.ts_request = true;
  r.run(0.5);  // one tau: 1 - 1/e of 450 V
  EXPECT_NEAR(r.acu.out().dc_bus_v, 450 * (1 - std::exp(-1.0)), 1.0);
}

TEST(Acu, TsActiveWhenBothAirsClosedAndPrechargeRelayOpen) {
  Rig r;
  r.in.ts_request = true;
  const auto& o = r.run(3.0);
  EXPECT_EQ(o.precharge_state, AcuPrecharge::Online);  // 0x69 precharge_state 2
  EXPECT_TRUE(o.air_neg);
  EXPECT_TRUE(o.air_pos);
  EXPECT_FALSE(o.precharge_relay);
  EXPECT_TRUE(o.ts_active);  // EV.10.4.2
  EXPECT_DOUBLE_EQ(o.dc_bus_v, 450);
}

TEST(Acu, TsOffOpensTheAirsAndTheBusBleeds) {
  Rig r;
  r.in.ts_request = true;
  r.run(3.0);
  r.in.ts_request = false;
  const auto& o = r.run(0.01);
  EXPECT_EQ(o.precharge_state, AcuPrecharge::Standby);
  EXPECT_FALSE(o.air_pos);
  EXPECT_FALSE(o.ts_active);
  EXPECT_GT(o.dc_bus_v, 400);  // still charged a moment later
}

// Discharge: under 60 V within 5 s of the shutdown circuit opening, from the highest pack
// voltage (the 600 V limit, EV.3.3.2 in requirements.md)
TEST(Acu, DischargesUnderSixtyVoltsInFiveSeconds) {
  Rig r;
  r.in.pack_v = 600;
  r.in.ts_request = true;
  r.run(3.0);
  ASSERT_TRUE(r.acu.out().ts_active);
  r.in.bms_ok = false;  // the shutdown circuit opens
  r.run(5.0);
  EXPECT_FALSE(r.acu.out().ts_active);
  EXPECT_LT(r.acu.out().dc_bus_v, 60);
}

// EV.8: an AMS fault opens the shutdown circuit, latched; a manual reset closes it
TEST(Acu, AmsFaultOpensTheCircuitAndLatches) {
  Rig r;
  r.in.ts_request = true;
  r.run(3.0);
  r.in.bms_ok = false;
  const auto& o = r.run(0.01);
  EXPECT_FALSE(o.bms_relay_closed);
  EXPECT_FALSE(o.sdc_closed);
  EXPECT_FALSE(o.ts_active);
  EXPECT_EQ(o.precharge_state, AcuPrecharge::Standby);
  // The fault clears by itself: the latch holds, and TS can't be started again
  r.in.bms_ok = true;
  EXPECT_FALSE(r.run(3.0).bms_relay_closed);
  EXPECT_FALSE(r.acu.out().ts_active);
  // Only the reset closes it, and then the switch (still on) precharges again
  r.press_reset();
  EXPECT_TRUE(r.acu.out().bms_relay_closed);
  EXPECT_TRUE(r.run(3.0).ts_active);
}

TEST(Acu, ImdFaultOpensTheCircuitAndLatches) {
  Rig r;
  r.in.imd_ok = false;
  auto o = r.run(0.01);
  EXPECT_FALSE(o.imd_relay_closed);
  EXPECT_FALSE(o.imd_gpio_ok);
  EXPECT_EQ(o.imd_pwm_hz, 0);
  r.in.imd_ok = true;
  EXPECT_FALSE(r.run(1.0).imd_relay_closed);
  r.press_reset();
  EXPECT_TRUE(r.acu.out().imd_relay_closed);
  EXPECT_EQ(r.acu.out().imd_pwm_hz, 10);
  EXPECT_EQ(r.acu.out().imd_pwm_duty, 5);
}

TEST(Acu, ResetDoesNothingWhileTheFaultIsStillThere) {
  Rig r;
  r.in.imd_ok = false;
  r.run(0.01);
  r.press_reset();
  EXPECT_FALSE(r.acu.out().imd_relay_closed);
}

// EV.8: the BSPD and the driverless emergency stop are in series, and neither latches in the ACU
TEST(Acu, BspdAndEmergencyStopOpenTheCircuitUnlatched) {
  for (bool bspd : {true, false}) {
    Rig r;
    r.in.ts_request = true;
    r.run(3.0);
    ASSERT_TRUE(r.acu.out().ts_active);
    (bspd ? r.in.bspd_ok : r.in.dv_ok) = false;
    EXPECT_FALSE(r.run(0.01).sdc_closed);
    EXPECT_FALSE(r.acu.out().ts_active);
    EXPECT_TRUE(r.acu.out().bms_relay_closed);  // the VCU's relays untouched
    (bspd ? r.in.bspd_ok : r.in.dv_ok) = true;
    EXPECT_TRUE(r.run(3.0).ts_active);  // the switch is still on
  }
}

TEST(Acu, FaultDuringPrechargeAbortsIt) {
  Rig r;
  r.in.ts_request = true;
  r.run(0.2);
  ASSERT_EQ(r.acu.out().precharge_state, AcuPrecharge::Precharging);
  r.in.imd_ok = false;
  const auto& o = r.run(0.01);
  EXPECT_EQ(o.precharge_state, AcuPrecharge::Standby);
  EXPECT_FALSE(o.air_neg);
  EXPECT_FALSE(o.precharge_relay);
}

TEST(Acu, PrechargeTimeoutIsAnErrorUntilTsIsSwitchedOff) {
  AcuParams p;
  p.precharge_tau_s = 100;  // never gets there
  Rig r(p);
  r.in.ts_request = true;
  const auto& o = r.run(p.precharge_timeout_s + 0.1);
  EXPECT_EQ(o.precharge_state, AcuPrecharge::Error);  // 0x69 precharge_state 3
  EXPECT_EQ(o.error, AcuError::Timeout);
  EXPECT_FALSE(o.air_neg);
  EXPECT_FALSE(o.precharge_relay);
  EXPECT_FALSE(o.ts_active);
  r.run(1.0);  // stays while the switch is on
  EXPECT_EQ(r.acu.out().precharge_state, AcuPrecharge::Error);
  r.in.ts_request = false;
  r.run(0.01);
  EXPECT_EQ(r.acu.out().precharge_state, AcuPrecharge::Standby);
  EXPECT_EQ(r.acu.out().error, AcuError::None);
}

TEST(Acu, NoPrechargeWithoutPackVoltage) {
  Rig r;
  r.in.pack_v = 0;
  r.in.ts_request = true;
  const auto& o = r.run(0.1);
  EXPECT_EQ(o.precharge_state, AcuPrecharge::Error);
  EXPECT_EQ(o.error, AcuError::NoPackVoltage);
  EXPECT_FALSE(o.air_neg);
}

TEST(Acu, NoPrechargeWithTheCircuitOpen) {
  Rig r;
  r.in.dv_ok = false;
  r.in.ts_request = true;
  const auto& o = r.run(1.0);
  EXPECT_EQ(o.precharge_state, AcuPrecharge::Standby);
  EXPECT_FALSE(o.air_neg);
}
