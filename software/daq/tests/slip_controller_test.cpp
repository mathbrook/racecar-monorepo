// The Pi's slip control: the frames it works from, in; the ceiling it sends, out. A car at a
// steady 10 m/s with the driver asking for 150 Nm, the rear wheels either rolling or spinning.
#include "ksu_daq/control/slip_controller.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <string>

#include "ksu_can.hpp"

using ksu_daq::control::SlipController;

#ifdef KSU_CAN_HAS_M165_Motor_Position_Info

namespace {

constexpr double kTyreRadius = 0.229;  // vehicle_params/rwd_emrax.toml
constexpr double kFinalDrive = 4.18;
constexpr double kSpeed = 10;
constexpr double kDriverNm = 150;

class Car {
 public:
  Car() {
    const auto params =
        ksu_daq::models::VehicleParams::load(std::string(KSU_DAQ_DATA) + "/vehicle_params/rwd_emrax.toml", error_);
    EXPECT_TRUE(params) << error_;
    // The ceiling frames go every 10 ms
    controller = SlipController::create(*params, 10000, error_);
    EXPECT_TRUE(controller) << error_;
  }

  // One 10 ms period: every frame the controller works from, then its step. rear_over: how much
  // faster than the ground the rear wheels turn (0.3: 30% slip)
  SlipController::Result tick(double rear_over, double driver_nm = kDriverNm, bool vectornav = true,
                              bool status = true) {
    const double wheel_rpm = kSpeed / kTyreRadius * 60 / (2 * M_PI);
    const double rear_rpm = wheel_rpm * (1 + rear_over);
    ksu::can::an1_fl_wheelspeed fl;
    fl.wheel_rpm = uint16_t(std::lround(wheel_rpm));
    send(fl);
    ksu::can::an1_fr_wheelspeed fr;
    fr.wheel_rpm = uint16_t(std::lround(wheel_rpm));
    send(fr);
    ksu::can::an1_rl_wheelspeed rl;
    rl.wheel_rpm = uint16_t(std::lround(rear_rpm));
    send(rl);
    ksu::can::an1_rr_wheelspeed rr;
    rr.wheel_rpm = uint16_t(std::lround(rear_rpm));
    send(rr);
    ksu::can::M165_Motor_Position_Info motor;
    motor.INV_Motor_Speed = std::lround(rear_rpm * motor_ratio);
    send(motor);
    ksu::can::M172_Torque_And_Timer_Info torque;
    torque.INV_Torque_Feedback = driver_nm;
    send(torque);
    if (vectornav) {
      ksu::can::vectornav_velocity velocity;
      velocity.vn_v_n = kSpeed * 0.6;
      velocity.vn_v_e = kSpeed * 0.8;
      send(velocity);
      ksu::can::vectornav_acceleration acceleration;
      acceleration.vn_accel_x = 0;
      send(acceleration);
    }
    if (status) {
      ksu::can::vcu_pi_status s;
      s.vcu_pi_driver_torque = driver_nm;
      send(s);
    }
    now_ms += 10;
    return controller->step(now_ms);
  }

  template <typename M>
  void send(M message) {
    uint8_t data[8] = {};
    const uint8_t len = message.encode(data);
    EXPECT_TRUE(controller->on_frame(M::kId, data, len, now_ms));
  }

  std::unique_ptr<SlipController> controller;
  uint32_t now_ms = 1000;
  double motor_ratio = kFinalDrive;  // motor revs per rear wheel rev, as the motor reports them

 private:
  std::string error_;
};

}  // namespace

TEST(SlipController, TakesNothingAwayWhileTheWheelsRoll) {
  Car car;
  for (int i = 0; i < 300; ++i) {
    const auto r = car.tick(0.0);
    EXPECT_FALSE(r.reducing) << i;
    EXPECT_EQ(r.reasons, 0) << i;
    EXPECT_EQ(r.ceiling_nm, SlipController::kMaxCeilingNm);
  }
}

TEST(SlipController, ReducesTheDriversTorqueWhileTheRearSpins) {
  Car car;
  for (int i = 0; i < 100; ++i) {
    car.tick(0.0);
  }
  // 30% over the ground: well past the 10% target
  SlipController::Result r;
  for (int i = 0; i < 100; ++i) {
    r = car.tick(0.3);
  }
  EXPECT_TRUE(r.reducing);
  EXPECT_LT(r.ceiling_nm, kDriverNm);
  EXPECT_GE(r.ceiling_nm, 0);
  EXPECT_NEAR(r.slip, 0.3, 0.05);
  EXPECT_LT(r.scale, 1.0);

  // The wheels grip again: it lets the torque back, to the maximum
  for (int i = 0; i < 600; ++i) {
    r = car.tick(0.0);
  }
  EXPECT_FALSE(r.reducing);
  EXPECT_EQ(r.ceiling_nm, SlipController::kMaxCeilingNm);
}

TEST(SlipController, StepsAsideWithoutWhatItNeeds) {
  Car car;
  for (int i = 0; i < 100; ++i) {
    car.tick(0.3);
  }
  // No VectorNav for 200 ms: no ground speed, no slip, no ceiling
  SlipController::Result r;
  for (int i = 0; i < 30; ++i) {
    r = car.tick(0.3, kDriverNm, /*vectornav=*/false);
  }
  EXPECT_FALSE(r.reducing);
  EXPECT_EQ(r.ceiling_nm, SlipController::kMaxCeilingNm);
  EXPECT_TRUE(r.reasons & SlipController::kNoVectornav);

  // No vcu_pi_status for 100 ms: it doesn't know what the driver asks for
  for (int i = 0; i < 20; ++i) {
    r = car.tick(0.3, kDriverNm, true, /*status=*/false);
  }
  EXPECT_EQ(r.ceiling_nm, SlipController::kMaxCeilingNm);
  EXPECT_TRUE(r.reasons & SlipController::kNoDriverRequest);

  // Back: it controls again
  for (int i = 0; i < 100; ++i) {
    r = car.tick(0.3);
  }
  EXPECT_EQ(r.reasons, 0);
  EXPECT_TRUE(r.reducing);
}

TEST(SlipController, NeverAsksForMoreThanTheDriverDoes) {
  Car car;
  for (int i = 0; i < 400; ++i) {
    const double over = (i / 40) % 2 ? 0.3 : 0.0;
    const double driver = 20.0 + (i * 7) % 200;
    const auto r = car.tick(over, driver);
    if (r.reducing) {
      EXPECT_LE(r.ceiling_nm, driver + 0.05) << i;
    }
    EXPECT_LE(r.ceiling_nm, SlipController::kMaxCeilingNm);
    EXPECT_GE(r.ceiling_nm, 0);
  }
}

TEST(SlipController, WrongFinalDriveTakesItOut) {
  // The motor turns 25% faster than the final drive says: the controller's own check for a wrong
  // ratio trips, and with it control, rather than act on garbage
  Car car;
  SlipController::Result r;
  for (int i = 0; i < 300; ++i) {
    r = car.tick(0.0);
  }
  EXPECT_EQ(r.reasons, 0);

  car.motor_ratio = kFinalDrive * 1.25;  // 25% too fast at the motor, against the wheels
  for (int i = 0; i < 400; ++i) {
    r = car.tick(0.0);
  }
  EXPECT_TRUE(r.reasons & SlipController::kGearRatio);
  EXPECT_EQ(r.ceiling_nm, SlipController::kMaxCeilingNm);
}

#endif  // KSU_CAN_HAS_M165_Motor_Position_Info

TEST(SlipController, IgnoresOtherFrames) {
  std::string error;
  const auto params =
      ksu_daq::models::VehicleParams::load(std::string(KSU_DAQ_DATA) + "/vehicle_params/rwd_emrax.toml", error);
  ASSERT_TRUE(params) << error;
  auto controller = SlipController::create(*params, 10000, error);
  ASSERT_TRUE(controller) << error;
  const uint8_t data[8] = {};
  EXPECT_FALSE(controller->on_frame(0x7FF, data, 8, 0));
  // Nothing heard: no ceiling
  const auto r = controller->step(100);
  EXPECT_FALSE(r.reducing);
  EXPECT_NE(r.reasons, 0);
}
