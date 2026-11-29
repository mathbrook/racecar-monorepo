#include "accumulator.hpp"
#include <ksu_can.hpp>

Accumulator::Accumulator(canMan *can) {
  this->can = can;
}

void Accumulator::update_acu_status(const can_message &frame) {
  ksu::can::acu_shutdown_status m;
  if (!from_frame(frame, m))
    return;
  imd_ok_hs = m.acu_imd_relay_state;
  bms_ok_hs = m.acu_bms_relay_state;
}

void Accumulator::update_precharge_status(const can_message &frame) {
  ksu::can::precharge_status m;
  if (from_frame(frame, m))
    precharge_state = m.precharge_state;
}

void Accumulator::update_pack_power(const can_message &frame) {
  ksu::can::MSGID_0X6B1 m;
  if (!from_frame(frame, m))
    return;
  pack_voltage = m.Pack_Summed_Voltage;
  pack_current = m.Pack_Current;
}

void Accumulator::update_charge_limits(const can_message &frame) {
  ksu::can::MSGID_0X1806E5F4 m;
  if (!from_frame(frame, m))
    return;
  charge_limit_a = m.Pack_CCL;
  max_pack_voltage = m.Maximum_Pack_Voltage;
}

void Accumulator::calculate_energy_consumed_wh(uint32_t time_msec) {
  uint32_t time_elaped_msec = time_msec - time_last_msec;

  consumed_power_wh += ((double(time_elaped_msec) / 1000) / 3600) *
                       (pack_current * pack_voltage);

  time_last_msec = time_msec;
}
