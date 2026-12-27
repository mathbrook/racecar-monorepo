#pragma once
#include <can_tools.hpp>
#include <ksu_can.hpp>
#include <cstdint>

#include "accumulator.hpp"
#include "command_links.hpp"
#include "driverless.hpp"
#include "drivetrain.hpp"
#include "freshness.hpp"
#include "inverter.hpp"
#include "pedal_handeler.hpp"
#include "periodic.hpp"
#include "pi_supervisor.hpp"
#include "traction_control.hpp"

namespace ota {
class Service;
}

enum state {
  STARTUP = 0,                   // VCU is powering on
  TRACTIVE_SYSTEM_DISABLED = 1,  // GLV is on, but not TSV
  TRACTIVE_SYSTEM_ENERGIZED = 2, // TSV is up, but RTD button isn't pressed
  TRACTIVE_SYSTEM_ENABLED = 3,   // Enable everything required to go fast
  READY_TO_DRIVE = 4,            // Try not to hit a curb plz
  // 5 and 6 were LAUNCH_WAIT and LAUNCH, stubs that never ran. A launch is
  // now traction control from a standstill (traction_control.hpp)
  // Something's wrong (IMD or BMS tripped, the ACU or inverter gone quiet)
  // and there may still be high voltage: no torque, no ready to drive, and
  // fault_code() says why. Until it clears or the voltage is gone.
  TRACTIVE_SYSTEM_FAULT = 7,
};

// fault_code() bits: why the tractive system can't be trusted
enum fault : uint8_t {
  FAULT_ACU_SILENT = 1 << 0,      // ACU status or precharge not heard lately
  FAULT_INVERTER_SILENT = 1 << 1, // inverter voltage not heard lately
  FAULT_IMD = 1 << 2,
  FAULT_BMS = 1 << 3,
};

// Extra bits in error_code() (above FAULT_*) explaining why a state transition
// was refused or dropped out
enum transition_error : uint16_t {
  ERR_PRECHARGE = 1 << 4,
  ERR_LOW_VOLTAGE = 1 << 5,
  ERR_BAD_TRANSITION = 1 << 6,
};

// TODO: Make this neatly documented somewhere in the readme or something, and
// add some guys to adjust the pedal settings and maybe use a negative value for
// persistant save or not? Anyways add more shit to this
enum parameter {
  POWER_LIMIT = 0,         // In KW
  TORQUE_LIMIT = 1,        // In Nm
  SPEED_MODE = 2,          // Boolean
  SPEED_LIMIT = 3,         // In some speed unit?
  INV_DISCHARGE_LIMIT = 4, // Need to find unit for this
  LAUNCH_MODE = 5,         // Retired: launches are TRACTION_MODE's job
  TRACTION_MODE = 6,       // TractionControl::mode: 0 off, 1 slip, 2 grip map
};

// The VCU's analog senses that are only reported, raw Teensy counts
// (docs/hardware.md): the BSPD's three are update_bspd's
struct BoardInputs {
  uint16_t bspd_relay = 0, bspd_brake = 0, bspd_current = 0;
  uint16_t sdc_no = 0, sdc_common = 0;
  uint16_t spare[6] = {}; // A10, A11, A14-A17
};

class VCU {
private:
  state current_state = STARTUP;

  uint32_t now_ms = 0;
  // Ours that it listens for, each fresh for the spec's stale_after
  // (protocols/can messages.yaml). ts_safe() only trusts the ACU's and
  // precharge's status while they keep arriving; the inverters' is the
  // drivetrain's (SAFETY_DATA_TIMEOUT_MS, the vendor's frames)
  struct Inbox {
    ksu::can::Rx<ksu::can::acu_shutdown_status> acu;
    ksu::can::Rx<ksu::can::precharge_status> precharge;
    // VectorNav's speed, for the split by axle load and regen
    ksu::can::Rx<ksu::can::vectornav_velocity> vn_velocity;
    // The autonomy stack's drive request (driverless.hpp)
    ksu::can::Rx<ksu::can::dv_drive_command> dv_command;
    // ...and the regen it asks of each hub motor (docs/regen.md, "Driverless")
    ksu::can::Rx<ksu::can::dv_regen_command> dv_regen;
  } in;
  uint8_t torque_mode = 0; // Legacy

  uint16_t error_code = 0; // Bitmask (FAULT_* | ERR_*) of the last failed transition/dropout
  uint16_t ts_error_bits();
  bool buzzer_active = false;
  bool RTD_button_pressed = false;
  // ENABLED or READY_TO_DRIVE was entered by Go, not the RTD button
  bool rtd_by_go = false;
  bool bspd_ok_hs = false;
  bool bspd_brake_high = false;
  bool bspd_current_high = false;
  // The board's analog senses as read, for vcu_board_readings_one/two
  BoardInputs board_inputs;
  // Distance and energy at the last vcu_distance_tracker_motor, for the
  // efficiency over the last second
  double distance_sent_m = 0, energy_sent_wh = 0;

  bool tc_button_was_down = false;
  double driver_nm = 0; // the pedal map's request this pass
  // VectorNav's speed and forward acceleration, for the split by axle load
  double vn_speed = 0, vn_accel = 0;
  double torque_nm = 0; // after traction control and the Pi's ceiling
  // What the VCU would send without the Pi (after traction control): what
  // the Pi's per-motor torques add up to at most
  double local_nm = 0;
  // Regen (docs/regen.md): the BMS's charge limit heard, and the share of
  // the most regen asked for this pass (0..1, after the speed rule)
  Freshness charge_limit_heard;
  double regen_share = 0;
  // rwd_emrax: the brake pedal's regen on top of the hydraulics this pass, N m
  // at the EMRAX (0 or more; docs/regen.md, "rwd_emrax")
  double pedal_rear_regen_nm = 0;
  // The AN1's brake line pressures (0x384 front, 0x385 rear), kPa, and when
  // each was last heard: rwd_emrax's regen is sized on them
  Freshness brake_pressure_heard, brake_rear_heard;
  double brake_front_kpa = 0, brake_rear_kpa = 0;
  // The stack's regen this pass, per drive, at the motor (0 or more), and
  // whether it asks for any: only while it drives and its frame is valid
  double dv_regen_nm[Drivetrain::MAX_DRIVES] = {};
  bool dv_regen_on = false;
  // EV.3.3.3's speed rule this pass, 0..1
  double regen_fade = 0;

  // The inverters' frames: their rates are the vendor's (protocols/can devices)
  Periodic timer_10hz = Periodic(100);     // Used for inverter ping
  Periodic timer_10hz_2 = Periodic(100);   // Used for inverter current limit
  Periodic timer_200hz = Periodic(5);      // Used for inverter command message

  // Ours, each on the schedule the spec gives it (protocols/can messages.yaml's
  // every), and holding the message it sends
  struct Outbox {
    ksu::can::Tx<ksu::can::vcu_status> status;
    ksu::can::Tx<ksu::can::vcu_board_data> board;
    ksu::can::Tx<ksu::can::vcu_board_readings_one> board_safety;
    ksu::can::Tx<ksu::can::vcu_board_readings_two> board_spare;
    ksu::can::Tx<ksu::can::vcu_distance_tracker_motor> distance;
    ksu::can::Tx<ksu::can::vcu_pedal_threshold_settings> pedal_settings;
    ksu::can::Tx<ksu::can::vcu_pedals_travel> pedals_travel;
    ksu::can::Tx<ksu::can::vcu_pedal_readings> pedal_readings;
    ksu::can::Tx<ksu::can::an1_steeringpot> steering;
    ksu::can::Tx<ksu::can::vcu_lifetime_distance_and_ontime> power;
    ksu::can::Tx<ksu::can::vcu_traction_control> traction;
    ksu::can::Tx<ksu::can::vcu_pi_status> pi_status;
    ksu::can::Tx<ksu::can::vcu_motor_torque_commands> motor_torque;
    ksu::can::Tx<ksu::can::vcu_dv_status> dv_status;
    ksu::can::Tx<ksu::can::vcu_dv_actuators> dv_actuators;
    ksu::can::Tx<ksu::can::vcu_command_links> command_links;
  } out;

  state state_last_tick = STARTUP; // To spot transitions in tick()
  uint32_t state_entered_ms = 0;

  ota::Service *updater = nullptr; // Firmware update over the DAQ bus

public:
  Pedals *pedals;
  Drivetrain *drivetrain;
  Accumulator *accumulator;
  TractionControl traction;
  PiSupervisor pi;
  // The Driverless System Status (docs/driverless.md). `dv_hardware`: its
  // inputs that aren't on CAN yet (the DSMS, the mission switch, the EBS and
  // DSB, the remote stop, the steering), set by the board or the sim; tick()
  // fills in the rest (the stack, the TS, the standstill) and keeps the
  // outputs in `dv_out`
  dv::DriverlessSystem driverless;
  dv::Inputs dv_hardware;
  dv::Outputs dv_out;

  canMan *acc_can;
  canMan *inv_can;
  canMan *daq_can;
  // The modules' command streams: their on-board links (none attached: CAN
  // only, as the current car) and which source each is taken from
  // (command_links.hpp, docs/onboard-link.md)
  links::CommandLinks links;

  VCU(Pedals *pedals, Drivetrain *drivetrain, Accumulator *accumulator,
      canMan *acc_can, canMan *inv_can, canMan *daq_can);

  inline void init_state_machine() { this->current_state = STARTUP; }

  // Pin setup + defaults, called once from setup()
  void begin();
  // One pass of the main loop (CAN, periodic messages, state machine), with
  // the sensor readings already pushed into pedals/update_bspd
  void tick(uint32_t now);

  inline state get_current_state() { return this->current_state; }
  inline uint16_t get_error_code() { return this->error_code; }
  inline bool get_buzzer_state() { return this->buzzer_active; }
  inline bool get_bspd_ok_hs() { return this->bspd_ok_hs; }
  inline bool get_rtd_fella() { return this->RTD_button_pressed; }

  bool set_state(state target_state);
  bool try_ts_energized();
  bool try_ts_enabled();
  // Everything's fine for the tractive system to be (or go) live. No side
  // effects.
  bool ts_safe();
  // The ACU and inverter are still talking: their last status is recent
  // enough to go on
  bool safety_data_fresh();
  // FAULT_* bits for what's wrong now, 0 if nothing is
  uint8_t fault_code();
  // There may be high voltage outside the accumulator: the inverter says so,
  // or isn't saying anything
  bool hv_maybe_present();
  // Leave a live state because ts_safe() failed: to TRACTIVE_SYSTEM_FAULT if
  // that's a fault and there may still be high voltage, else back to
  // TRACTIVE_SYSTEM_DISABLED
  void drop_out();
  // Ready to drive (or its buzzer) taken back to TRACTIVE_SYSTEM_ENERGIZED:
  // inverter off, the TS still live
  void leave_ready_to_drive();

  void update_acc_can();
  void update_inv_can();
  // Frames traction control needs that could come on any bus (VectorNav,
  // wheel speed nodes)
  void update_vehicle_sensors(const can_message &msg);
  void update_daq_can(uint32_t now);
  // The on-board links' packets (before the DAQ bus, each pass)
  void update_links(uint32_t now);
  // A command frame its stream's arbiter took, to its receiver
  void on_command(links::Stream s, const uint8_t *data, uint8_t len,
                  uint32_t now);
  // A frame of ours on the DAQ bus, and to the links that want it
  void send_daq(const can_message &msg);
  void send_command_links_message();

  // OTA is optional, the VCU runs the same without it
  inline void attach_updater(ota::Service *service) { updater = service; }
  // Parked: no tractive system and the inverter can't make torque
  bool safe_to_program();

  void set_parameter(const can_message &frame);
  // The power limit for all the motors together, kW: POWER_LIMIT_KW at
  // every power-up. Over CAN (vcu_set_parameter POWER_LIMIT) it can be set
  // anywhere from 1 kW to the motors' summed peak power, for testing the
  // car past the rules' 80 kW (EV.3.3.1: never at competition); 0 puts it
  // back. Only while parked, and it's refused otherwise. True if taken
  bool set_power_limit(uint32_t kw);
  double power_limit_kw() { return drivetrain->power_limit_kw(); }
  void update_dash_buttons(const can_message &frame);
  void update_bspd(uint16_t raw_relay, uint16_t raw_brake,
                   uint16_t raw_current);
  // The SDC and spare inputs, read less often than the BSPD's (main.cpp)
  void update_board_inputs(uint16_t sdc_no, uint16_t sdc_common,
                           const uint16_t (&spare)[6]);

  void send_status_message();
  void send_pedal_raw_message(uint16_t raw_apps1, uint16_t raw_apps2,
                              uint16_t raw_brake);
  void send_steering_raw_message(uint16_t raw_steering);
  void send_pedal_travel_message();
  void send_firmware_status_message();
  void send_board_readings_messages();
  void send_traction_control_message();
  void send_pi_status_message();
  void send_dv_status_message();
  // The actuators' commands: the stack's while it drives, the VCU's hold
  // before that, nothing otherwise (docs/driverless.md)
  void send_dv_actuators_message();
  // dv_drive_command's torque, held to the drivetrain's most (its units)
  double dv_torque_request() const;
  // dv_regen_command's regen for drive i's position, N m at the motor, 0 or
  // more (0 for a drive with no hub position: the EMRAX)
  double dv_regen_request(size_t i) const;
  // The Driverless System's standstill while the VectorNav is quiet (#543):
  // every motor's speed heard within MOTOR_SPEED_STALE_MS, each under
  // dv::STANDSTILL_SPEED_MS at its wheel
  bool motors_stopped() const;
  static constexpr uint32_t MOTOR_SPEED_STALE_MS = 100;
  Freshness motor_speed_heard[Drivetrain::MAX_DRIVES];
  // The hub cars: what each motor was sent (vcu_motor_torque_commands)
  void send_motor_torque_message();
  // Which of FL, FR, RL, RR the car has: bit n for vehicle::Position n
  uint8_t hub_positions() const;

  void send_power_tracking_message();
  void send_distance_tracker_message();
  // All four groups of vcu_pedal_threshold_settings
  void send_pedal_settings_messages();
};
