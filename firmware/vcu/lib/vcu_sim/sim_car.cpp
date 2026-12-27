#include "sim_car.hpp"
#include <algorithm>
#include <cmath>
#include <monocypher-ed25519.h>
#include <string.h>

namespace sim {


//
//// Tester

void Car::tester_inject(const uint8_t *bytes, size_t len) {
  can_message m;
  m.id = ota::REQUEST_ID;
  m.length = 8;
  memset(m.buf.byte, 0xAA, 8);
  memcpy(m.buf.byte, bytes, len);
  daq().inject(m);
}

// Next frame from the VCU on the response ID after `cursor`, running the
// car until one shows up
bool Car::tester_wait_frame(size_t *cursor, can_message *out,
                            uint32_t timeout_ms) {
  uint32_t deadline = sim::now() + timeout_ms;
  for (;;) {
    auto &tx = daq().tx;
    for (; *cursor < tx.size(); (*cursor)++) {
      if (tx[*cursor].id == ota::RESPONSE_ID) {
        *out = tx[(*cursor)++];
        return true;
      }
    }
    if (sim::now() >= deadline)
      return false;
    tick();
    sim::advance(1);
  }
}

void Car::tester_send(const std::vector<uint8_t> &req, size_t *cursor,
                      uint32_t timeout_ms) {
  if (req.size() <= 7) {
    uint8_t sf[8] = {uint8_t(req.size())};
    memcpy(sf + 1, req.data(), req.size());
    tester_inject(sf, req.size() + 1);
    return;
  }

  uint8_t ff[8] = {uint8_t(0x10 | (req.size() >> 8)), uint8_t(req.size())};
  memcpy(ff + 2, req.data(), 6);
  tester_inject(ff, 8);

  size_t pos = 6;
  uint8_t sn = 1;
  while (pos < req.size()) {
    // Wait for flow control, then send as many CFs as it allows
    can_message fc;
    if (!tester_wait_frame(cursor, &fc, timeout_ms))
      return;
    if ((fc.buf.byte[0] >> 4) != 0x3 || (fc.buf.byte[0] & 0xF) != 0)
      return;
    uint8_t block_size = fc.buf.byte[1];

    for (int n = 0; pos < req.size() && (block_size == 0 || n < block_size);
         n++) {
      uint8_t cf[8] = {uint8_t(0x20 | sn)};
      size_t chunk = req.size() - pos < 7 ? req.size() - pos : 7;
      memcpy(cf + 1, req.data() + pos, chunk);
      tester_inject(cf, chunk + 1);
      pos += chunk;
      sn = (sn + 1) & 0xF;
    }
  }
}

std::vector<uint8_t> Car::uds(const std::vector<uint8_t> &req,
                              uint32_t timeout_ms) {
  size_t cursor = daq().tx.size();
  tester_send(req, &cursor, timeout_ms);

  can_message m;
  if (!tester_wait_frame(&cursor, &m, timeout_ms))
    return {};

  const uint8_t *b = m.buf.byte;
  if ((b[0] >> 4) == 0x0) {
    return std::vector<uint8_t>(b + 1, b + 1 + (b[0] & 0xF));
  }
  if ((b[0] >> 4) != 0x1)
    return {};

  // Multi-frame response: ask for the rest
  size_t len = (size_t(b[0] & 0xF) << 8) | b[1];
  std::vector<uint8_t> out(b + 2, b + 8);
  uint8_t fc[3] = {0x30, 0, 0};
  tester_inject(fc, 3);
  while (out.size() < len) {
    if (!tester_wait_frame(&cursor, &m, timeout_ms))
      return {};
    size_t chunk = len - out.size() < 7 ? len - out.size() : 7;
    out.insert(out.end(), m.buf.byte + 1, m.buf.byte + 1 + chunk);
  }
  return out;
}

const char *Car::flash(const std::vector<uint8_t> &image) {
  auto ok = [](const std::vector<uint8_t> &r, uint8_t sid) {
    return !r.empty() && r[0] == sid + 0x40;
  };

  if (!ok(uds({0x10, 0x02}), 0x10))
    return "programming session";

  uint32_t n = image.size();
  std::vector<uint8_t> req = {0x34, 0x00, 0x44, 0, 0, 0, 0,
                              uint8_t(n >> 24), uint8_t(n >> 16),
                              uint8_t(n >> 8), uint8_t(n)};
  auto r = uds(req);
  if (!ok(r, 0x34))
    return "request download";
  size_t block_data = ((size_t(r[2]) << 8) | r[3]) - 2;

  uint8_t counter = 1;
  for (size_t off = 0; off < image.size(); off += block_data) {
    size_t chunk = std::min(block_data, image.size() - off);
    std::vector<uint8_t> td = {0x36, counter};
    td.insert(td.end(), image.begin() + off, image.begin() + off + chunk);
    if (!ok(uds(td), 0x36))
      return "transfer data";
    counter++;
  }

  if (!ok(uds({0x37}), 0x37))
    return "transfer exit";

  r = uds({0x31, 0x01, 0xFF, 0x01});
  if (!ok(r, 0x31) || r.size() < 5 || r[4] != 0)
    return "check image";

  if (!ok(uds({0x11, 0x01}), 0x11))
    return "ecu reset";
  run_for(10); // let the reset happen after the response goes out
  return nullptr;
}

const uint8_t DEV_SIGNING_SEED[32] = {
    0xe2, 0x8e, 0x3e, 0xf6, 0x00, 0x5f, 0xfa, 0xce, 0x36, 0xdb, 0xcb,
    0x4d, 0x5e, 0xc9, 0xdb, 0xf8, 0x36, 0x03, 0xa0, 0x25, 0x86, 0x06,
    0x38, 0x1c, 0x3d, 0x7c, 0xcd, 0x9e, 0x25, 0xc5, 0x7b, 0xe6};

std::vector<uint8_t> make_image(const std::vector<uint8_t> &firmware,
                                uint32_t version, const char *target,
                                uint32_t load_address, const uint8_t *seed) {
  ota::ImageHeader h{};
  memcpy(h.magic, ota::IMAGE_MAGIC, 4);
  h.header_version = ota::IMAGE_HEADER_VERSION;
  h.header_size = ota::IMAGE_HEADER_SIZE;
  h.image_size = firmware.size();
  h.image_crc32 = ota::crc32(firmware.data(), firmware.size());
  h.fw_version = version;
  strncpy(h.target, target, ota::IMAGE_TARGET_LEN);
  h.load_address = load_address;
  h.header_crc32 = ota::crc32(reinterpret_cast<const uint8_t *>(&h),
                              offsetof(ota::ImageHeader, header_crc32));

  std::vector<uint8_t> out(ota::IMAGE_FIRMWARE_OFFSET, 0xFF);
  memcpy(out.data(), &h, sizeof(h));
  out.insert(out.end(), firmware.begin(), firmware.end());

  // Ed25519 over SHA-512(header || firmware)
  uint8_t digest[64];
  crypto_sha512_ctx sha;
  crypto_sha512_init(&sha);
  crypto_sha512_update(&sha, out.data(), sizeof(h));
  crypto_sha512_update(&sha, firmware.data(), firmware.size());
  crypto_sha512_final(&sha, digest);

  uint8_t seed_copy[32], secret[64], pub[32]; // key_pair wipes the seed
  memcpy(seed_copy, seed, sizeof(seed_copy));
  crypto_ed25519_key_pair(secret, pub, seed_copy);
  crypto_ed25519_sign(out.data() + ota::IMAGE_SIGNATURE_OFFSET, secret, digest,
                      sizeof(digest));
  return out;
}

template <class M> void Car::send(Bus &b, const M &m) {
  const can_message msg = to_frame(m);
  b.inject(msg);

  // The status messages the boards repeat (repeat_status), as last sent
  namespace can = ksu::can;
  switch (msg.id) {
  case can::acu_shutdown_status::kId:
  case can::precharge_status::kId:
  case can::MSGID_0X6B1::kId:
  case can::MSGID_0X1806E5F4::kId:
#if VEHICLE_HAS_CASCADIA
  case can::M167_Voltage_Info::kId:
#endif
    for (can_message &r : repeating)
      if (r.id == msg.id && r.is_extended == msg.is_extended) {
        r = msg;
        return;
      }
    repeating.push_back(msg);
    break;
  }
}

void Car::repeat_status() {
#if VEHICLE_HAS_DTI
  // The hub inverters' feedback at 100 Hz, like the Cascadia's in the rwd
  // power tests (the HV500's rate is configurable: set it the same)
  if (hubs_reporting && inverter_talking && sim::now() % 10 == 0)
    for (size_t i = 0; i < HUBS; i++)
      if (hub_talking[i])
        hub_feedback(i);
#endif
  if (sim::now() - last_repeat_ms < 100)
    return;
  last_repeat_ms = sim::now();
  for (const can_message &msg : std::vector<can_message>(repeating)) {
#if VEHICLE_HAS_CASCADIA
    if (msg.id == ksu::can::M167_Voltage_Info::kId) {
      if (inverter_talking)
        inv().inject(msg);
      continue;
    }
#endif
    if (acu_talking)
      acc().inject(msg);
  }
}

#if VEHICLE_HAS_CASCADIA
void Car::step_inverter_model() {
  // The newest M192 since the last step: the model takes one per step, as the
  // plant does
  ksu_daq::models::CmCommand command;
  bool have = false, clear = false;
  const auto &tx = inv().tx;
  // tx may have been cleared since (the SIL does, each loop): take what is
  // still there of what is new, by the bus's running total
  const size_t unseen =
      size_t(std::min<uint64_t>(inv().tx_total - inverter_cursor, tx.size()));
  inverter_cursor = inv().tx_total;
  for (size_t i = tx.size() - unseen; i < tx.size(); i++) {
    if (inverter_model_deaf)
      continue;
    ksu::can::M193_Read_Write_Param_Command p;
    if (tx[i].id == p.kId && from_frame(tx[i], p) &&
        p.VCU_INV_Parameter_Address == 0x14 && p.VCU_INV_Parameter_Data == 0)
      clear = true; // Clear Faults (5.6.2)
    ksu::can::M192_Command_Message m;
    if (tx[i].id != m.kId || !from_frame(tx[i], m))
      continue;
    command.torque_nm = m.VCU_INV_Torque_Command;
    command.torque_limit_nm = m.VCU_INV_Torque_Limit_Command;
    command.enable = m.VCU_INV_Inverter_Enable;
    command.direction = m.VCU_INV_Direction_Command;
    command.counter = uint8_t(m.VCU_INV_Rolling_Counter);
    have = true;
  }
  ksu_daq::models::CmInputs in;
  in.command = have ? &command : nullptr;
  in.dc_bus_v = other.voltage.INV_DC_Bus_Voltage;
  in.clear_faults = clear;
  const ksu_daq::models::CmOutputs &out = cascadia.step(0.001, in);

  if (!inverter_talking || sim::now() % 10 != 0)
    return;
  ksu::can::M170_Internal_States states;
  states.INV_VSM_State = uint8_t(out.vsm_state);
  states.INV_Inverter_State = out.inverter_state;
  states.INV_Inverter_Enable_State = out.enable_state;
  states.INV_Inverter_Enable_Lockout = out.enable_lockout;
  states.INV_Direction_Command = out.direction;
  inv().inject(to_frame(states));
  ksu::can::M171_Fault_Codes faults;
  faults.INV_Run_Fault_Lo = out.run_fault_lo;
  faults.INV_Run_Fault_Hi = out.run_fault_hi;
  faults.INV_Post_Fault_Lo = out.post_fault_lo;
  faults.INV_Post_Fault_Hi = out.post_fault_hi;
  inv().inject(to_frame(faults));
  inverter_torque_feedback(out.torque_nm);
}
#endif

void Car::acu_status(bool imd_ok, bool bms_ok) {
  other.acu.acu_imd_relay_state = imd_ok;
  other.acu.acu_bms_relay_state = bms_ok;
  send(acc(), other.acu);
}

void Car::precharge_state(uint8_t state) {
  other.precharge.precharge_state = state;
  send(acc(), other.precharge);
}

void Car::bms_charge_limit(double amps, double max_pack_volts) {
  other.charge_limit.Pack_CCL = amps;
  other.charge_limit.Maximum_Pack_Voltage = max_pack_volts;
  send(acc(), other.charge_limit);
}

void Car::pack_power(double volts, double amps) {
  other.pack.Pack_Summed_Voltage = volts;
  other.pack.Pack_Current = amps;
  send(acc(), other.pack);
}

#if VEHICLE_HAS_CASCADIA
void Car::inverter_bus_voltage(double volts) {
  other.voltage.INV_DC_Bus_Voltage = volts;
  send(inv(), other.voltage);
}

void Car::inverter_bus_current(double amps) {
  other.current.INV_DC_Bus_Current = amps;
  send(inv(), other.current);
}

void Car::inverter_motor_rpm(int16_t rpm) {
  other.motor_position.INV_Motor_Speed = rpm;
  send(inv(), other.motor_position);
}
#endif

void Car::dash_rtd_button(bool pressed) {
  other.dash.dash_button5status = pressed;
  send(inv(), other.dash);
}

void Car::dash_tc_button(bool pressed) {
  other.dash.dash_button6status = pressed;
  send(inv(), other.dash);
}

#if VEHICLE_HAS_CASCADIA
void Car::inverter_torque_feedback(double nm) {
  other.torque.INV_Torque_Feedback = nm;
  send(inv(), other.torque);
}
#endif

void Car::vectornav(double north, double east, double accel_forward) {
  other.vn_velocity.vn_v_n = north;
  other.vn_velocity.vn_v_e = east;
  other.vn_velocity.vn_v_d = 0;
  send(daq(), other.vn_velocity);
  other.vn_accel.vn_accel_x = accel_forward;
  other.vn_accel.vn_accel_y = 0;
  other.vn_accel.vn_accel_z = 0;
  send(daq(), other.vn_accel);
}

void Car::brake_pressure(double front_kpa, double rear_kpa) {
  other.brake_front.pressure_kPa = front_kpa;
  send(daq(), other.brake_front);
  other.brake_rear.pressure_kPa = rear_kpa;
  send(daq(), other.brake_rear);
}

void Car::wheel_rpm(uint16_t fl, uint16_t fr, uint16_t rl, uint16_t rr) {
  other.wheel_fl.wheel_rpm = fl;
  send(daq(), other.wheel_fl);
  other.wheel_fr.wheel_rpm = fr;
  send(daq(), other.wheel_fr);
  other.wheel_rl.wheel_rpm = rl;
  send(daq(), other.wheel_rl);
  other.wheel_rr.wheel_rpm = rr;
  send(daq(), other.wheel_rr);
}

void Car::pi_frame(const uint8_t *data, uint8_t len) {
  can_message msg;
  msg.id = ksu::can::pi_torque_command::kId;
  msg.length = len;
  for (uint8_t i = 0; i < len && i < 8; i++)
    msg.buf.byte[i] = data[i];
  daq().inject(msg);
}

void Car::pi_motor_frame(const uint8_t *data, uint8_t len) {
  can_message msg;
  msg.id = ksu::can::pi_motor_torque_command::kId;
  msg.length = len;
  for (uint8_t i = 0; i < len && i < 8; i++)
    msg.buf.byte[i] = data[i];
  daq().inject(msg);
}

void Car::set_parameter(uint8_t target, uint32_t value) {
  other.parameter.vcu_target_parameter = target;
  other.parameter.vcu_parameter_value = value;
  send(inv(), other.parameter);
}

void Car::drive_to_ts_active() {
  run_for(10); // STARTUP -> TS_DISABLED
  make_ts_healthy();
  run_for(10); // -> TS_ENERGIZED
}

void Car::drive_to_rtd() {
  drive_to_ts_active();
  set_hydraulic_brake(0.5);
  dash_rtd_button(true);
  run_until(READY_TO_DRIVE, 3000); // -> TS_ENABLED, buzzer, -> READY_TO_DRIVE
  dash_rtd_button(false);
  set_brake(0);
  run_for(10);
}

#if VEHICLE_HAS_CASCADIA
bool Car::last_inverter_command(InverterCommand *out) {
  ksu::can::M192_Command_Message m;
  if (!last_sent(inv(), &m))
    return false;
  out->torque_nm = m.VCU_INV_Torque_Command;
  out->torque_limit_nm = m.VCU_INV_Torque_Limit_Command;
  out->enable = m.VCU_INV_Inverter_Enable;
  out->direction = m.VCU_INV_Direction_Command;
  return true;
}
#endif

int Car::last_reported_state() {
  ksu::can::vcu_status m;
  return last_sent(daq(), &m) ? m.vcu_statemachine_state : -1;
}

int Car::last_reported_power_limit() {
  ksu::can::vcu_status m;
  return last_sent(daq(), &m) ? m.vcu_power_limit_kw : -1;
}

#if VEHICLE_HAS_CASCADIA
int Car::last_discharge_limit() {
  ksu::can::BMS_Current_Limit m;
  return last_sent(inv(), &m) ? m.BMS_Max_Discharge_Current : -1;
}

int Car::last_charge_limit() {
  ksu::can::BMS_Current_Limit m;
  return last_sent(inv(), &m) ? m.BMS_Max_Charge_Current : -1;
}
#endif

#if VEHICLE_HAS_DTI
// The codec's messages are per position (inv_fl_..., node 1): a hub's by its node
#define DTI_NODES(X) X(1, fl) X(2, fr) X(3, rl) X(4, rr)

void Car::inverter_bus_voltage(double volts) {
  for (auto &h : hub_state)
    h.volts = volts;
  hubs_reporting = true;
  for (size_t i = 0; i < HUBS; i++)
    hub_feedback(i);
}

void Car::hub_feedback(size_t i) {
  const vehicle::Drive &d = vehicle::THIS.drives[i];
  const int32_t erpm = int32_t(std::lround(hub_state[i].rpm * d.motor->pole_pairs));
  const int16_t volts = int16_t(std::lround(hub_state[i].volts));
  switch (d.node) {
#define FEEDBACK(n, pos)                                                       \
  case n: {                                                                    \
    ksu::can::inv_##pos##_erpm_duty_voltage e;                                 \
    e.Actual_ERPM = erpm;                                                      \
    e.Actual_InputVoltage = volts;                                             \
    inv().inject(to_frame(e));                                                 \
    ksu::can::inv_##pos##_ac_dc_current c;                                     \
    c.Actual_DCCurrent = hub_state[i].dc_amps;                                 \
    inv().inject(to_frame(c));                                                 \
    break;                                                                     \
  }
    DTI_NODES(FEEDBACK)
#undef FEEDBACK
  default:
    return;
  }
}

bool Car::last_hub_command(size_t i, HubCommand *out) {
  switch (vehicle::THIS.drives[i].node) {
#define DECODE(n, pos)                                                         \
  case n: {                                                                    \
    ksu::can::inv_##pos##_setaccurrent c;                                      \
    ksu::can::inv_##pos##_setdriveenable e;                                    \
    if (!last_sent(inv(), &c) || !last_sent(inv(), &e))                        \
      return false;                                                            \
    out->ac_current_a = c.CMD_TargetAcCurrent;                                 \
    out->enable = e.CMD_DriveEnable;                                           \
    return true;                                                               \
  }
    DTI_NODES(DECODE)
#undef DECODE
  default:
    return false;
  }
}

double Car::last_hub_torque(size_t i) {
  HubCommand c{};
  if (!last_hub_command(i, &c))
    return 0;
  return c.ac_current_a / hubs[i].current_for_torque(1.0);
}
#endif

} // namespace sim
