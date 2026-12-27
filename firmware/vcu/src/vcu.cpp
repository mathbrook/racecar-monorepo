#include "vcu.hpp"
#include "can_tools.hpp"
#include "hal.hpp"
#include "parameters.hpp"
#include <cmath>
#include <cstdint>
#include <ksu_can.hpp>
#include <ota.hpp>

VCU::VCU(Pedals *pedals, Drivetrain *drivetrain, Accumulator *accumulator,
         canMan *acc_can, canMan *inv_can, canMan *daq_can) {
  this->pedals = pedals;
  this->drivetrain = drivetrain;
  this->accumulator = accumulator;

  this->acc_can = acc_can;
  this->inv_can = inv_can;
  this->daq_can = daq_can;
}

bool VCU::try_ts_enabled() {
  // Driverless Mode: ready to drive only by the remote stop's Go, after 5 s
  // in Ready (DD.3.2.2). The Driverless System has checked the DSB's brakes
  // for Ready; the RTD button does nothing (nobody's in the car)
  if (dv_hardware.dsms_on && dv::driverless(dv_hardware.mission))
    return dv_out.ready_to_drive;
  // EV.10.6.2: the mechanical brakes engaged, so past any regen travel
  if (RTD_button_pressed &&
      (pedals->hydraulic_travel() > MINIMUM_BRAKE_FOR_RTD)) {
    return true;
  } else {
    return false;
  }
}

bool VCU::safety_data_fresh() {
  return in.acu.fresh(now_ms) && in.precharge.fresh(now_ms) &&
         drivetrain->all_heard(now_ms, SAFETY_DATA_TIMEOUT_MS);
}

bool VCU::ts_safe() {
  return fault_code() == 0 &&
         accumulator->get_precharge_state() == PRECHARGE_OK_STATE &&
         drivetrain->min_bus_voltage() > TRACTIVE_SYSTEM_MINIMUM_VOLTAGE;
}

uint8_t VCU::fault_code() {
  uint8_t code = 0;
  if (!in.acu.fresh(now_ms) || !in.precharge.fresh(now_ms))
    code |= FAULT_ACU_SILENT;
  if (!drivetrain->all_heard(now_ms, SAFETY_DATA_TIMEOUT_MS))
    code |= FAULT_INVERTER_SILENT;
  if (!accumulator->get_imd_ok_hs())
    code |= FAULT_IMD;
  if (!accumulator->get_bms_ok_hs())
    code |= FAULT_BMS;
  return code;
}

bool VCU::hv_maybe_present() {
  return !drivetrain->all_heard(now_ms, SAFETY_DATA_TIMEOUT_MS) ||
         drivetrain->max_bus_voltage() >= HIGH_VOLTAGE_PRESENT;
}

uint16_t VCU::ts_error_bits() {
  uint16_t bits = fault_code();
  if (accumulator->get_precharge_state() != PRECHARGE_OK_STATE)
    bits |= ERR_PRECHARGE;
  if (!(drivetrain->min_bus_voltage() > TRACTIVE_SYSTEM_MINIMUM_VOLTAGE))
    bits |= ERR_LOW_VOLTAGE;
  return bits;
}

void VCU::drop_out() {
  error_code = ts_error_bits();
  drivetrain->set_enable(false);
  drivetrain->set_torque_limits(false);
  drivetrain->clear_commands();
  buzzer_active = false;
  hal::digital_write(BUZZER, false);

  if (fault_code() && hv_maybe_present()) {
    // Not TRACTIVE_SYSTEM_DISABLED: that would say the car isn't live. Keep
    // the pumps going, there may be voltage and a hot inverter.
    current_state = TRACTIVE_SYSTEM_FAULT;
    hal::log("FAULT with high voltage possibly present, code ");
    hal::log(long(fault_code()));
    hal::logln("");
    return;
  }

  // The driver switched the tractive system off, or precharge was undone
  current_state = TRACTIVE_SYSTEM_DISABLED;
  hal::digital_write(LOWSIDE1, false);
  hal::digital_write(LOWSIDE2, false);
}

void VCU::leave_ready_to_drive() {
  drivetrain->set_enable(false);
  drivetrain->set_torque_limits(false);
  drivetrain->clear_commands();
  buzzer_active = false;
  hal::digital_write(BUZZER, false);
  current_state = TRACTIVE_SYSTEM_ENERGIZED;
}

bool VCU::set_state(state target_state) {
  switch (current_state) {

  // This is just a catch for evil starts
  case STARTUP:
    if (target_state == TRACTIVE_SYSTEM_DISABLED) {
      current_state = TRACTIVE_SYSTEM_DISABLED;

      hal::digital_write(LOWSIDE1, false);
      hal::digital_write(LOWSIDE2, false);

      return true;
    } else {
      error_code = ERR_BAD_TRANSITION;
      current_state = STARTUP;
      return false;
    }
    break;

  case TRACTIVE_SYSTEM_DISABLED:
    if (target_state == TRACTIVE_SYSTEM_ENERGIZED && ts_safe()) {
      current_state = TRACTIVE_SYSTEM_ENERGIZED;

      hal::digital_write(LOWSIDE1, true);
      hal::digital_write(LOWSIDE2, true);

      return true;
    } else {
      error_code = ts_error_bits() |
                   (target_state != TRACTIVE_SYSTEM_ENERGIZED
                        ? ERR_BAD_TRANSITION
                        : 0);
      current_state = TRACTIVE_SYSTEM_DISABLED;

      hal::digital_write(LOWSIDE1, false);
      hal::digital_write(LOWSIDE2, false);

      return false;
    }
    break;

  case TRACTIVE_SYSTEM_ENERGIZED:
    if (target_state == TRACTIVE_SYSTEM_ENABLED && ts_safe()) {
      current_state = TRACTIVE_SYSTEM_ENABLED;

      buzzer_active = true;

      hal::digital_write(LOWSIDE1, true);
      hal::digital_write(LOWSIDE2, true);

      // Get the inverter prepped
      drivetrain->set_enable(true);
      drivetrain->set_torque_limits(false);

      return true;
    } else {
      // Leave through drop_out() so a fault while HV may be present enters
      // TRACTIVE_SYSTEM_FAULT and keeps cooling pumps running.
      drop_out();
      if (target_state != TRACTIVE_SYSTEM_ENABLED)
        error_code |= ERR_BAD_TRANSITION;
      return false;
    }
    break;

  case TRACTIVE_SYSTEM_ENABLED:
    if (target_state == READY_TO_DRIVE && ts_safe()) {
      current_state = READY_TO_DRIVE;

      buzzer_active = false;

      hal::digital_write(LOWSIDE1, true);
      hal::digital_write(LOWSIDE2, true);

      // TODO: Make this torque limit easier to configure
      drivetrain->set_enable(true);
      drivetrain->set_torque_limits(true);

      return true;
    } else {
      // Entering ENABLED turned the inverter on; drop_out() disables it and
      // enters TRACTIVE_SYSTEM_FAULT (keeping pumps on) if HV may be present.
      drop_out();
      if (target_state != READY_TO_DRIVE)
        error_code |= ERR_BAD_TRANSITION;
      return false;
    }
    break;

  case READY_TO_DRIVE: // We want to be able to leave no matter what
    drivetrain->set_enable(false);
    drivetrain->set_torque_limits(false);

    buzzer_active = false;

    hal::digital_write(LOWSIDE1, false);
    hal::digital_write(LOWSIDE2, false);

    this->current_state = TRACTIVE_SYSTEM_DISABLED;
    return true;
    break;

  default:
    drivetrain->set_enable(false);
    drivetrain->set_torque_limits(false);

    buzzer_active = false;

    this->current_state = TRACTIVE_SYSTEM_DISABLED;
    return false;
    break;
  }
}

void VCU::update_bspd(uint16_t raw_relay, uint16_t raw_brake,
                      uint16_t raw_current) {
  board_inputs.bspd_relay = raw_relay;
  board_inputs.bspd_brake = raw_brake;
  board_inputs.bspd_current = raw_current;

  if (raw_relay > 800)
    bspd_ok_hs = false;
  else
    bspd_ok_hs = true;

  if (raw_brake > 800)
    bspd_brake_high = false;
  else
    bspd_brake_high = true;

  if (raw_current > 800)
    bspd_current_high = false;
  else
    bspd_current_high = true;
}

void VCU::update_board_inputs(uint16_t sdc_no, uint16_t sdc_common,
                              const uint16_t (&spare)[6]) {
  board_inputs.sdc_no = sdc_no;
  board_inputs.sdc_common = sdc_common;
  for (size_t i = 0; i < 6; i++)
    board_inputs.spare[i] = spare[i];
}

void VCU::update_dash_buttons(const can_message &frame) {
  ksu::can::dash_buttons m;
  if (!from_frame(frame, m))
    return;

  RTD_button_pressed = m.dash_button5status;

  // Traction control on/off, on the press
  const bool tc_button = m.dash_button6status;
  if (tc_button && !tc_button_was_down)
    traction.toggle();
  tc_button_was_down = tc_button;
}

void VCU::set_parameter(const can_message &frame) {
  ksu::can::vcu_set_parameter m;
  if (!from_frame(frame, m))
    return;

  switch (parameter(m.vcu_target_parameter)) {
  case POWER_LIMIT:
    set_power_limit(m.vcu_parameter_value);
    break;

  case TORQUE_LIMIT:
    // inverter->set_torque_limit(parameter_value);
    break;

  case SPEED_MODE:
    // Not real yet
    break;

  case SPEED_LIMIT:
    // Not real yet
    break;

  case INV_DISCHARGE_LIMIT:
    // inverter->set_current_limits(INVERTER_CHARGE_LIMIT, m.vcu_parameter_value);
    break;

  case TRACTION_MODE:
    traction.select(uint8_t(m.vcu_parameter_value));
    break;

  default:
    break;
  }
}

// A frame of one of ours into its Rx: whether it was good (an ID match, at
// least its length, and its CRC and counter if it's protected)
template <class M>
static bool receive(ksu::can::Rx<M> &rx, const can_message &f, uint32_t now) {
  return f.id == M::kId && f.is_extended == M::kExtended &&
         rx.on_frame(f.buf.byte, f.length, now) == ksu::can::Rx<M>::OK;
}

//
//// CAN stage
//
// Each bus is drained of everything that arrived since the last loop, so the
// safety data (IMD/BMS/precharge, inverter voltage) is never more than one
// loop old. Bounded by the queue size so a flooded bus can't stall the loop.
void VCU::update_acc_can() {
  for (size_t i = 0;
       i < CAN_RX_QUEUE_SIZE && acc_can->check_controller_message(); i++) {
    can_message msg_in = acc_can->get_controller_message();
    daq_can->send_controller_message(msg_in);

    switch (msg_in.id) {
    case ksu::can::acu_shutdown_status::kId:
      if (receive(in.acu, msg_in, now_ms))
        accumulator->update_acu_status(in.acu.msg);
      break;

    case ksu::can::precharge_status::kId:
      if (receive(in.precharge, msg_in, now_ms))
        accumulator->update_precharge_status(in.precharge.msg);
      break;

    case ksu::can::MSGID_0X6B1::kId:
      accumulator->update_pack_power(msg_in);
      break;

    case ksu::can::MSGID_0X1806E5F4::kId: // the BMS's limits for its charger
      charge_limit_heard.heard(now_ms);
      accumulator->update_charge_limits(msg_in);
      break;

    // We foward this to the inverter bus for the dash
    case ksu::can::MSGID_0X6B3::kId:
      inv_can->send_controller_message(msg_in);
      break;

    default:
      update_vehicle_sensors(msg_in);
      break;
    }
  }
}

void VCU::update_inv_can() {
  for (size_t i = 0;
       i < CAN_RX_QUEUE_SIZE && inv_can->check_controller_message(); i++) {
    can_message msg_in = inv_can->get_controller_message();
    daq_can->send_controller_message(msg_in);

    // The inverters' own frames first: they decode them, we see what changed
    const Drivetrain::Heard heard = drivetrain->on_frame(msg_in, now_ms);
    if (heard.feedback != Inverter::NOT_MINE) {
      Inverter &inv = drivetrain->inverter(heard.index);
      if (heard.feedback & Inverter::MOTOR_SPEED)
        motor_speed_heard[heard.index].heard(now_ms);
      // Traction control works off the rear axle's motor, if there is one
      if (&inv == drivetrain->rear_axle()) {
        if (heard.feedback & Inverter::MOTOR_SPEED)
          traction.motor_rpm(inv.get_motor_rpm(), now_ms);
        if (heard.feedback & Inverter::MOTOR_TORQUE)
          traction.motor_torque(float(inv.get_motor_torque()));
      }
      // The ACU's precharge reads the Cascadia's voltage frame
      if ((heard.feedback & Inverter::DC_VOLTAGE) &&
          drivetrain->drive(heard.index).inverter ==
              vehicle::InverterKind::CASCADIA_PM100)
        acc_can->send_controller_message(msg_in);
      continue;
    }

    switch (msg_in.id) {
    case ksu::can::dash_buttons::kId:
      update_dash_buttons(msg_in);
      break;

    case ksu::can::vcu_set_parameter::kId:
      set_parameter(msg_in);
      break;

    default:
      update_vehicle_sensors(msg_in);
      break;
    }
  }
}

// The DAQ bus is mostly outbound, the only thing we listen for on it is a
// tester doing a firmware update.
void VCU::update_daq_can(uint32_t now) {
  for (size_t i = 0;
       i < CAN_RX_QUEUE_SIZE && daq_can->check_controller_message(); i++) {
    can_message msg_in = daq_can->get_controller_message();

    if (updater && ota::Service::wants(msg_in))
      updater->on_frame(msg_in, now);
    else if (!msg_in.is_extended && links::stream_of(msg_in.id) >= 0) {
      // A module's command, its backup path: taken only if its stream is on
      // CAN (command_links.hpp)
      const auto s = links::Stream(links::stream_of(msg_in.id));
      if (links.admit_can(s, msg_in.buf.byte, msg_in.length, now))
        on_command(s, msg_in.buf.byte, msg_in.length, now);
    } else
      update_vehicle_sensors(msg_in);
  }
}

void VCU::update_links(uint32_t now) {
  links.receive(now, [&](links::Stream s, const uint8_t *d, uint8_t len) {
    on_command(s, d, len, now);
  });
}

void VCU::on_command(links::Stream s, const uint8_t *data, uint8_t len,
                     uint32_t now) {
  switch (s) {
  case links::PI_CEILING:
    pi.on_frame(data, len, now);
    break;
  case links::PI_MOTORS:
    pi.on_motor_frame(data, len, now, hub_positions());
    break;
  case links::DV_DRIVE:
    in.dv_command.on_frame(data, len, now);
    break;
  case links::DV_REGEN:
    in.dv_regen.on_frame(data, len, now);
    break;
  }
}

void VCU::send_daq(const can_message &msg) {
  daq_can->send_controller_message(msg);
  links.reply(msg.id, msg.buf.byte, msg.length);
}


void VCU::update_vehicle_sensors(const can_message &msg) {
  namespace can = ksu::can;
  switch (msg.id) {
  case can::vectornav_velocity::kId: {
    if (!receive(in.vn_velocity, msg, now_ms))
      break;
    const auto &m = in.vn_velocity.msg;
    const double north = m.vn_v_n, east = m.vn_v_e;
    traction.vectornav_velocity(float(north), float(east), now_ms);
    vn_speed = std::sqrt(north * north + east * east);
    break;
  }
  case can::vectornav_acceleration::kId: {
    can::vectornav_acceleration m;
    if (!from_frame(msg, m))
      break;
    traction.vectornav_accel(float(m.vn_accel_x));
    vn_accel = m.vn_accel_x;
    break;
  }
  // The AN1's brake line pressures (rwd_emrax's regen, docs/regen.md)
  case can::an1_front_brakepressure::kId: {
    can::an1_front_brakepressure m;
    if (from_frame(msg, m)) {
      brake_front_kpa = m.pressure_kPa;
      brake_pressure_heard.heard(now_ms);
    }
    break;
  }
  case can::an1_rear_brakepressure::kId: {
    can::an1_rear_brakepressure m;
    if (from_frame(msg, m)) {
      brake_rear_kpa = m.pressure_kPa;
      brake_rear_heard.heard(now_ms);
    }
    break;
  }
  // The four wheels' frames share a layout
  case can::an1_fl_wheelspeed::kId: {
    can::an1_fl_wheelspeed m;
    if (from_frame(msg, m))
      traction.wheel_rpm(0, float(m.wheel_rpm));
    break;
  }
  case can::an1_fr_wheelspeed::kId: {
    can::an1_fr_wheelspeed m;
    if (from_frame(msg, m))
      traction.wheel_rpm(1, float(m.wheel_rpm));
    break;
  }
  case can::an1_rl_wheelspeed::kId: {
    can::an1_rl_wheelspeed m;
    if (from_frame(msg, m))
      traction.wheel_rpm(2, float(m.wheel_rpm));
    break;
  }
  case can::an1_rr_wheelspeed::kId: {
    can::an1_rr_wheelspeed m;
    if (from_frame(msg, m))
      traction.wheel_rpm(3, float(m.wheel_rpm));
    break;
  }
  default:
    break;
  }
}

bool VCU::safe_to_program() {
  return (current_state == STARTUP ||
          current_state == TRACTIVE_SYSTEM_DISABLED) &&
         !drivetrain->any_enabled();
}

bool VCU::set_power_limit(uint32_t kw) {
  const bool parked = current_state != TRACTIVE_SYSTEM_ENABLED &&
                      current_state != READY_TO_DRIVE &&
                      !drivetrain->any_enabled();
  const double ceiling = drivetrain->peak_power_kw();
  if (!parked || kw > ceiling) {
    hal::log(parked ? "Power limit refused, over the motors' peak kW: "
                    : "Power limit refused, not parked: ");
    hal::log(long(kw));
    hal::logln("");
    return false;
  }
  const double limit = kw ? double(kw) : double(POWER_LIMIT_KW);
  drivetrain->set_power_limit_kw(limit);
  hal::log("Power limit kW: ");
  hal::log(long(limit));
  hal::logln(limit > POWER_LIMIT_KW ? " (OVER THE RULES' LIMIT: testing only)"
                                    : "");
  return true;
}

// One of ours as a frame, from its schedule (sealed if the spec protects it)
template <class M> static can_message frame(ksu::can::Tx<M> &tx) {
  can_message f;
  f.id = M::kId;
  f.is_extended = M::kExtended;
  f.length = tx.encode(f.buf.byte);
  return f;
}

void VCU::send_pedal_travel_message() {
  auto &m = out.pedals_travel.msg;
  m.vcu_apps1_travel = pedals->get_apps1_travel() * 100;
  m.vcu_apps2_travel = pedals->get_apps2_travel() * 100;
  m.vcu_bse_travel = pedals->get_brake_travel() * 100;
  daq_can->send_controller_message(frame(out.pedals_travel));
}

void VCU::send_pedal_raw_message(uint16_t raw_apps1, uint16_t raw_apps2,
                                 uint16_t raw_brake) {
  auto &m = out.pedal_readings.msg;
  m.apps_1_raw = raw_apps1;
  m.apps_2_raw = raw_apps2;
  m.bse_raw = raw_brake;
  daq_can->send_controller_message(frame(out.pedal_readings));
}

void VCU::send_steering_raw_message(uint16_t raw_steering) {
  auto &m = out.steering.msg;
  m.an1_uint12 = raw_steering;
  daq_can->send_controller_message(frame(out.steering));
}

void VCU::send_status_message() {
  auto &m = out.status.msg;
  m.vcu_accel_brake_implausible = pedals->get_apps_bse_fault_ok_low();
  m.vcu_accel_implausible = pedals->get_apps_fault_ok_low();
  m.vcu_brake_implausible = pedals->get_bse_fault_ok_low();
  m.vcu_brake_active = pedals->hydraulic_travel() > MINIMUM_BRAKE_FOR_RTD;
  m.vcu_bspd_brake_high = bspd_brake_high;
  m.vcu_bspd_current_high = bspd_current_high;
  m.vcu_bspd_ok_high = bspd_ok_hs;
  m.vcu_bms_ok_high = accumulator->get_bms_ok_hs();
  m.vcu_imd_ok_high = accumulator->get_imd_ok_hs();
  m.vcu_max_torque = drivetrain->torque_limit_nm();
  // Over 80 only while the test override is on (set_power_limit)
  const double power_kw = drivetrain->power_limit_kw();
  m.vcu_power_limit_kw =
      uint8_t(power_kw > 255 ? 255 : (power_kw > 0 ? power_kw : 0));
  m.vcu_statemachine_state = uint8_t(current_state);

  const can_message out_msg = frame(out.status);
  inv_can->send_controller_message(out_msg);
  acc_can->send_controller_message(out_msg);
  daq_can->send_controller_message(out_msg);
}

void VCU::send_firmware_status_message() {
  auto &m = out.board.msg;
  m.board_on_time_seconds = hal::millis() / 1000;
  m.firmware_version = AUTO_VERSION;
  m.firmware_is_dirty = FW_PROJECT_IS_DIRTY;
  m.firmware_on_main = FW_PROJECT_IS_MAIN_OR_MASTER;
  daq_can->send_controller_message(frame(out.board));
}

void VCU::send_board_readings_messages() {
  const BoardInputs &b = board_inputs;
  auto &one = out.board_safety.msg;
  one.vcu_bspd_fault_high = b.bspd_relay;
  one.vcu_bspd_hall_ok_high = b.bspd_current;
  one.vcu_bspd_bse_ok_high = b.bspd_brake;
  one.vcu_sdc_no = b.sdc_no;
  one.vcu_sdc_common = b.sdc_common;
  daq_can->send_controller_message(frame(out.board_safety));

  auto &two = out.board_spare.msg;
  two.vcu_ain_10 = b.spare[0];
  two.vcu_ain_11 = b.spare[1];
  two.vcu_ain_14 = b.spare[2];
  two.vcu_ain_15 = b.spare[3];
  two.vcu_ain_16 = b.spare[4];
  two.vcu_ain_17 = b.spare[5];
  daq_can->send_controller_message(frame(out.board_spare));
}

void VCU::send_power_tracking_message() {
  auto &m = out.power.msg;
  m.vcu_lifetime_distance = drivetrain->distance_m();
  m.vcu_lifetime_ontime = hal::millis() / 1000;
  daq_can->send_controller_message(frame(out.power));
}

// km/kWh is m/Wh. Under 0.01 Wh (36 W for a second) there's no efficiency to
// speak of: regen, or standing still
static double km_per_kwh(double m, double wh) { return wh > 0.01 ? m / wh : 0; }

void VCU::send_distance_tracker_message() {
  const double m_now = drivetrain->distance_m();
  const double wh_now = accumulator->get_consumed_wh();
  auto &m = out.distance.msg;
  m.vcu_motor_energy_wh = wh_now;
  m.vcu_motor_distance_meters = m_now;
  m.vcu_motor_efficiency_kmkwh = km_per_kwh(m_now, wh_now);
  m.vcu_motor_efficiency_instantaneous =
      km_per_kwh(m_now - distance_sent_m, wh_now - energy_sent_wh);
  distance_sent_m = m_now;
  energy_sent_wh = wh_now;
  daq_can->send_controller_message(frame(out.distance));
}

void VCU::send_pedal_settings_messages() {
  const Pedals::Calibration &c = pedals->calibration();
  auto &m = out.pedal_settings.msg;
  m.vcu_apps1_start = c.apps1_start;
  m.vcu_apps1_end = c.apps1_end;
  m.vcu_apps1_high_fault = c.apps1_high_fault;
  m.vcu_apps2_start = c.apps2_start;
  m.vcu_apps2_end = c.apps2_end;
  m.vcu_apps2_high_fault = c.apps2_high_fault;
  m.vcu_brake_start = c.brake_start;
  m.vcu_brake_end = c.brake_end;
  m.vcu_bse_high_fault = c.bse_high_fault;
  m.vcu_apps_low_fault = c.apps_low_fault;
  m.vcu_bse_low_fault = c.bse_low_fault;
  // The group picks which of them a frame carries
  for (uint8_t group = 0; group < 4; group++) {
    m.vcu_pedal_settings_group = group;
    daq_can->send_controller_message(frame(out.pedal_settings));
  }
}

void VCU::send_pi_status_message() {
  // 0xFFFF (6553.5) is "no ceiling": keep a real one below it
  auto nm = [](double v) { return v < 0 ? 0 : v > 6553.4 ? 6553.4 : v; };
  const double ceiling = pi.ceiling();
  auto &m = out.pi_status.msg;
  m.vcu_pi_mode = uint8_t(pi.get_mode());
  m.vcu_pi_reason = uint8_t(pi.get_reason());
  m.vcu_pi_rejected_frames = pi.rejected_frames();
  m.vcu_pi_driver_torque = nm(driver_nm);
  m.vcu_pi_torque_sent = nm(torque_nm);
  m.vcu_pi_ceiling = ceiling < 0 ? 6553.5 : nm(ceiling);
  send_daq(frame(out.pi_status));
}

uint8_t VCU::hub_positions() const {
  uint8_t positions = 0;
  for (size_t i = 0; i < drivetrain->count(); i++) {
    const auto p = size_t(drivetrain->drive(i).position);
    if (p < pi_frame::MOTORS)
      positions |= uint8_t(1u << p);
  }
  return positions;
}


void VCU::send_motor_torque_message() {
  double motor[pi_frame::MOTORS] = {};
  for (size_t i = 0; i < drivetrain->count(); i++) {
    const auto p = size_t(drivetrain->drive(i).position);
    if (p < pi_frame::MOTORS)
      motor[p] = drivetrain->motor_torque(i);
    // The rear axle's motor (the EMRAX): half its torque in each rear slot,
    // as dv_regen_command asks of it (docs/regen.md, "rwd_emrax")
    else if (drivetrain->drive(i).position == vehicle::Position::REAR_AXLE)
      motor[2] = motor[3] = drivetrain->motor_torque(i) / 2;
  }
  // The codec saturates out of range values, and sends NaN as 0
  auto &m = out.motor_torque.msg;
  m.vcu_motor_torque_fl = motor[0];
  m.vcu_motor_torque_fr = motor[1];
  m.vcu_motor_torque_rl = motor[2];
  m.vcu_motor_torque_rr = motor[3];
  send_daq(frame(out.motor_torque));
}

void VCU::send_traction_control_message() {
  // The codec saturates out of range values, and sends NaN as 0
  const uint8_t reasons = traction.reasons();
  auto &m = out.traction.msg;
  m.vcu_tc_selected = traction.selected();
  m.vcu_tc_active = traction.active();
  m.vcu_tc_no_vectornav = reasons & TractionControl::TC_NO_VECTORNAV;
  m.vcu_tc_no_motor_speed = reasons & TractionControl::TC_NO_MOTOR_SPEED;
  m.vcu_tc_gear_ratio_fault = reasons & TractionControl::TC_GEAR_RATIO;
  m.vcu_tc_waiting_for_lift = reasons & TractionControl::TC_WAITING_FOR_LIFT;
  m.vcu_tc_slip = traction.slip();
  m.vcu_tc_speed = traction.speed();
  m.vcu_tc_scale = traction.scale();
  m.vcu_tc_grip = traction.grip();
  daq_can->send_controller_message(frame(out.traction));
}

void VCU::send_dv_status_message() {
  auto &m = out.dv_status.msg;
  const dv::Mission mission = driverless.mission() != dv::Mission::NONE
                                  ? driverless.mission()
                                  : dv_hardware.mission;
  m.vcu_dv_state = uint8_t(dv_out.status);
  m.vcu_dv_mission = uint8_t(mission);
  m.vcu_dv_reason = uint8_t(driverless.reason());
  m.vcu_dv_relay_closed = dv_out.close_relay;
  m.vcu_dv_stack_drives = dv_out.stack_drives;
  m.vcu_dv_hold_brakes = dv_out.hold_brakes;
  m.vcu_dv_ebs = uint8_t(dv_hardware.ebs);
  m.vcu_dv_dsms = dv_hardware.dsms_on;
  m.vcu_dv_remote_stop = dv_hardware.remote_stop;
  m.vcu_dv_go = dv_hardware.go;
  m.vcu_dv_stack_alive = in.dv_command.valid(now_ms);
  // The stack's reason for the Emergency it asked for, or for the abort that
  // holds the relay open before it ever closed
  m.vcu_dv_abort_reason = uint8_t(driverless.abort_holds_relay()
                                      ? driverless.held_reason()
                                      : driverless.abort_reason());
  m.vcu_dv_abort_held = driverless.abort_holds_relay();
  m.vcu_dv_rejected_frames = in.dv_command.bad_frames();
  send_daq(frame(out.dv_status));
}

void VCU::send_dv_actuators_message() {
  auto clamp = [](double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
  };
  const auto &cmd = in.dv_command.msg;
  auto &m = out.dv_actuators.msg;
  m.vcu_dv_steering_enable = dv_out.stack_drives;
  m.vcu_dv_steering_target =
      dv_out.stack_drives ? clamp(cmd.dv_steering_angle, -dv::STEER_LIMIT_DEG,
                                  dv::STEER_LIMIT_DEG)
                          : 0.0;
  // The stack's pressure while it drives, at least the hold's once it has
  // asked for Finished (#543: a weak brake mustn't leave the car creeping)
  const double stack_bar =
      dv_out.brake_floor && cmd.dv_brake_pressure < dv::HOLD_BRAKE_BAR
          ? dv::HOLD_BRAKE_BAR
          : cmd.dv_brake_pressure;
  m.vcu_dv_brake_target = dv_out.stack_drives ? stack_bar
                          : dv_out.hold_brakes ? dv::HOLD_BRAKE_BAR
                                               : 0.0;
  inv_can->send_controller_message(frame(out.dv_actuators));
}

bool VCU::motors_stopped() const {
  if (drivetrain->count() == 0)
    return false;
  for (size_t i = 0; i < drivetrain->count(); i++) {
    if (!motor_speed_heard[i].fresh(now_ms, MOTOR_SPEED_STALE_MS))
      return false;
    const double rpm = drivetrain->inverter(i).get_motor_rpm();
    const double wheel_ms = (rpm < 0 ? -rpm : rpm) /
                            drivetrain->drive(i).gear_ratio *
                            WHEEL_CIRCUMFRANCE_M / 60;
    if (!(wheel_ms < dv::STANDSTILL_SPEED_MS))
      return false;
  }
  return true;
}

double VCU::dv_regen_request(size_t i) const {
  const auto &m = in.dv_regen.msg;
  double nm = 0;
  switch (drivetrain->drive(i).position) {
  case vehicle::Position::FL: nm = m.dv_regen_fl; break;
  case vehicle::Position::FR: nm = m.dv_regen_fr; break;
  case vehicle::Position::RL: nm = m.dv_regen_rl; break;
  case vehicle::Position::RR: nm = m.dv_regen_rr; break;
  // The rear axle's motor (the EMRAX, docs/regen.md "rwd_emrax"): the two
  // rear slots together, at its shaft
  case vehicle::Position::REAR_AXLE:
    nm = (m.dv_regen_rl > 0 ? m.dv_regen_rl : 0) +
         (m.dv_regen_rr > 0 ? m.dv_regen_rr : 0);
    break;
  default: return 0;
  }
  return nm > 0 ? nm : 0; // and NaN
}

double VCU::dv_torque_request() const {
  const double nm = in.dv_command.msg.dv_torque_request;
  const double most = drivetrain->max_request();
  return nm < 0 ? 0 : (nm > most ? most : nm);
}

void VCU::send_command_links_message() {
  auto &m = out.command_links.msg;
  m.vcu_link_pi_ceiling_source = links.arbiter(links::PI_CEILING).source();
  m.vcu_link_pi_motor_source = links.arbiter(links::PI_MOTORS).source();
  m.vcu_link_dv_drive_source = links.arbiter(links::DV_DRIVE).source();
  m.vcu_link_dv_regen_source = links.arbiter(links::DV_REGEN).source();
  m.vcu_link_cm5_up = links.up(links::CM5, now_ms);
  m.vcu_link_orin_up = links.up(links::ORIN, now_ms);
  m.vcu_link_switches = links.switches();
  m.vcu_link_cm5_bad = links.bad_packets(links::CM5);
  m.vcu_link_orin_bad = links.bad_packets(links::ORIN);
  m.vcu_link_misrouted = links.misrouted_frames();
  m.vcu_link_dropped = links.dropped_packets();
  m.vcu_link_rejected = links.rejected_frames();
  send_daq(frame(out.command_links));
}
