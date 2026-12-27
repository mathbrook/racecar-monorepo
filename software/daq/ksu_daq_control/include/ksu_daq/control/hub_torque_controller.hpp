#pragma once

// Torque vectoring on the Pi for the hub motor cars: each hub motor's torque, which it sends the
// VCU's supervisor on pi_motor_torque_command (0x011; firmware/vcu/docs/pi-supervisor.md). The VCU
// holds each motor to its limits and their sum to the driver's request, and falls back to its own
// split if anything is wrong; this keeps within those itself (limit_for_vcu), so the VCU's clamps
// are a backstop, not the control.
//
// It runs TorqueVectoring (torque_vectoring.hpp: kmslap's yaw or qp mode) on what the DAQ bus carries:
//   - the wheel speeds, the AN1 nodes'
//   - the VectorNav's velocity (to the body's x with its heading, vectornav_attitude, when it
//     has one), yaw rate (vectornav_gyro) and accelerations (lagged as the load transfer is)
//   - the driver's request, vcu_pi_driver_torque in vcu_pi_status: all the wheels' N m, the
//     VCU's pedal map (or the stack's request in driverless)
//   - the steer: in driverless, the stack's (dv_drive_command's steering angle, while it's
//     fresh); otherwise the steering pot (an1_steeringpot's raw counts) if it is calibrated
//     (Steering). Without either, no yaw rate target: the QP still shares the torque by grip and
//     holds the slip, with no yaw moment; the yaw mode is then the load split with slip limiting
//   - a yaw rate request (set_yaw_request: the stack's, #445), a plan's (road wheel angle, yaw
//     rate): the target is its yaw rate plus the steer's away from its steer
//
// Without fresh wheel speeds, VectorNav or driver's request it doesn't ask for control (engage
// false): the VCU's own split. One thread feeds it (on_frame), one steps it: per-signal atomics.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "ksu_daq/control/torque_vectoring.hpp"

namespace ksu_daq::control {

class HubTorqueController {
 public:
  // The steering pot's calibration: road wheel angle (rad, + left) = (raw - center) x rad_per_count
  struct Steering {
    double center_counts = 2048;
    double rad_per_count = 0;
  };

  struct Options {
    TorqueVectoring::Mode mode = TorqueVectoring::Mode::kQp;
    uint32_t period_us = 10'000;
    std::optional<Steering> steering;  // none: the pot isn't calibrated, so not used
    TorqueTuning tuning = vcu_tuning();
  };

  // kmslap's tuning as the VCU takes torques: drive only, so no inside wheel braking (the VCU
  // takes a negative torque as 0)
  static TorqueTuning vcu_tuning() {
    TorqueTuning t;
    t.inside_regen = 0;
    return t;
  }

  // Null, and why in error, unless the car is a hub motor car this controls
  static std::unique_ptr<HubTorqueController> create(const TorqueCar& car, const Options& options);
  ~HubTorqueController();

  static bool wants(uint32_t id);
  // A frame from the DAQ bus (11-bit IDs) at now_us (monotonic, wrapping is fine). Whether it's one
  // it uses. Callable from the CAN reader while another thread calls step()
  bool on_frame(uint32_t id, const uint8_t* data, uint8_t len, uint32_t now_us);

  // A yaw rate request (#445): the plan's road wheel angle and yaw rate here. Used while fresh
  // (100 ms). Any thread
  void set_yaw_request(double steer_rad, double yaw_rate, uint32_t now_us);
  // No request from now on (the stack says it asks for nothing), until the next set_yaw_request:
  // the target is the steer's again at once, not after the 100 ms. Any thread
  void clear_yaw_request();

  enum Reason : uint8_t {
    kNoWheelSpeed = 1 << 0,     // not all four fresh
    kNoVectornav = 1 << 1,      // no fresh velocity, yaw rate or acceleration
    kNoDriverRequest = 1 << 2,  // no fresh vcu_pi_status
    kNotFinite = 1 << 3,        // its output wasn't a number: reset, and back from the next step
  };

  struct Result {
    std::array<double, 4> motor_nm{};  // what to send, at each motor's shaft, FL FR RL RR
    bool engage = false;               // ask for control: its inputs are all fresh
    uint8_t reasons = 0;               // why not (Reason bits)
    bool has_steer = false;            // a steer (the stack's or the pot's)
    bool has_request = false;          // a fresh yaw rate request
    double ask = 0;                    // the driver's request, N m at the wheels
    double speed = 0, yaw_rate = 0, yaw_ref = 0, yaw_moment = 0;
    std::array<double, 4> slip{};
    bool qp_optimal = true;
    int qp_iterations = 0;
  };

  // Every period, at now_us on the same clock
  Result step(uint32_t now_us);

 private:
  struct Impl;
  explicit HubTorqueController(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace ksu_daq::control
