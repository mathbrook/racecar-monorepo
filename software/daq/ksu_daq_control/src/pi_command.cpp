#include "ksu_daq/control/pi_command.hpp"

#include "ksu_can.hpp"  // the CAN codec (protocols/can)

#include <algorithm>
#include <cmath>

namespace ksu_daq::control {

uint32_t pi_torque_command_id() { return ksu::can::pi_torque_command::kId; }
uint32_t vcu_pi_status_id() { return ksu::can::vcu_pi_status::kId; }

std::array<uint8_t, 8> pi_torque_command(double ceiling_nm, bool engage, uint8_t counter) {
  // The codec rounds to the 0.1 N m step and holds it to the field (0-6553.5)
  // Sealed by the codec: the counter's low 4 bits and the CRC the VCU checks
  using M = ksu::can::pi_torque_command;
  M message;
  message.pi_torque_ceiling = std::isfinite(ceiling_nm) ? ceiling_nm : 0.0;
  message.pi_engage = engage;

  std::array<uint8_t, 8> data{};
  message.encode(data.data());
  ksu::can::seal<M>(data.data(), counter);
  return data;
}

uint32_t pi_motor_torque_command_id() { return ksu::can::pi_motor_torque_command::kId; }

std::array<uint8_t, 8> pi_motor_torque_command(const std::array<double, 4>& motor_nm, bool engage, uint8_t counter) {
  using M = ksu::can::pi_motor_torque_command;
  const auto finite = [](double v) { return std::isfinite(v) ? v : 0.0; };
  M message;
  message.pi_motor_torque_fl = finite(motor_nm[0]);
  message.pi_motor_torque_fr = finite(motor_nm[1]);
  message.pi_motor_torque_rl = finite(motor_nm[2]);
  message.pi_motor_torque_rr = finite(motor_nm[3]);
  message.pi_motor_engage = engage;

  std::array<uint8_t, 8> data{};
  message.encode(data.data());
  ksu::can::seal<M>(data.data(), counter);
  return data;
}

bool unpack_vcu_pi_status(const uint8_t* data, uint8_t len, VcuPiStatus& out) {
  using Status = ksu::can::vcu_pi_status;
  Status message;
  if (!message.decode(data, len)) {
    return false;
  }
  out.pi_in_control = message.vcu_pi_mode != 0;
  out.reason = message.vcu_pi_reason;
  out.rejected_frames = message.vcu_pi_rejected_frames;
  out.driver_torque_nm = message.vcu_pi_driver_torque;
  out.torque_sent_nm = message.vcu_pi_torque_sent;
  // 0xFFFF raw: no ceiling in force
  constexpr size_t kCeiling = ksu::can::signal_index<Status>("vcu_pi_ceiling");
  out.ceiling_nm = ksu::can::detail::get_raw(data, len, Status::kSignals[kCeiling]) == 0xFFFF
                     ? -1.0
                     : message.vcu_pi_ceiling;
  return true;
}

const char* vcu_pi_reason_name(uint8_t reason) {
  static constexpr const char* kNames[] = {"ok",          "silent",    "not requested", "bad checksum",
                                           "bad counter", "bad value", "settling",      "waiting for lift"};
  return reason < std::size(kNames) ? kNames[reason] : "unknown";
}

}  // namespace ksu_daq::control
