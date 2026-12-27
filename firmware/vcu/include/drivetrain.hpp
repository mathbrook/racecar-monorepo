#pragma once
// Every motor's inverter, as one thing the VCU drives (docs/vehicles.md).
// On rwd_emrax that's the one Cascadia and nothing changes; on the hub
// motor cars, several.
//
// The torque request is in the drivetrain's own units, max_request() at
// full pedal: N m at the motor on rwd_emrax (as it always was, so traction
// control and the Pi's ceiling are unchanged), N m at the wheels, all of
// them together, on the hub cars.
//
// The 80 kW limit: on rwd_emrax, the Cascadia's own loop on its measured
// power, as it always was. On the hub cars, one loop on all the inverters'
// measured power together (power_loop.hpp); when it binds, every motor's
// torque is scaled by the same factor, so the split stands and the power
// goes wherever the split puts the torque. Each inverter's DC current limit
// (the pack's discharge limit, or the power limit over the pack voltage)
// follows its share of the commanded power, so the inverters themselves
// also hold the total.
#include <stddef.h>
#include <stdint.h>

#include "freshness.hpp"
#include "inverter.hpp"
#include "power_loop.hpp"
#include "torque_split.hpp"
#include "vehicle.hpp"

class Drivetrain {
public:
  static constexpr size_t MAX_DRIVES = 4;

  // inverters[i] drives drives[i]
  Drivetrain(Inverter *const *inverters, const vehicle::Drive *drives,
             size_t count);

  // A frame from the inverters' bus. Which inverter it was, if any
  struct Heard {
    uint8_t feedback; // Inverter::feedback bits, NOT_MINE if nobody's
    size_t index;
  };
  Heard on_frame(const can_message &msg, uint32_t now_ms);

  // Each inverter's DC voltage heard within timeout_ms
  bool all_heard(uint32_t now_ms, uint32_t timeout_ms) const;
  // The lowest DC voltage any of them reports (all precharged?) and the
  // highest (any of it live?)
  double min_bus_voltage();
  double max_bus_voltage();

  void set_enable(bool enable);
  bool any_enabled();
  // Torque limits on (each motor's own) or off; on the hub motors the same
  // as their regen limits
  void set_torque_limits(bool on);
  // For the status frame: the first drive's
  uint8_t torque_limit_nm();
  // The total, for all the motors together
  void set_power_limit_kw(double total_kw);
  double power_limit_kw() const { return limit_kw; }
  // The motors' peak powers added up: the most the power limit may be set
  // to. POWER_LIMIT_KW if any motor's isn't known
  double peak_power_kw() const;
  // On the hub cars: the share of the open-loop power cap the total's loop
  // allows now (rwd_emrax: the Cascadia's get_power_trim)
  double power_trim() const { return total_power.trim(); }
  // The power limit over the pack voltage, each inverter its share (in ready
  // to drive). The charge (regen) limit: `charge_limit` on rwd_emrax; on the
  // hub cars the BMS's (set_regen_limits), each inverter its share
  void set_current_limits(uint16_t charge_limit, float pack_voltage);
  // Regen's limits: the BMS's charge current limit (A; 0 for none allowed,
  // as when it's not heard), the pack voltage it's at, and the DC bus
  // voltage regen fades out to (REGEN_BUS_V_MAX, or the BMS's maximum pack
  // voltage if that's lower)
  void set_regen_limits(double charge_limit_a, double pack_voltage,
                        double bus_v_max);
  // A fixed pack discharge limit, amps, shared the same way
  void set_current_limit_amps(uint16_t charge_limit, uint16_t discharge_limit);

  void begin();
  void ping();
  void send_clear_faults();
  void regulate_power(uint32_t now_ms);

  // Full pedal, in the drivetrain's units (above)
  double max_request();
  // ...at its most: every motor's torque limit, standing still. What a
  // request can never be over, whatever the inverters say now
  double full_scale() const;
  // Full regen, the same way: what the regen-capable motors can take back
  // at the wheels (positive)
  double max_regen_request();
  // The driver's (or traction control's, or the Pi's) request, in those
  // units, out to the motors: on the hub cars split by torque_split.
  // Negative is regen (docs/regen.md): split the same way, by axle load
  // under braking, then held to the BMS's charge limit and under 600 V, and
  // backed off on any wheel slipping. now_ms: for the slip filter
  void command(double request, uint32_t now_ms);
  // The hub cars, the Pi in control with per-motor torques
  // (pi_supervisor.hpp): pi_motor_nm[i] for drive i, at its motor's shaft.
  // Drive only (negative is 0), each held to what its motor can give at its
  // speed, and all of them together at the wheels to max_total (the
  // driver's request, EV.3.1.3); then the power limit as for command()
  void command_motors(const double *pi_motor_nm, double max_total,
                      uint32_t now_ms);
  // The stack's regen (docs/regen.md, "Driverless"): asked_motor_nm[i] for
  // drive i, at its motor's shaft, generating (0 or more; what dv_regen_command
  // asks of its position). The VCU only bounds it, the split is the stack's:
  // each motor times `fade` (EV.3.3.3's speed rule, 0..1), held to what it
  // can take back at its speed (its inverter's regen limit: none on the
  // Cascadia); then the BMS's charge limit and the pack voltage, all alike,
  // and each wheel's slip, as for the pedal's; then the rear axle's regen to
  // no more than the hydraulic bias's rear share of it (set_brake_bias), so
  // regen never moves the braking rearward
  void command_regen(const double *asked_motor_nm, double fade,
                     uint32_t now_ms);
  // The hydraulics' front share of the brake torque (vehicle::THIS's)
  void set_brake_bias(double front) { brake_bias_front = front; }
  // The Cascadia regenerates (vehicle::THIS.rear_axle_regen: rwd_emrax
  // only), its regen held against the hydraulics (set_hydraulic_brake) and
  // the deceleration (set_motion)
  void set_rear_axle_regen(bool on) { rear_axle_regen = on; }
  // The hydraulic brakes' torque now on each axle, N m at the wheels: the
  // stack's pressure in Driverless Mode, the AN1's line pressures otherwise
  void set_hydraulic_brake(double front_nm, double rear_nm) {
    hydraulic_front_nm = front_nm > 0 ? front_nm : 0; // and NaN
    hydraulic_rear_nm = rear_nm > 0 ? rear_nm : 0;
  }
  // The most regen the rear axle may add (N m at the wheels) to hydraulics
  // of front_nm and rear_nm, decelerating at decel_ms2: the rear's share of
  // all of it at most s = car_model::ideal_rear_share(decel) less
  // REGEN_REAR_SHARE_MARGIN, (s (F + R) - R) / (1 - s). 0 once the
  // hydraulics alone are at s
  static double rear_regen_room(double front_nm, double rear_nm,
                                double decel_ms2);
  // What the last command put on all the wheels together, N m (hub cars)
  double total_wheel_torque() const;
  // ...and on drive i's motor
  double motor_torque(size_t i) const { return motor_nm[i]; }
  // Forget the last command's torques (leaving READY_TO_DRIVE): what the VCU
  // reports it gives (vcu_motor_torque_commands) is 0 once it gives nothing,
  // not the last regen or drive it sent
  void clear_commands() {
    for (size_t i = 0; i < MAX_DRIVES; i++)
      wheel[i] = motor_nm[i] = 0;
  }
  // For the split by axle load: speed (m/s) and acceleration (m/s^2)
  void set_motion(double vx, double ax);
  void set_split(torque_split::Mode mode, double front_bias);
  // What the last command put on each drive's wheel(s), N m (hub cars)
  double wheel_torque(size_t i) const { return wheel[i]; }

  // The rear axle's motor, if the car has one (traction control's input)
  Inverter *rear_axle();
  // The odometer: the first drive's
  void calculate_distance(uint32_t now_ms);
  double distance_m();

  size_t count() const { return n; }
  Inverter &inverter(size_t i) { return *inverters[i]; }
  const vehicle::Drive &drive(size_t i) const { return drives[i]; }

private:
  // Each drive's wheel-torque capability as a share of the total
  double share(size_t i) const;
  // Each drive's share of the power the last command asked for, mixed with
  // its capability share so none is ever left with nothing
  double power_share(size_t i) const;
  double torque_limit_for(size_t i) const;
  // What drive i can put on its wheel(s) now: its torque limit, or its
  // motor's torque curve at its speed if that's less
  double wheel_cap(size_t i);
  // The drive torques in motor_nm and wheel out to the inverters, scaled
  // back alike to the power limit
  void send_drive(uint32_t now_ms);

  Inverter *inverters[MAX_DRIVES];
  const vehicle::Drive *drives;
  size_t n;
  Freshness voltage_heard[MAX_DRIVES];
  double wheel[MAX_DRIVES] = {};
  double motor_nm[MAX_DRIVES] = {}; // what the last command sent each motor
  double limit_kw = 0;
  // The hub cars' loop on their total DC power, and when each inverter's
  // DC current was last heard (all of them fresh, or it's flying blind)
  PowerLoop total_power;
  Freshness dc_heard[MAX_DRIVES];
  bool dc_new = false;
  // Regen: the BMS's limits, and each wheel's share of its regen kept by the
  // slip control (1: all of it), filtered
  double charge_limit_a = 0, regen_pack_v = 0, regen_v_max = REGEN_BUS_V_MAX;
  double slip_keep[MAX_DRIVES] = {1, 1, 1, 1};
  uint32_t last_command_ms = 0;
  // What drive i can take back at its wheel(s) now, N m (0 if it can't)
  double regen_wheel_cap(size_t i);
  // Regen's limits on the motor torques in motor_nm (all negative or 0):
  // the charge limit and the voltage, all alike, then each wheel's slip
  void limit_regen(uint32_t now_ms);
  // The rear axle's regen held to brake_bias_front's rear share of the
  // front's (motor_nm and wheel, all negative or 0)
  void balance_regen();
  double brake_bias_front = 0.65;
  bool rear_axle_regen = false;
  double hydraulic_front_nm = 0, hydraulic_rear_nm = 0;
  double vx = 0, ax = 0;
  torque_split::Mode split_mode = torque_split::Mode::LOAD;
  double front_bias = 0.45;
};
