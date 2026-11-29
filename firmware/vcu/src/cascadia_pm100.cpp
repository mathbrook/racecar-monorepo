#include "cascadia_pm100.hpp"
#include "parameters.hpp"

#include <cmath>

#if VEHICLE_HAS_CASCADIA

CascadiaPM100::CascadiaPM100(bool spin_direction, canMan *can, canMan *daq,
                             float over_power_decay_factor)
    : Inverter(spin_direction, GEAR_RATIO),
      over_power_decay_factor(over_power_decay_factor), can(can), daq(daq) {}

uint8_t CascadiaPM100::on_frame(const can_message &msg) {
  namespace can = ksu::can;
  switch (msg.id) {
  case can::M165_Motor_Position_Info::kId: {
    can::M165_Motor_Position_Info m;
    if (!from_frame(msg, m))
      return NOT_MINE;
    motor_rpm = m.INV_Motor_Speed;
    return MOTOR_SPEED;
  }

  case can::M166_Current_Info::kId: {
    can::M166_Current_Info m;
    if (!from_frame(msg, m))
      return NOT_MINE;
    new_dc_current(m.INV_DC_Bus_Current);
    return DC_CURRENT;
  }

  case can::M167_Voltage_Info::kId: {
    can::M167_Voltage_Info m;
    if (!from_frame(msg, m))
      return NOT_MINE;
    bus_voltage = m.INV_DC_Bus_Voltage;
    return DC_VOLTAGE;
  }

  case can::M172_Torque_And_Timer_Info::kId: {
    can::M172_Torque_And_Timer_Info m;
    if (!from_frame(msg, m))
      return NOT_MINE;
    motor_torque = m.INV_Torque_Feedback;
    return MOTOR_TORQUE;
  }

  default:
    return NOT_MINE;
  }
}

void CascadiaPM100::send(const can_message &out_msg) {
  can->send_controller_message(out_msg);
  daq->send_controller_message(out_msg);
}

void CascadiaPM100::set_current_limits(uint16_t charge_limit,
                                       uint16_t discharge_limit) {
  ksu::can::BMS_Current_Limit m;
  m.BMS_Max_Charge_Current = charge_limit;
  m.BMS_Max_Discharge_Current = discharge_limit;
  send(to_frame(m));
}

// The command, with what every one of them carries
ksu::can::M192_Command_Message CascadiaPM100::command() const {
  ksu::can::M192_Command_Message m;
  m.VCU_INV_Direction_Command = spin_forward;
  m.VCU_INV_Inverter_Discharge = inverter_discharge;
  m.VCU_INV_Inverter_Enable = inverter_enable;
  return m;
}

void CascadiaPM100::ping() {
  send(to_frame(command())); // no torque, no limit, no speed
}

void CascadiaPM100::send_clear_faults() {
  ksu::can::M193_Read_Write_Param_Command m;
  m.VCU_INV_Parameter_Address = 0x0014;
  m.VCU_INV_Parameter_RW_Command = 1;
  m.VCU_INV_Parameter_Data = 0;
  send(to_frame(m));
}

// The torque command's resolution, N m. Commands round toward zero to it: the
// codec rounds to nearest, which could put a torque the VCU limited (power,
// the driver's request) up to half a step over that limit
static double toward_zero(double nm) {
  constexpr double step = 0.1;
  return std::trunc(nm / step) * step;
}

void CascadiaPM100::send_torque(double torque_target) {
  auto m = command();
  m.VCU_INV_Torque_Command = toward_zero(torque_target);
  m.VCU_INV_Torque_Limit_Command = toward_zero(torque_limit_nm);
  send(to_frame(m));
}

void CascadiaPM100::command_speed(int16_t speed_request) {
  auto m = command();
  m.VCU_INV_Torque_Limit_Command = toward_zero(torque_limit_nm);
  m.VCU_INV_Speed_Command = speed_request;
  m.VCU_INV_Speed_Mode_Enable = speed_mode;
  send(to_frame(m));
}

#endif // VEHICLE_HAS_CASCADIA
