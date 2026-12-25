// The Cascadia CM model against the CM Software Users Manual, doc 0A-0163-04
// (https://www.cascadiamotion.com/_files/ugd/b5e2cb_e731a297509a4b2786cea7ef36199b7f.pdf).
// Section numbers in the comments are the manual's.
#include "ksu_daq/models/cascadia_cm.hpp"

#include <gtest/gtest.h>

using namespace ksu_daq::models;

namespace {

struct Rig {
  CascadiaCm cm;
  double bus = 450;
  bool counting = false;  // number the commands 0..15 as a VCU using the rolling counter does
  uint8_t ctr = 0;
  explicit Rig(CascadiaCmParams p = {}) : cm(p) {}
  const CmOutputs& tick(const CmCommand* c = nullptr, bool clear = false, double dt = 0.01) {
    CmInputs in;
    CmCommand numbered;
    if (c) {
      numbered = *c;
      if (counting) numbered.counter = ctr++ & 15;
      in.command = &numbered;
    }
    in.dc_bus_v = bus;
    in.clear_faults = clear;
    return cm.step(dt, in);
  }
  // Send the command every 10 ms for s seconds
  const CmOutputs& run(const CmCommand& c, double s) {
    for (double t = 0; t < s; t += 0.01) tick(&c);
    return cm.out();
  }
  // To the ready state, with the lockout cleared
  void ready() {
    run(CmCommand{}, 0.5);
    ASSERT_EQ(cm.out().vsm_state, CmVsm::Ready);
    ASSERT_FALSE(cm.out().enable_lockout);
  }
};

CmCommand cmd(double nm, bool enable, bool dir = false, uint8_t counter = 0) {
  CmCommand c;
  c.torque_nm = nm;
  c.enable = enable;
  c.direction = dir;
  c.counter = counter;
  return c;
}

}  // namespace

// Table 5 and 5.2: start, the pre-charge states, wait, ready
TEST(CascadiaCm, VsmWalksToReadyOnceHvIsUp) {
  Rig r;
  r.bus = 0;
  for (int i = 0; i < 50; i++) r.tick();
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Start);
  r.bus = 450;
  CmVsm last = CmVsm::Start;
  int steps = 0;
  while (r.cm.out().vsm_state != CmVsm::Ready && steps++ < 1000) {
    r.tick();
    EXPECT_LE(static_cast<int>(r.cm.out().vsm_state), static_cast<int>(last) + 1);  // one at a time
    last = r.cm.out().vsm_state;
  }
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Ready);
  EXPECT_EQ(r.cm.out().inverter_state, 1);
}

// 8.7.1 Inverter Enable Lockout: a Disable command must be seen before an Enable is accepted
TEST(CascadiaCm, EnableLockoutAfterPowerUp) {
  Rig r;
  EXPECT_TRUE(r.tick().enable_lockout);
  const CmCommand on = cmd(50, true);
  r.run(on, 0.5);  // ready by now, but never saw a disable
  EXPECT_TRUE(r.cm.out().enable_lockout);
  EXPECT_FALSE(r.cm.out().enable_state);
  EXPECT_EQ(r.cm.out().torque_nm, 0);
  const CmCommand off = cmd(0, false);
  r.tick(&off);
  EXPECT_FALSE(r.cm.out().enable_lockout);
  r.run(on, 0.05);
  EXPECT_TRUE(r.cm.out().enable_state);
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Running);
  EXPECT_EQ(r.cm.out().torque_nm, 50);
}

// An Enable before the VSM is ready (5.5: ready is where the enable is taken) does nothing
TEST(CascadiaCm, EnableBeforeReadyIgnored) {
  Rig r;
  const CmCommand off = cmd(0, false), on = cmd(20, true);
  r.tick(&off);
  r.tick(&on);
  EXPECT_FALSE(r.cm.out().enable_state);
  EXPECT_EQ(r.cm.out().torque_nm, 0);
}

// 8.7.1 Sudden Reversal of the Direction Command: disabled without a fault, lockout set again
TEST(CascadiaCm, DirectionChangeDisablesSilently) {
  Rig r;
  r.ready();
  r.run(cmd(80, true), 0.05);
  ASSERT_TRUE(r.cm.out().enable_state);
  const CmCommand rev = cmd(80, true, true);
  r.tick(&rev);
  EXPECT_FALSE(r.cm.out().enable_state);
  EXPECT_TRUE(r.cm.out().enable_lockout);
  EXPECT_FALSE(r.cm.out().faulted());
  EXPECT_EQ(r.cm.out().torque_nm, 0);
  r.run(rev, 0.1);
  EXPECT_FALSE(r.cm.out().enable_state);  // still locked out
  const CmCommand off = cmd(0, false, true);
  r.tick(&off);
  r.run(rev, 0.05);
  EXPECT_TRUE(r.cm.out().enable_state);
  EXPECT_EQ(r.cm.out().torque_nm, 80);
}

// 8.7.1 and Appendix D.2: CAN Command Message Lost, run fault 0x00000800, after
// CAN_Timeout_(/3ms)_EEPROM (default 333 counts = 999 ms) with CAN_Command_Message_Active = 1
TEST(CascadiaCm, CommandTimeoutFaults) {
  Rig r;
  r.ready();
  r.run(cmd(80, true), 0.05);
  ASSERT_EQ(r.cm.out().torque_nm, 80);
  for (int i = 0; i < 95; i++) r.tick();  // 0.95 s of silence
  EXPECT_FALSE(r.cm.out().faulted());
  for (int i = 0; i < 10; i++) r.tick();
  EXPECT_EQ(r.cm.out().run_fault_lo, 0x800);
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Fault);
  EXPECT_EQ(r.cm.out().torque_nm, 0);
  EXPECT_FALSE(r.cm.out().enable_state);
}

// "The timeout is only active if the CAN Command Message Active is set to 1" (Table 45)
TEST(CascadiaCm, TimeoutOnlyWhenMessageActive) {
  CascadiaCmParams p;
  p.command_message_active = false;
  Rig r(p);
  r.ready();
  for (int i = 0; i < 300; i++) r.tick();
  EXPECT_FALSE(r.cm.out().faulted());
}

// No command yet since power-up: nothing to lose
TEST(CascadiaCm, NoTimeoutBeforeFirstCommand) {
  Rig r;
  for (int i = 0; i < 300; i++) r.tick();
  EXPECT_FALSE(r.cm.out().faulted());
}

// 5.6.2 Clear Faults Command (parameter 20, write 0). The manual puts no condition on the
// inverter being disabled (it tells the sender to disable first), so it clears regardless.
TEST(CascadiaCm, FaultClearRestartsTheVsm) {
  Rig r;
  r.ready();
  for (int i = 0; i < 120; i++) r.tick();
  ASSERT_EQ(r.cm.out().run_fault_lo, 0x800);
  r.tick(nullptr, true);
  EXPECT_FALSE(r.cm.out().faulted());
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Start);
  r.run(cmd(0, false), 0.5);
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Ready);
  // Silent again after the clear, with nothing commanded since: nothing to lose
  Rig q;
  q.ready();
  for (int i = 0; i < 120; i++) q.tick();
  q.tick(nullptr, true);
  for (int i = 0; i < 200; i++) q.tick();
  EXPECT_FALSE(q.cm.out().faulted());
}

// A VCU that stalled past the timeout, then restarts: it sends Clear Faults, then disable, then
// enable. The plant does exactly this with the VCU's M193 and M192.
TEST(CascadiaCm, VcuRestartAfterCommandLostRecovers) {
  Rig r;
  r.ready();
  r.run(cmd(100, true), 0.5);
  ASSERT_EQ(r.cm.out().vsm_state, CmVsm::Running);
  for (int i = 0; i < 120; i++) r.tick();  // the VCU is silent for 1.2 s
  ASSERT_EQ(r.cm.out().run_fault_lo, 0x800);
  ASSERT_EQ(r.cm.out().torque_nm, 0);
  r.tick(nullptr, true);  // Clear Faults
  r.run(cmd(0, false), 0.5);  // the VCU commands disabled again: lockout off
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Ready);
  EXPECT_FALSE(r.cm.out().enable_lockout);
  r.run(cmd(100, true), 0.1);
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Running);
  EXPECT_NEAR(r.cm.out().torque_nm, 100, 1e-9);
}

// Appendix D.2: Hardware Gate/Desaturation (0x00000100) can't be cleared with the Clear
// Faults command (power cycle only)
TEST(CascadiaCm, GateFaultSurvivesClear) {
  Rig r;
  r.ready();
  r.cm.inject_gate_fault();
  EXPECT_EQ(r.cm.out().run_fault_lo & 0x100, 0x100);
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Fault);
  r.tick(nullptr, true);
  EXPECT_EQ(r.cm.out().run_fault_lo & 0x100, 0x100);
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Fault);
  EXPECT_EQ(r.cm.out().torque_nm, 0);
}

// 8.12 Rolling Counter: the first message sets the expected value (received + 1); each wrong
// one adds CAN_Debounce_Up_Count (5), each correct one subtracts the down count; reaching
// CAN_Debounce_Counter_Max (20) is the CAN Command Message Lost fault, bit 11 of Run Faults
TEST(CascadiaCm, RollingCounterDebounce) {
  CascadiaCmParams p;
  p.debounce_max = 20;
  Rig r(p);
  r.counting = true;
  r.ready();
  r.run(cmd(10, true), 0.5);  // counting: fine
  EXPECT_FALSE(r.cm.out().faulted());
  r.counting = false;
  // A stuck counter is wrong every time: +5 each, the 4th reaches 20
  const CmCommand stuck = cmd(10, true, false, 7);
  r.tick(&stuck);
  r.tick(&stuck);
  r.tick(&stuck);
  EXPECT_FALSE(r.cm.out().faulted());
  r.tick(&stuck);
  EXPECT_EQ(r.cm.out().run_fault_lo, 0x800);
  EXPECT_EQ(r.cm.out().torque_nm, 0);
}

// A correct counter pays the debounce back down, so rare errors don't accumulate
TEST(CascadiaCm, RollingCounterRecovers) {
  CascadiaCmParams p;
  p.debounce_max = 20;
  Rig r(p);
  r.counting = true;
  r.ready();
  const CmCommand c = cmd(10, true);
  for (int rep = 0; rep < 20; rep++) {
    r.ctr += 3;  // a skipped count: one error, +5
    r.tick(&c);
    for (int i = 0; i < 5; i++) r.tick(&c);  // five correct: -5
  }
  EXPECT_FALSE(r.cm.out().faulted());
}

// 8.12: Max = 0 disables the rolling counter. The car's VCU never sets the counter, so its
// inverter must have it off.
TEST(CascadiaCm, RollingCounterOffWhenMaxIsZero) {
  Rig r;
  r.ready();
  r.run(cmd(10, true), 1.0);
  EXPECT_FALSE(r.cm.out().faulted());
}

// 8.12: clearing faults resets the rolling counter and the debounce counter
TEST(CascadiaCm, FaultClearResetsDebounce) {
  CascadiaCmParams p;
  p.debounce_max = 20;
  Rig r(p);
  r.counting = true;
  r.ready();
  r.counting = false;
  const CmCommand stuck = cmd(10, true, false, 7);
  for (int i = 0; i < 5; i++) r.tick(&stuck);
  ASSERT_TRUE(r.cm.out().faulted());
  r.tick(nullptr, true);
  ASSERT_FALSE(r.cm.out().faulted());
  // From zero again: the first message sets the expectation, 3 wrong ones are 15
  for (int i = 0; i < 4; i++) r.tick(&stuck);
  EXPECT_FALSE(r.cm.out().faulted());
  r.tick(&stuck);
  EXPECT_TRUE(r.cm.out().faulted());
}

// Table 45: the torque limit is an EEPROM parameter (Motor_Torque_Limit_EEPROM), which
// VCU_INV_Torque_Limit_Command (M192) can lower; Iq = T / (1.5 p psi) (protocols/DESIGN.md)
TEST(CascadiaCm, TorqueLimitAndCurrent) {
  Rig r;
  r.ready();
  CmCommand c = cmd(300, true);
  r.run(c, 0.05);
  EXPECT_EQ(r.cm.out().torque_nm, 240);  // the default limit: the datasheet peak, the VCU's MAX_TORQUE_LIMIT_NM
  c.torque_limit_nm = 100;
  r.run(c, 0.02);
  EXPECT_EQ(r.cm.out().torque_nm, 100);
  c.torque_nm = -150;
  r.run(c, 0.02);
  EXPECT_EQ(r.cm.out().torque_nm, -100);
  c.torque_nm = 51;
  r.run(c, 0.02);
  EXPECT_NEAR(r.cm.out().iq_a, 51 / (1.5 * 10 * 0.051), 1e-9);
  EXPECT_NEAR(r.cm.out().torque_nm / r.cm.out().iq_a, 15 * 0.051, 1e-9);  // feedback / Iq = 15 psi_fw
}

// Above the EMRAX's old 230: the KS6e dyno log has feedback 244 at 239.9 commanded, so 240 passes
// through, with the Iq the firmware's psi gives (linear: the 2024 log's feedback is 0.7654 x Iq
// to four places). The EEPROM limit is a parameter; the Iq cap clamps beyond it.
TEST(CascadiaCm, TorqueAboveTheEmraxPeak) {
  Rig r;
  r.ready();
  r.run(cmd(239.9, true), 0.05);
  EXPECT_DOUBLE_EQ(r.cm.out().torque_nm, 239.9);
  EXPECT_NEAR(r.cm.out().iq_a, 239.9 / 0.765, 1e-9);
  EXPECT_GT(r.cm.out().iq_a, 230 / 0.765);  // more current than the old peak

  CascadiaCmParams p;
  p.default_torque_limit_nm = 230;  // a car whose EEPROM is at the old peak
  Rig r230(p);
  r230.ready();
  r230.run(cmd(239.9, true), 0.05);
  EXPECT_EQ(r230.cm.out().torque_nm, 230);

  p.default_torque_limit_nm = 400;  // the limit raised past what the current cap gives
  Rig big(p);
  big.ready();
  big.run(cmd(300, true), 0.05);
  EXPECT_NEAR(big.cm.out().iq_a, p.iq_limit_a, 1e-9);
  EXPECT_NEAR(big.cm.out().torque_nm, p.iq_limit_a * 0.765, 1e-9);
}

// The above-peak time cap (an ESTIMATE, no thermal data): 5 s over 230, then held to 230 until
// the budget has refilled to half. The KS6e log's longest stretch over 230 is 3.46 s, so it passes.
TEST(CascadiaCm, AbovePeakTimeCap) {
  Rig r;
  r.ready();
  r.run(cmd(240, true), 3.5);
  EXPECT_EQ(r.cm.out().torque_nm, 240);  // the log's longest stretch is let through
  r.run(cmd(240, true), 2.0);
  EXPECT_EQ(r.cm.out().torque_nm, 230);  // budget spent: held to the hold torque
  r.run(cmd(200, true), 5.0);            // refills 1 s of 5: under half
  r.run(cmd(240, true), 0.05);
  EXPECT_EQ(r.cm.out().torque_nm, 230);
  r.run(cmd(200, true), 10.0);           // past half
  r.run(cmd(240, true), 0.05);
  EXPECT_EQ(r.cm.out().torque_nm, 240);

  CascadiaCmParams p;
  p.peak_budget_s = -1;  // off
  Rig off(p);
  off.ready();
  off.run(cmd(240, true), 20.0);
  EXPECT_EQ(off.cm.out().torque_nm, 240);
}

// Losing HV while running: back to the start state, nothing delivered
TEST(CascadiaCm, HvLossStopsTorque) {
  Rig r;
  r.ready();
  r.run(cmd(80, true), 0.05);
  r.bus = 0;
  r.run(cmd(80, true), 0.02);
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Start);
  EXPECT_EQ(r.cm.out().torque_nm, 0);
  EXPECT_FALSE(r.cm.out().enable_state);
}
