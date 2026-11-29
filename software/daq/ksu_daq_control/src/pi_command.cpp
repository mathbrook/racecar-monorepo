#include "ksu_daq/control/pi_command.hpp"

#include "ksu_can.hpp"  // the CAN codec (protocols/can)

#include <algorithm>
#include <cmath>

namespace ksu_daq::control {

uint8_t crc8_sae_j1850(std::span<const uint8_t> bytes) {
  uint8_t crc = 0xFF;
  for (const uint8_t byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x80) != 0 ? static_cast<uint8_t>((crc << 1) ^ 0x1D) : static_cast<uint8_t>(crc << 1);
    }
  }
  return crc ^ 0xFF;
}

uint8_t pi_frame_crc(uint32_t id, std::span<const uint8_t, 7> data) {
  std::array<uint8_t, 9> bytes{static_cast<uint8_t>(id & 0xFF), static_cast<uint8_t>((id >> 8) & 0xFF)};
  std::copy(data.begin(), data.end(), bytes.begin() + 2);
  return crc8_sae_j1850(bytes);
}

uint32_t pi_torque_command_id() { return ksu::can::pi_torque_command::kId; }
uint32_t vcu_pi_status_id() { return ksu::can::vcu_pi_status::kId; }

std::array<uint8_t, 8> pi_torque_command(double ceiling_nm, bool engage, uint8_t counter) {
  // The codec rounds to the 0.1 N m step and holds it to the field (0-6553.5)
  ksu::can::pi_torque_command message;
  message.pi_torque_ceiling = std::isfinite(ceiling_nm) ? ceiling_nm : 0.0;
  message.pi_engage = engage;
  message.pi_counter = counter & 0x0F;

  std::array<uint8_t, 8> data{};
  message.encode(data.data());
  data[7] = pi_frame_crc(ksu::can::pi_torque_command::kId, std::span<const uint8_t, 7>(data.data(), 7));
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
