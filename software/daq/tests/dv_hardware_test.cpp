// The Driverless System's stub hardware (ksu_daq/sim/dv_hardware.hpp): the DSB and the EBS's
// startup check, the EBS braking when the shutdown circuit opens, the remote stop, the
// steering's slew and lock, the faults, and SIM_DV_INPUTS's layout (firmware/vcu
// lib/vcu_sim/sim_inputs.hpp).
#include "ksu_daq/sim/dv_hardware.hpp"

#include <gtest/gtest.h>

using namespace ksu_daq::sim::dv;

namespace {

constexpr double kDt = 0.001;

// The VCU, as far as the hardware sees it: holding the brakes in Driverless Mode, closing the
// relay once the EBS is armed and the brakes held, as firmware/vcu's DriverlessSystem does
struct Bench {
  DvHardware hw;
  VcuCommands vcu;
  double t = 0;

  Bench() { vcu.actuators_fresh = true; }

  void run(double seconds) {
    for (double end = t + seconds; t < end; t += kDt) {
      hw.step(kDt, vcu);
    }
  }

  // The DSO switches on for a mission; the VCU holds the brakes; the EBS arms; the relay closes
  void stage(Mission m = Mission::kAcceleration) {
    hw.select(m);
    hw.set_dsms(true);
    vcu.brake_target_bar = 20;
    run(1.0);
    ASSERT_EQ(hw.ebs(), Ebs::kArmed);
    vcu.relay_closed = true;
    run(0.1);
    ASSERT_TRUE(hw.shutdown_closed());
  }
};

uint8_t bits(const DvHardware& hw) { return hw.vcu_inputs()[1]; }

}  // namespace

TEST(DvHardware, MissionNames) {
  EXPECT_EQ(mission_from_name("autocross"), Mission::kAutocross);
  EXPECT_EQ(mission_from_name("ebs-test"), Mission::kEbsTest);
  EXPECT_EQ(mission_from_name("none"), std::nullopt);
  EXPECT_EQ(mission_from_name("drag-race"), std::nullopt);
  EXPECT_EQ(mission_name(Mission::kSkidpad), "skidpad");
}

TEST(DvHardware, TheEbsArmsOnceTheDsbHoldsPressureInDriverlessMode) {
  Bench b;
  b.vcu.brake_target_bar = 20;
  b.run(2.0);
  EXPECT_EQ(b.hw.ebs(), Ebs::kUnavailable) << "not without the DSMS";
  EXPECT_TRUE(b.hw.brakes_engaged());

  b.hw.set_dsms(true);
  b.run(0.3);
  EXPECT_EQ(b.hw.ebs(), Ebs::kUnavailable) << "not before the startup check's time";
  b.run(0.3);
  EXPECT_EQ(b.hw.ebs(), Ebs::kArmed);

  b.hw.set_dsms(false);
  b.run(0.01);
  EXPECT_EQ(b.hw.ebs(), Ebs::kUnavailable) << "switched off before a run: disarmed";
}

TEST(DvHardware, NoStartupCheckWithAFaultyDsb) {
  Bench b;
  b.hw.faults.dsb_fault = true;
  b.hw.set_dsms(true);
  b.vcu.brake_target_bar = 20;
  b.run(2.0);
  EXPECT_EQ(b.hw.ebs(), Ebs::kUnavailable);
  EXPECT_FALSE(b.hw.brakes_engaged());
  EXPECT_FALSE(bits(b.hw) & 2) << "the DSB's monitoring reports it";
}

TEST(DvHardware, TheCircuitOpeningActivatesTheEbsWithin200ms) {
  Bench b;
  b.stage();
  b.vcu.brake_target_bar = 0;  // driving: the stack's brakes off
  b.run(1.0);
  EXPECT_FALSE(b.hw.brakes_engaged());

  b.vcu.relay_closed = false;  // the VCU opens the relay
  b.run(kDt);
  EXPECT_EQ(b.hw.ebs(), Ebs::kActivated) << "at once: no waiting to decide";
  // DT.3.2: braking within 200 ms. What takes the time is the pressure building
  double engaged_after = -1;
  for (double waited = kDt; waited < 0.5; waited += kDt) {
    b.run(kDt);
    if (b.hw.brakes_engaged()) {
      engaged_after = waited;
      break;
    }
  }
  ASSERT_GE(engaged_after, 0);
  EXPECT_LT(engaged_after, 0.2);
  b.run(0.3);
  EXPECT_TRUE(b.hw.brakes_engaged());
  EXPECT_GT(b.hw.brake_bar(), 70);

  b.vcu.relay_closed = true;
  b.run(1.0);
  EXPECT_EQ(b.hw.ebs(), Ebs::kActivated) << "held until released";

  b.hw.release();
  b.vcu.relay_closed = false;
  b.vcu.brake_target_bar = 0;
  b.run(0.5);
  EXPECT_EQ(b.hw.ebs(), Ebs::kUnavailable);
  EXPECT_FALSE(b.hw.brakes_engaged());
}

TEST(DvHardware, TheRemoteStopOpensTheCircuit) {
  Bench b;
  b.stage();
  b.hw.press_stop();
  b.run(kDt);
  EXPECT_FALSE(b.hw.shutdown_closed());
  EXPECT_TRUE(bits(b.hw) & 16);
  EXPECT_EQ(b.hw.ebs(), Ebs::kActivated);
}

TEST(DvHardware, GoReadsPressedForAMoment) {
  Bench b;
  b.hw.press_go();
  b.run(0.1);
  EXPECT_TRUE(bits(b.hw) & 8);
  b.run(0.5);
  EXPECT_FALSE(bits(b.hw) & 8);
}

TEST(DvHardware, TheEbsBrakesOnLosingPowerOrTheDsbFailing) {
  {
    Bench b;
    b.stage();
    b.hw.faults.ebs_power_loss = true;
    b.run(kDt);
    EXPECT_EQ(b.hw.ebs(), Ebs::kActivated);
  }
  {
    Bench b;
    b.stage();
    b.hw.faults.dsb_fault = true;
    b.run(kDt);
    EXPECT_EQ(b.hw.ebs(), Ebs::kActivated);
    EXPECT_FALSE(bits(b.hw) & 2) << "and the VCU hears why, in the same frame";
  }
}

TEST(DvHardware, TheSteeringSlewsToItsTargetWithinItsLock) {
  Params p;
  Bench b;
  b.vcu.steering_target_deg = 20;
  b.run(1.0);
  EXPECT_FALSE(b.hw.steering_engaged()) << "not enabled: idle";
  EXPECT_EQ(b.hw.steering_deg(), 0);

  b.vcu.steering_enable = true;
  b.run(0.1);
  EXPECT_TRUE(b.hw.steering_engaged());
  EXPECT_NEAR(b.hw.steering_deg(), p.steer_rate_deg_s * 0.1, 1.5 * p.steer_rate_deg_s * kDt);  // a step's slew
  b.run(1.0);
  EXPECT_NEAR(b.hw.steering_deg(), 20, 1e-9);

  b.vcu.steering_target_deg = -90;
  b.run(2.0);
  EXPECT_NEAR(b.hw.steering_deg(), -p.steer_max_deg, 1e-9);

  b.hw.faults.steering_stuck = true;
  b.vcu.steering_target_deg = 0;
  b.run(1.0);
  EXPECT_NEAR(b.hw.steering_deg(), -p.steer_max_deg, 1e-9);
  EXPECT_FALSE(bits(b.hw) & 32) << "and says so";
}

TEST(DvHardware, WithoutAFreshCommandTheSteeringIdlesAndTheDsbReleases) {
  Bench b;
  b.vcu.steering_enable = true;
  b.vcu.brake_target_bar = 30;
  b.run(1.0);
  EXPECT_TRUE(b.hw.brakes_engaged());
  b.vcu.actuators_fresh = false;
  b.run(0.5);
  EXPECT_FALSE(b.hw.steering_engaged());
  EXPECT_FALSE(b.hw.brakes_engaged());
}

TEST(DvHardware, FramesAsTheVcusSilReadsThem) {
  Bench b;
  b.stage(Mission::kSkidpad);
  b.hw.press_go();
  b.run(0.01);
  const auto in = b.hw.vcu_inputs();
  EXPECT_EQ(in[0], 5);              // dv::Mission::SKIDPAD
  EXPECT_EQ(in[1], 1 | 2 | 4 | 8 | 32);  // DSMS, DSB good, brakes, Go, steering good
  EXPECT_EQ(in[2], 1);              // dv::Ebs::ARMED
  for (size_t i = 3; i < 8; ++i) {
    EXPECT_EQ(in[i], 0);
  }

  const uint8_t out[8] = {0x07, 2, 0, 0, 0, 0, 0, 0};
  const VcuOutputs o = decode_vcu_outputs(out);
  EXPECT_TRUE(o.relay_closed);
  EXPECT_TRUE(o.light_lit);
  EXPECT_TRUE(o.alert_sound);
  EXPECT_EQ(o.light, Light::kBlue);
}
