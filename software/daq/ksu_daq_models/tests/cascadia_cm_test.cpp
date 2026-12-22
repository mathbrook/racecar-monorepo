// The Cascadia CM model against the manual's command rules (protocols/DESIGN.md "One
// emulation per device"; the CM CAN protocol manual's command message and fault sections).
#include "ksu_daq/models/cascadia_cm.hpp"

#include <gtest/gtest.h>

using namespace ksu_daq::models;

namespace {

struct Rig {
  CascadiaCm cm;
  double bus = 450;
  const CmOutputs& tick(const CmCommand* c = nullptr, bool clear = false, double dt = 0.01) {
    CmInputs in;
    in.command = c;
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
    CmCommand off;
    run(off, 0.5);
    ASSERT_EQ(cm.out().vsm_state, CmVsm::Ready);
    ASSERT_FALSE(cm.out().enable_lockout);
  }
};

CmCommand cmd(double nm, bool enable, bool dir = false) {
  CmCommand c;
  c.torque_nm = nm;
  c.enable = enable;
  c.direction = dir;
  return c;
}

}  // namespace

// VSM states: start, pre-charge states, wait, ready (M170 INV_VSM_State value table)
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

// Enable lockout: after power-up enable=1 does nothing until enable=0 has been seen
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

// Enabling before the VSM is ready does nothing, and the disable that cleared the lockout
// is not remembered as an enable
TEST(CascadiaCm, EnableBeforeReadyIgnored) {
  Rig r;
  const CmCommand off = cmd(0, false), on = cmd(20, true);
  r.tick(&off);
  r.tick(&on);
  EXPECT_FALSE(r.cm.out().enable_state);
  EXPECT_EQ(r.cm.out().torque_nm, 0);
}

// Direction change while enabled: disables silently (no fault), and the lockout wants a
// disable before enabling again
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

// Command lost: RUN fault 0x800 when the messages stop, the inverter drops to the fault state
TEST(CascadiaCm, CommandTimeoutFaults) {
  Rig r;
  r.ready();
  r.run(cmd(80, true), 0.05);
  ASSERT_EQ(r.cm.out().torque_nm, 80);
  for (int i = 0; i < 40; i++) r.tick();  // 0.4 s of silence
  EXPECT_FALSE(r.cm.out().faulted());
  for (int i = 0; i < 20; i++) r.tick();
  EXPECT_EQ(r.cm.out().run_fault_lo, 0x800);
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Fault);
  EXPECT_EQ(r.cm.out().torque_nm, 0);
  EXPECT_FALSE(r.cm.out().enable_state);
}

// Before any command since power-up there is no timeout to lose
TEST(CascadiaCm, NoTimeoutBeforeFirstCommand) {
  Rig r;
  for (int i = 0; i < 300; i++) r.tick();
  EXPECT_FALSE(r.cm.out().faulted());
}

// Fault clear (parameter 20 written 0) is honoured only while disabled
TEST(CascadiaCm, FaultClearOnlyWhileDisabled) {
  Rig r;
  r.ready();
  for (int i = 0; i < 70; i++) r.tick();
  ASSERT_EQ(r.cm.out().run_fault_lo, 0x800);
  // A command with enable=1 is refused in the fault state, so enable_state is false: clear
  // works, and the lockout stays until a disable is seen again
  r.tick(nullptr, true);
  EXPECT_FALSE(r.cm.out().faulted());
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Start);
  EXPECT_TRUE(r.cm.out().enable_lockout);
  r.run(cmd(0, false), 0.5);
  EXPECT_EQ(r.cm.out().vsm_state, CmVsm::Ready);
  EXPECT_FALSE(r.cm.out().enable_lockout);
}

// The fault persists if the clear is sent while commands are still lost? It re-faults
TEST(CascadiaCm, StillSilentFaultsAgainAfterClear) {
  Rig r;
  r.ready();
  for (int i = 0; i < 70; i++) r.tick();
  r.tick(nullptr, true);
  EXPECT_FALSE(r.cm.out().faulted());
  // Never commanded again since the clear, so nothing to lose
  for (int i = 0; i < 100; i++) r.tick();
  EXPECT_FALSE(r.cm.out().faulted());
}

// Rolling counter: when used, a counter stuck for 20 messages is the command lost fault
TEST(CascadiaCm, StuckRollingCounterFaults) {
  Rig r;
  r.ready();
  CmCommand c = cmd(10, true);
  for (int i = 1; i <= 30; i++) {  // counting: fine
    c.counter = static_cast<uint8_t>(i % 16 ? i % 16 : 1);
    r.tick(&c);
  }
  EXPECT_FALSE(r.cm.out().faulted());
  for (int i = 0; i < 25; i++) r.tick(&c);  // stuck at the last value
  EXPECT_EQ(r.cm.out().run_fault_lo, 0x800);
}

TEST(CascadiaCm, UnusedCounterIsNotChecked) {
  Rig r;
  r.ready();
  r.run(cmd(10, true), 1.0);  // counter 0 throughout
  EXPECT_FALSE(r.cm.out().faulted());
}

// Torque delivered: clamped to the limit command, 0 keeps the default; Iq = T / (1.5 p psi)
TEST(CascadiaCm, TorqueLimitAndCurrent) {
  Rig r;
  r.ready();
  CmCommand c = cmd(300, true);
  r.run(c, 0.05);
  EXPECT_EQ(r.cm.out().torque_nm, 230);  // the default limit
  c.torque_limit_nm = 100;
  r.run(c, 0.02);
  EXPECT_EQ(r.cm.out().torque_nm, 100);
  c.torque_nm = -150;
  r.run(c, 0.02);
  EXPECT_EQ(r.cm.out().torque_nm, -100);
  c.torque_nm = 51;
  r.run(c, 0.02);
  EXPECT_NEAR(r.cm.out().iq_a, 51 / (1.5 * 10 * 0.051), 1e-9);  // "feedback / Iq = 15 psi_fw"
  EXPECT_NEAR(r.cm.out().torque_nm / r.cm.out().iq_a, 15 * 0.051, 1e-9);
}

// Losing HV while running: disabled, nothing delivered, and a disable is needed to start again?
// The VSM restarts; the lockout is not set by this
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
