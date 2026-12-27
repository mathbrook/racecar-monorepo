// Everything loop() used to do after reading the ADCs, moved here so it can be
// driven by a simulated clock and CAN bus in tests. main.cpp now just reads
// the sensors and calls vcu.tick(millis()).
#include "car_model.hpp"
#include "hal.hpp"
#include "parameters.hpp"
#include "vcu.hpp"
#include "vehicle.hpp"
#include <ota.hpp>

void VCU::begin() {
  init_state_machine();

  hal::log("Vehicle: ");
  hal::logln(vehicle::THIS.name);

  if (hal::reset_by_watchdog())
    hal::logln("Reset by the watchdog: the firmware hung");

  hal::pin_mode(BUZZER, hal::PIN_OUTPUT);

  drivetrain->set_power_limit_kw(POWER_LIMIT_KW);
  drivetrain->set_brake_bias(vehicle::THIS.brake_bias_front);
  drivetrain->set_rear_axle_regen(vehicle::THIS.rear_axle_regen);
  pedals->set_regen_travel(vehicle::THIS.regen_brake_travel);
  // The most a Pi ceiling can be: full pedal, standing still
  pi.set_full_scale(drivetrain->full_scale());
  drivetrain->set_split(TORQUE_SPLIT_BY_LOAD ? torque_split::Mode::LOAD
                                             : torque_split::Mode::FIXED,
                        TORQUE_SPLIT_FRONT_BIAS);
  drivetrain->begin();

  // Pump fellas
  hal::pin_mode(LOWSIDE1, hal::PIN_OUTPUT);
  hal::pin_mode(LOWSIDE2, hal::PIN_OUTPUT);
  hal::digital_write(LOWSIDE1, false);
  hal::digital_write(LOWSIDE2, false);

  // Up: from here the loop runs, so the watchdog goes from the bootloader's
  // boot window to the 1 s it has to be fed in
  traction.select(TC_DEFAULT_MODE);

  hal::watchdog_start();
}

void VCU::tick(uint32_t now) {
  now_ms = now;

  //
  //// CAN Stage
  update_acc_can();
  update_inv_can();
  update_links(now);
  update_daq_can(now);
  if (updater)
    updater->poll(now);

  // The split by axle load needs the car's motion: none if VectorNav's
  // quiet, which leaves it at the static weight
  const bool vn_fresh = in.vn_velocity.fresh(now);
  drivetrain->set_motion(vn_fresh ? vn_speed : 0, vn_fresh ? vn_accel : 0);

  // The Driverless System Status (docs/driverless.md): the board's and the
  // sim's inputs, plus the stack's command, the TS and whether the car's
  // stopped (VectorNav's speed; not stopped while it's quiet). Before the
  // torque: a stack that's gone quiet stops driving this same pass
  {
    dv::Inputs dvi = dv_hardware;
    dvi.stack_alive = in.dv_command.valid(now);
    dvi.stack_finished =
        dvi.stack_alive && in.dv_command.msg.dv_mission_finished;
    // The stack's abort (#539) from any good frame still fresh, settled or
    // not: an abort is acted on at once, never held back for the run of good
    // frames that valid() wants. A reason without the bit is an abort too
    {
      const auto &cmd = in.dv_command.msg;
      dvi.stack_abort = in.dv_command.fresh(now) &&
                        (cmd.dv_abort || cmd.dv_abort_reason != 0);
      dvi.stack_abort_reason = dv::AbortReason(cmd.dv_abort_reason);
    }
    const dv::Status dv_before = driverless.status();
    const bool held_before = driverless.abort_holds_relay();
    dvi.ts_active = current_state == TRACTIVE_SYSTEM_ENERGIZED ||
                    current_state == TRACTIVE_SYSTEM_ENABLED ||
                    current_state == READY_TO_DRIVE;
    dvi.vehicle_ready = current_state == READY_TO_DRIVE;
    // The VectorNav's speed; while it's quiet, every motor's (#543), so a
    // VectorNav gone at the end can't keep the car from Finished
    dvi.standstill = vn_fresh ? vn_speed < dv::STANDSTILL_SPEED_MS &&
                                    vn_speed > -dv::STANDSTILL_SPEED_MS
                              : motors_stopped();
    dv_out = driverless.step(dvi, now);
    if (dv_out.status == dv::Status::EMERGENCY &&
        dv_before != dv::Status::EMERGENCY) {
      hal::log("Driverless: Emergency, reason ");
      hal::log(long(driverless.reason()));
      hal::log(", the stack's ");
      hal::log(long(driverless.abort_reason()));
      hal::logln("");
    }
    if (driverless.abort_holds_relay() && !held_before) {
      hal::log("Driverless: the stack's abort holds the DV relay open, the "
               "stack's reason ");
      hal::log(long(driverless.held_reason()));
      hal::logln("");
    }

    // In Driverless Mode ready to drive is only by Go (DD.3.2.2): a car
    // that got there by the RTD button before the DSMS went on, or whose Go
    // is no longer held, goes back to energized. No torque this pass
    // The same when Go took it there and the Driverless System no longer
    // holds it, or Driverless Mode ended (the DSMS off, the mission
    // switched): the RTD button's rules (EV.10.6.2) were never met
    const bool dv_mode =
        dv_hardware.dsms_on && dv::driverless(dv_hardware.mission);
    const bool live = current_state == TRACTIVE_SYSTEM_ENABLED ||
                      current_state == READY_TO_DRIVE;
    if (live && (dv_mode ? !dv_out.ready_to_drive : rtd_by_go))
      leave_ready_to_drive();
    if (current_state != TRACTIVE_SYSTEM_ENABLED &&
        current_state != READY_TO_DRIVE)
      rtd_by_go = false;
  }

  // Traction control runs all the time, so its estimates (speed, accel
  // bias while parked) are ready when the driver is. Only ready to drive
  // has a torque request for it to work on: the pedal's, or in Driverless
  // Mode the stack's while the Driverless System lets it drive, never the
  // pedal's (no driver). Either way the same limits, traction control and
  // the Pi's ceiling follow
  driver_nm = 0.0;
  if (current_state == READY_TO_DRIVE) {
    if (dv_out.stack_drives)
      driver_nm = dv_torque_request();
    else if (!dv_hardware.dsms_on)
      driver_nm = pedals->get_torque_request(pedals->get_travel(),
                                             drivetrain->max_request());
  }

  // Regen (docs/regen.md), on a car with regen brake travel: the brake
  // pedal's share of the most, in ready to drive only. EV.3.3.3: none at
  // 5 km/h or less, full from 8, on VectorNav's speed (none without it).
  // The brake overrides the throttle: pressed at all, no drive torque
  // EV.4.7.2: while the brake + throttle cut is latched, no power to the
  // motors either way: no regen
  const bool pedal_regen_ok = current_state == READY_TO_DRIVE &&
                              !pedals->get_apps_bse_fault_ok_low();
  const double brake_regen = pedal_regen_ok ? pedals->regen_fraction() : 0.0;
  if (current_state == READY_TO_DRIVE && pedals->regen_fraction() > 0)
    driver_nm = 0;
  const double speed = vn_fresh ? vn_speed : 0;
  const double fade = (speed - REGEN_MIN_SPEED_MS) /
                      (REGEN_FULL_SPEED_MS - REGEN_MIN_SPEED_MS);
  regen_fade = fade < 0 ? 0 : (fade > 1 ? 1 : fade);
  regen_share = brake_regen * regen_fade;
  // rwd_emrax (docs/regen.md, "rwd_emrax"): no regen travel, its pedal works
  // the hydraulics from the start. Regen adds to them at the rear, as much as
  // the rear-only balance has room for at the hydraulics' torques now (the
  // AN1's line pressures) and the car's deceleration. The driver's only,
  // never in Driverless Mode; only with the BSE past its deadband and the
  // front line pressure over REGEN_MIN_BRAKE_KPA (a real press, the two
  // sensors agreeing), the throttle released (both APPS under 5 %) and no
  // brake or pedal fault. The throttle is as it always was
  const double b = vehicle::THIS.brake_bias_front;
  const bool pressure_fresh =
      brake_pressure_heard.fresh(now, BRAKE_PRESSURE_TIMEOUT_MS) &&
      brake_rear_heard.fresh(now, BRAKE_PRESSURE_TIMEOUT_MS);
  if (dv_out.stack_drives) {
    const double h = in.dv_command.msg.dv_brake_pressure /
                     car_model::FULL_BRAKE_BAR * car_model::MAX_BRAKE_TORQUE_NM;
    drivetrain->set_hydraulic_brake(b * h, (1 - b) * h);
  } else if (pressure_fresh) {
    constexpr double per_kpa =
        car_model::MAX_BRAKE_TORQUE_NM / car_model::FULL_BRAKE_KPA;
    drivetrain->set_hydraulic_brake(b * brake_front_kpa * per_kpa,
                                    (1 - b) * brake_rear_kpa * per_kpa);
  } else {
    drivetrain->set_hydraulic_brake(0, 0);
  }
  pedal_rear_regen_nm = 0;
  if (vehicle::THIS.rear_axle_regen && pedal_regen_ok && !dv_out.stack_drives &&
      !dv_hardware.dsms_on && pressure_fresh &&
      brake_front_kpa > REGEN_MIN_BRAKE_KPA &&
      pedals->get_brake_travel() > REGEN_BRAKE_DEADBAND &&
      !pedals->get_bse_fault_ok_low() &&
      pedals->get_apps1_travel() < Pedals::PEDAL_RELEASED_TRAVEL &&
      pedals->get_apps2_travel() < Pedals::PEDAL_RELEASED_TRAVEL &&
      !pedals->get_apps_fault_ok_low()) {
    constexpr double per_kpa =
        car_model::MAX_BRAKE_TORQUE_NM / car_model::FULL_BRAKE_KPA;
    const auto &d = drivetrain->drive(0);
    pedal_rear_regen_nm =
        Drivetrain::rear_regen_room(b * brake_front_kpa * per_kpa,
                                    (1 - b) * brake_rear_kpa * per_kpa,
                                    vn_fresh ? -vn_accel : 0) *
        d.gear_eff / d.gear_ratio * regen_fade;
    if (pedal_rear_regen_nm > 0)
      regen_share = regen_fade;
  }
  // Driverless (docs/regen.md, "Driverless"): the stack's regen, each motor
  // its own, while the Driverless System lets it drive and its frame is
  // valid; never otherwise (Emergency, Finished, the hold: the EBS and the
  // DSB are hydraulic). Its braking overrides its torque, as the pedal's
  dv_regen_on = false;
  for (size_t i = 0; i < Drivetrain::MAX_DRIVES; i++) {
    const bool take = i < drivetrain->count() &&
                      current_state == READY_TO_DRIVE &&
                      dv_out.stack_drives && in.dv_regen.valid(now);
    dv_regen_nm[i] = take ? dv_regen_request(i) : 0;
    dv_regen_on |= dv_regen_nm[i] > 0;
  }
  if (dv_regen_on)
    driver_nm = 0;
  // ...and the pack's limits on it: the BMS's charge current, only while
  // it's being heard, and its maximum pack voltage
  drivetrain->set_regen_limits(
      charge_limit_heard.fresh(now, BMS_LIMIT_TIMEOUT_MS)
          ? accumulator->get_charge_limit_a()
          : 0,
      accumulator->get_pack_voltage(), accumulator->get_max_pack_voltage());

  // Then the Pi's ceiling, if it's in control: it can only take more away.
  // Both only ever limit drive torque; regen is the brake pedal's
  // With per-motor torques (hub cars) the Pi's torques go out instead of
  // the split of torque_nm, held to local_nm all together
  local_nm = traction.step(now, driver_nm);
  torque_nm = pi.step(now, local_nm, !(driver_nm > 0),
                      drivetrain->max_request());
  if (pedal_rear_regen_nm > 0)
    torque_nm = -pedal_rear_regen_nm; // N m at the EMRAX
  else if (regen_share > 0)
    torque_nm = -regen_share * drivetrain->max_regen_request();

  // Each of ours when the spec's rate says it's due
  if (out.pi_status.due(now))
    send_pi_status_message();
  if (out.dv_status.due(now))
    send_dv_status_message();
  if (out.dv_actuators.due(now))
    send_dv_actuators_message();
  // Every car now: rwd_emrax's EMRAX too, as its regen (the stack reads it)
  if (out.motor_torque.due(now))
    send_motor_torque_message();
  if (out.status.due(now))
    send_status_message();
  if (out.board.due(now))
    send_firmware_status_message();
  // Both on one schedule (the spec has both every 1s)
  if (out.board_safety.due(now) | out.board_spare.due(now))
    send_board_readings_messages();
  if (out.pedals_travel.due(now))
    send_pedal_travel_message();
  if (out.pedal_readings.due(now))
    send_pedal_raw_message(pedals->get_apps1_raw(), pedals->get_apps2_raw(),
                           pedals->get_brake_raw());
  if (out.steering.due(now))
    send_steering_raw_message(pedals->get_steering_raw());
  if (out.power.due(now))
    send_power_tracking_message();
  if (out.distance.due(now))
    send_distance_tracker_message();
  if (out.pedal_settings.due(now))
    send_pedal_settings_messages();
  if (out.traction.due(now))
    send_traction_control_message();
  if (out.command_links.due(now))
    send_command_links_message();
  // ...and the links' share of them
  links.flush();

  //
  //// Math Stage
  accumulator->calculate_energy_consumed_wh(now);
  drivetrain->calculate_distance(now);

  //
  //// State machine Stage
  // Track when we got into the current state, for states that wait on time
  bool entered_state = current_state != state_last_tick;
  if (entered_state) {
    state_entered_ms = now;
    state_last_tick = current_state;
  }

  switch (get_current_state()) {
  case STARTUP:
    if (set_state(TRACTIVE_SYSTEM_DISABLED)) {
      hal::logln("Tractive system disabled, waiting for TS voltage");
    } else {
      hal::log("Failed to boot, ERROR: ");
      hal::log(long(get_error_code()));
      hal::logln("");
    }
    break;

  case TRACTIVE_SYSTEM_DISABLED:
    if (timer_10hz.check(now))
      drivetrain->ping();

    // Don't let the car go live while someone is reflashing it
    if (updater && updater->programming())
      break;

    if (ts_safe()) {
      if (set_state(TRACTIVE_SYSTEM_ENERGIZED)) {
        hal::logln("Entering TRACTIVE_SYSTEM_ENERGIZED");
        hal::logln("Car is waiting on driver...");
      } else {
        hal::log("Failed to enter TRACTIVE_SYSTEM_PRECHARGING, ERROR: ");
        hal::log(long(get_error_code()));
        hal::logln("");
      }
    };
    break;

  case TRACTIVE_SYSTEM_ENERGIZED:
    if (timer_10hz.check(now))
      drivetrain->ping();

    // try_ts_enabled is just looking for the brake and RTD button
    if (try_ts_enabled()) {
      if (set_state(TRACTIVE_SYSTEM_ENABLED)) {
        rtd_by_go = dv_hardware.dsms_on && dv::driverless(dv_hardware.mission);
        hal::logln("Entering TRACTIVE_SYSTEM_ENABLED");
        hal::logln("Car is preping to Rip");
      } else {
        hal::log("Failed to enter TRACTIVE_SYSTEM_ENABLED, ERROR: ");
        hal::log(long(get_error_code()));
        hal::logln("");
      }
    }

    // Catch for if we unlatch
    if (!ts_safe()) {
      drop_out();
      hal::log("Something isn't safe, leaving ENERGIZED, ERROR: ");
      hal::log(long(get_error_code()));
      hal::logln("");
    }
    break;

  case TRACTIVE_SYSTEM_ENABLED:
    if (timer_10hz.check(now))
      drivetrain->ping();

    // Prep the inverter and start the buzzer once, on the way in
    if (entered_state) {
      drivetrain->set_current_limit_amps(INVERTER_CHARGE_LIMIT,
                                         INVERTER_DISCHARGE_LIMIT);

      drivetrain->send_clear_faults();

      hal::digital_write(BUZZER, get_buzzer_state());
    }

    // The buzzer used to be a blocking delay(), which stopped CAN being read
    // and the inverter being pinged, so a fault during it went unnoticed
    // until after we'd already gone RTD. Keep checking while it plays.
    if (!ts_safe()) {
      drop_out();
      hal::log("Something isn't safe, leaving ENABLED, ERROR: ");
      hal::log(long(get_error_code()));
      hal::logln("");
      break;
    }

    if (now - state_entered_ms >= RTD_BUZZER_DURATION_MS) {
      if (set_state(READY_TO_DRIVE)) {
        hal::logln("Ready to Rip");
      } else {
        hal::log("Failed to enter READY_TO_DRIVE, ERROR: ");
        hal::log(long(get_error_code()));
        hal::logln("");
      }

      hal::digital_write(BUZZER, get_buzzer_state());
    }
    break;

  case READY_TO_DRIVE:
    if (ts_safe()) {
      drivetrain->regulate_power(now);
      if (timer_200hz.check(now)) {
        if (dv_regen_on) {
          drivetrain->command_regen(dv_regen_nm, regen_fade, now);
          // In the drivetrain's units: rwd_emrax's are N m at the motor
          torque_nm = drivetrain->count() == 1
                          ? drivetrain->motor_torque(0)
                          : drivetrain->total_wheel_torque();
        } else if (pi.per_motor() && !(regen_share > 0) &&
                   drivetrain->count() > 1) {
          // The Pi's torque for each drive, by its position
          double motor[Drivetrain::MAX_DRIVES] = {};
          for (size_t i = 0; i < drivetrain->count(); i++)
            motor[i] = pi.motor_nm(size_t(drivetrain->drive(i).position));
          drivetrain->command_motors(motor, local_nm, now);
          torque_nm = drivetrain->total_wheel_torque();
          pi.set_delivered(torque_nm);
        } else {
          drivetrain->command(torque_nm, now);
        }
      }

      if (timer_10hz_2.check(now)) {
        drivetrain->set_current_limits(INVERTER_CHARGE_LIMIT,
                                       accumulator->get_pack_voltage());
      }
    } else {
      drop_out();
      hal::log("Something isn't safe, leaving RTD, ERROR: ");
      hal::log(long(get_error_code()));
      hal::logln("");
    }
    break;

  case TRACTIVE_SYSTEM_FAULT:
    if (timer_10hz.check(now))
      drivetrain->ping();

    // Over once the fault has cleared, or the voltage is gone; ready to
    // drive then needs the driver all over again
    if (fault_code() == 0 || !hv_maybe_present()) {
      hal::logln("Fault over, tractive system disabled");
      current_state = TRACTIVE_SYSTEM_DISABLED;
      hal::digital_write(LOWSIDE1, false);
      hal::digital_write(LOWSIDE2, false);
    }
    break;

  }

  // The loop got all the way round: tell the watchdog. If anything above
  // hangs, this stops and the RTWDOG resets the board (bootloader/main.cpp)
  hal::watchdog_feed();
}
