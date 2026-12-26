#pragma once

// Slip-based traction control on the Pi: the torque ceiling it sends the VCU's supervisor.
//
// It runs kmslap's launch/traction controller, firmware/vcu/lib/vcu_control, the very source the
// VCU vendors (one source, built by both), in its slip mode: a PI holding the rear slip at 10%
// by scaling the driver's torque. What it works from, all frames the Pi can see on the DAQ bus:
//   - VectorNav velocity and acceleration (ground speed)
//   - the wheel speeds, the AN1 nodes' (the front ones refine the speed estimate)
//   - the motor's speed and torque feedback, the inverter's M165 and M172, which the VCU
//     forwards from the inverter bus to the DAQ bus (protocols/can spec/cars.toml [[forward]])
//   - the driver's request, vcu_pi_driver_torque in vcu_pi_status: the VCU's pedal map, so the
//     Pi doesn't redo it
//
// The ceiling is the controller's torque (its scale times the driver's request) while it is
// reducing the torque, and the maximum, which takes none away, otherwise: with no fresh inputs,
// a fault, or no slip to control. The VCU commands min(driver, ceiling), so the worst it can
// do is the VCU's own behaviour.
//
// One thread feeds it (on_frame) and one steps it, without a lock between them: per-signal atomics.

#include <cstdint>
#include <memory>
#include <string>

#include "ksu_daq/models/vehicle_params.hpp"

namespace ksu_daq::control {

class SlipController {
 public:
  // The car's model from its parameters (mass, centre of gravity, aero, final drive, tyre radius,
  // inertias); the tuning is the VCU's (firmware/vcu/src/traction_control.cpp, slip mode). The
  // controller steps every period_us, the rate of the ceiling frames. Null, and why in error,
  // if a parameter is missing
  static std::unique_ptr<SlipController> create(const models::VehicleParams& params, uint32_t period_us,
                                                std::string& error);
  ~SlipController();

  // The most the VCU takes (its MAX_TORQUE_LIMIT_NM): the ceiling that takes no torque away
  static constexpr double kMaxCeilingNm = 240;

  // Whether the controller uses frames with this (11-bit) ID: a cheap test before decoding
  static bool wants(uint32_t id);
  // Whether this build's CAN has the inverter frames it needs (the motor's speed). Without, it
  // never controls: the ceiling stays at the maximum
  static bool sees_motor();

  // A frame from the DAQ bus (11-bit IDs), at now_us (a monotonic clock in microseconds, wrapping
  // at 2^32 is fine). Returns whether it is one the controller uses; anything else is ignored.
  // Callable from one thread (the CAN reader) while another calls step(), with no lock: the
  // control loop never waits for the reader
  bool on_frame(uint32_t id, const uint8_t* data, uint8_t len, uint32_t now_us);

  // Why it isn't controlling (bits)
  enum Reason : uint8_t {
    kNoVectornav = 1 << 0,      // no fresh ground speed
    kNoMotorSpeed = 1 << 1,     // no fresh motor speed
    kNoDriverRequest = 1 << 2,  // no fresh vcu_pi_status: the driver's torque isn't known
    kGearRatio = 1 << 3,        // the controller's own check: motor and wheels disagree with the final drive
  };

  struct Result {
    double ceiling_nm = kMaxCeilingNm;
    bool reducing = false;  // the ceiling is below the maximum: it is taking torque away
    uint8_t reasons = 0;    // Reason bits; 0 when it is controlling (reducing or not)
    float slip = 0;         // the rear slip ratio it measures
    float scale = 1;        // its torque multiplier
    float speed = 0;        // its ground speed estimate, m/s
  };

  // Every period: the ceiling for the next frame, at now_us on the same clock. The controller runs on
  // its own clock, a period on per step, so a loop that wakes 9.6 ms after the last (10 ms period)
  // still gets a control step every time
  Result step(uint32_t now_us);

 private:
  struct Impl;
  explicit SlipController(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace ksu_daq::control
