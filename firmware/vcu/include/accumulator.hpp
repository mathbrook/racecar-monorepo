#pragma once

#include <can_tools.hpp>
#include <ksu_can.hpp>

class Accumulator {
private:
  uint32_t time_last_msec = 0;

  canMan *can;

  uint8_t precharge_state = 0;

  bool imd_ok_hs = false;
  bool bms_ok_hs = false;

  bool (*can_message_check)() = nullptr;

  double pack_voltage = 0;
  double pack_current = 0;
  // The BMS's charge limits (its charger message): current, A, and the
  // pack voltage it charges to
  double charge_limit_a = 0;
  double max_pack_voltage = 0;

  double consumed_power_wh = 0;

public:
  explicit Accumulator(canMan *acc_can);

  inline uint8_t get_precharge_state() { return this->precharge_state; }
  inline bool get_imd_ok_hs() { return imd_ok_hs; }
  inline bool get_bms_ok_hs() { return bms_ok_hs; }

  // Ours, decoded and checked (the VCU's Rx)
  void update_acu_status(const ksu::can::acu_shutdown_status &m);
  void update_precharge_status(const ksu::can::precharge_status &m);
  // The BMS's, each from its frame (nothing if the frame isn't that message)
  void update_pack_power(const can_message &frame);
  // 0x1806E5F4: the limits the BMS gives its charger, which regen keeps to
  void update_charge_limits(const can_message &frame);

  inline double get_pack_voltage() { return pack_voltage; }
  inline double get_pack_current() { return pack_current; }
  inline double get_charge_limit_a() { return charge_limit_a; }
  inline double get_max_pack_voltage() { return max_pack_voltage; }
  inline uint32_t get_consumed_wh() { return consumed_power_wh; }

  void calculate_energy_consumed_wh(uint32_t time_msec);
};
