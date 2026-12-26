#pragma once

// The Pi's side of the VCU's supervisor (firmware/vcu/docs/pi-supervisor.md): the torque
// ceiling it sends, pi_torque_command (or each hub motor's torque, pi_motor_torque_command), and
// the VCU's view of it, vcu_pi_status, all on the DAQ
// bus. The frames' layout, counter and CRC are protocols/can's codec's.

#include <array>
#include <cstdint>

namespace ksu_daq::control {

uint32_t pi_torque_command_id();

// pi_torque_command's 8 bytes: the ceiling (clamped to what the frame can carry; the VCU
// rejects more than its MAX_TORQUE_LIMIT_NM), whether the Pi wants control, the low 4 bits
// of counter, and the CRC
std::array<uint8_t, 8> pi_torque_command(double ceiling_nm, bool engage, uint8_t counter);

uint32_t pi_motor_torque_command_id();

// pi_motor_torque_command's 8 bytes, for the hub motor cars: each hub motor's torque, N m at its
// shaft, FL FR RL RR (12 bits signed at 0.02 N m: the codec rounds and holds each to the field;
// NaN is 0), whether the Pi wants control, the low 4 bits of counter (its own), and the CRC. The
// VCU's pi_frame::encode_motors makes the same frame
std::array<uint8_t, 8> pi_motor_torque_command(const std::array<double, 4>& motor_nm, bool engage, uint8_t counter);

uint32_t vcu_pi_status_id();

struct VcuPiStatus {
  bool pi_in_control = false;  // vcu_pi_mode
  uint8_t reason = 0;          // vcu_pi_reason: why control is local, 0 when it isn't
  uint8_t rejected_frames = 0;
  double driver_torque_nm = 0;  // the driver's pedal request
  double torque_sent_nm = 0;    // what the VCU commands
  double ceiling_nm = 0;        // the ceiling in force; negative for none
};

// false if the frame is too short
bool unpack_vcu_pi_status(const uint8_t* data, uint8_t len, VcuPiStatus& out);

// vcu_pi_reason's DBC choice name
const char* vcu_pi_reason_name(uint8_t reason);

}  // namespace ksu_daq::control
