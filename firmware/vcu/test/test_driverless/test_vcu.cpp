// The Driverless System in the VCU: the stack's dv_drive_command in over the
// DAQ bus, vcu_dv_status out, and a run through the whole firmware. The
// hardware that isn't on CAN yet (the DSMS, the EBS, the remote stop) is
// set on the VCU directly, as the board's glue will.
#include <doctest.h>

#include <car_model.hpp>
#include <driverless.hpp>
#include <sim_car.hpp>
#include <sim_inputs.hpp>

using sim::Car;

namespace {

// The autonomy stack, sending its command at 100 Hz while `talking`, and
// VectorNav its speed with it
struct FakeStack {
  ksu::can::Tx<ksu::can::dv_drive_command> tx;
  bool talking = true;
  bool finished = false;
  bool abort = false;
  int abort_reason = 0;
  double torque_nm = 50;
  double steer_deg = 0, brake_bar = 0;
  double speed_ms = 0;
  double accel_ms2 = 0;  // VectorNav's forward acceleration
  bool vectornav = true; // the VectorNav talking
  int motor_rpm = -1;    // the inverter's motor speed, sent when 0 or more

  can_message frame() {
    tx.msg.dv_torque_request = torque_nm;
    tx.msg.dv_steering_angle = steer_deg;
    tx.msg.dv_brake_pressure = brake_bar;
    tx.msg.dv_mission_finished = finished;
    tx.msg.dv_abort = abort;
    tx.msg.dv_abort_reason = abort_reason;
    can_message m;
    m.id = ksu::can::dv_drive_command::kId;
    m.length = tx.encode(m.buf.byte);
    return m;
  }
  void send() { sim::bus(TEENSY_CAN3).inject(frame()); }

  void run(Car &car, uint32_t ms) {
    for (uint32_t i = 0; i < ms; i++) {
      if (sim::now() % 10 == 0) {
        if (talking)
          send();
        if (vectornav)
          car.vectornav(speed_ms, 0, accel_ms2);
#if VEHICLE_HAS_CASCADIA
        if (motor_rpm >= 0)
          car.inverter_motor_rpm(int16_t(motor_rpm));
#endif
      }
      car.run_for(1);
    }
  }
};

struct DvStatus {
  int status, mission, reason, ebs, rejected;
  bool relay, stack_drives, stack_alive;
  int abort_reason;
};

DvStatus dv_status() {
  ksu::can::vcu_dv_status m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  return {m.vcu_dv_state,       m.vcu_dv_mission,
          m.vcu_dv_reason,       m.vcu_dv_ebs,
          m.vcu_dv_rejected_frames, bool(m.vcu_dv_relay_closed),
          bool(m.vcu_dv_stack_drives), bool(m.vcu_dv_stack_alive),
          m.vcu_dv_abort_reason};
}

// The DSO stages the car for `m`: the DSMS on, the DSB checked and holding,
// the EBS armed, the TS active
void stage(Car &car, FakeStack &stack, dv::Mission m) {
  car.drive_to_ts_active(); // the TS active, as the TS button leaves it
  auto &hw = car.vcu.dv_hardware;
  hw.mission = m;
  hw.dsms_on = true;
  hw.ebs = dv::Ebs::ARMED;
  hw.dsb_ok = true;
  hw.brakes_engaged = true;
  hw.steering_ok = true;
  stack.run(car, 200);
}

void press_go(Car &car, FakeStack &stack) {
  car.vcu.dv_hardware.go = true;
  stack.run(car, 50);
  car.vcu.dv_hardware.go = false;
  // The VCU takes the car to ready to drive itself: the inverter, the buzzer
  stack.run(car, RTD_BUZZER_DURATION_MS + 200);
}

} // namespace

TEST_CASE("vcu_dv_status goes out at 100 Hz, Off on a car with no DSMS") {
  Car car;
  FakeStack stack;
  stack.talking = false;
  stack.run(car, 1000);
  const DvStatus s = dv_status();
  CHECK(s.status == int(dv::Status::OFF));
  CHECK_FALSE(s.relay);
  CHECK_FALSE(s.stack_drives);
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_DISABLED);
}

TEST_CASE("a driverless run through the firmware: Ready, Go, Driving") {
  Car car;
  FakeStack stack;
  stage(car, stack, dv::Mission::ACCELERATION);
  DvStatus s = dv_status();
  REQUIRE(s.status == int(dv::Status::READY));
  CHECK(s.relay);
  CHECK(s.stack_alive);
  CHECK(s.mission == int(dv::Mission::ACCELERATION));

  stack.run(car, dv::READY_BEFORE_GO_MS);
  press_go(car, stack);
  s = dv_status();
  REQUIRE(s.status == int(dv::Status::DRIVING));
  // DD.3.2.3: not moving for the first 3 s of Driving
  CHECK_FALSE(s.stack_drives);
  stack.run(car, dv::DRIVING_HOLD_MS);
  CHECK(dv_status().stack_drives);
  stack.speed_ms = 10;
  car.vcu.dv_hardware.brakes_engaged = false;
  stack.run(car, 1000);

  SUBCASE("the stack goes quiet: the relay opens within its stale_after") {
    stack.talking = false;
    stack.run(car, ksu::can::dv_drive_command::kStaleAfterMs + 20);
    s = dv_status();
    CHECK_FALSE(s.relay);
    CHECK_FALSE(s.stack_alive);
    car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED; // the EBS answers
    stack.run(car, 50);
    s = dv_status();
    CHECK(s.status == int(dv::Status::EMERGENCY));
    CHECK(s.reason == int(dv::Reason::STACK_SILENT));
  }
  SUBCASE("a corrupted frame is rejected, and that's a fault while driving") {
    can_message m;
    m.id = ksu::can::dv_drive_command::kId;
    m.length = stack.tx.encode(m.buf.byte);
    m.buf.byte[0] ^= 0x01; // the CRC no longer matches
    sim::bus(TEENSY_CAN3).inject(m);
    stack.run(car, 30);
    s = dv_status();
    CHECK(s.rejected == 1);
    CHECK_FALSE(s.relay);
  }
  SUBCASE("the stack finishes: stopped, the relay opens, Finished") {
    stack.finished = true;
    stack.run(car, 500);
    s = dv_status();
    CHECK(s.relay);        // still rolling: not accepted (DO.1.1.1)
    CHECK(s.stack_drives); // the stack brakes the car itself (#543)
    stack.speed_ms = 0;
    stack.run(car, dv::STANDSTILL_HOLD_MS + 100); // a standstill that lasts
    s = dv_status();
    CHECK_FALSE(s.relay);
    car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED;
    stack.run(car, 50);
    s = dv_status();
    CHECK(s.status == int(dv::Status::FINISHED));
    CHECK(s.reason == int(dv::Reason::NONE));
  }
}

// The stack ends the run (#539): dv_abort, its reason, through the firmware
TEST_CASE("the stack's abort over CAN: Emergency, its reason in vcu_dv_status") {
  Car car;
  FakeStack stack;
  stage(car, stack, dv::Mission::TRACKDRIVE);
  REQUIRE(dv_status().status == int(dv::Status::READY));

  SUBCASE("in Ready: a corrupt abort frame isn't read, the next good one is") {
    stack.abort = true;
    stack.abort_reason = int(dv::AbortReason::STACK_FAULT);
    can_message m = stack.frame();
    m.buf.byte[5] ^= 0x10; // the CRC no longer matches
    stack.talking = false;
    sim::bus(TEENSY_CAN3).inject(m);
    stack.run(car, 20);
    DvStatus s = dv_status();
    CHECK(s.rejected == 1);
    CHECK(s.relay); // not read: neither abort nor "no abort"
    stack.talking = true;
    stack.run(car, 20);
    s = dv_status();
    CHECK_FALSE(s.relay);
    car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED;
    stack.run(car, 50);
    s = dv_status();
    CHECK(s.status == int(dv::Status::EMERGENCY));
    CHECK(s.reason == int(dv::Reason::STACK_ABORT));
    CHECK(s.abort_reason == int(dv::AbortReason::STACK_FAULT));
  }

  SUBCASE("driving") {
    stack.run(car, dv::READY_BEFORE_GO_MS);
    press_go(car, stack);
    REQUIRE(dv_status().status == int(dv::Status::DRIVING));
    stack.speed_ms = 10;
    car.vcu.dv_hardware.brakes_engaged = false;
    stack.run(car, 1000);
    int reason = int(dv::Reason::STACK_ABORT), abort_reason = 0;

    SUBCASE("mid-run: the relay opens within a frame") {
      stack.abort = true;
      stack.abort_reason = abort_reason = int(dv::AbortReason::OFF_COURSE);
      stack.brake_bar = 50;
      stack.torque_nm = 0;
      stack.run(car, 11);
      CHECK_FALSE(dv_status().relay);
      CHECK_FALSE(car.vcu.dv_out.stack_drives);
    }
    SUBCASE("a reason without the bit is an abort too") {
      stack.abort_reason = abort_reason = int(dv::AbortReason::PERCEPTION_LOST);
      stack.run(car, 20);
      CHECK_FALSE(dv_status().relay);
    }
    SUBCASE("a corrupt abort frame: Emergency all the same (a bad frame "
            "while driving)") {
      stack.abort = true;
      stack.abort_reason = int(dv::AbortReason::OFF_COURSE);
      can_message m = stack.frame();
      m.buf.byte[5] ^= 0x10;
      stack.talking = false;
      sim::bus(TEENSY_CAN3).inject(m);
      stack.run(car, 20);
      CHECK_FALSE(dv_status().relay);
      reason = int(dv::Reason::STACK_SILENT);
      stack.talking = true; // the good aborts behind it change nothing
    }
    car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED; // the EBS answers
    stack.run(car, 50);
    DvStatus s = dv_status();
    CHECK(s.status == int(dv::Status::EMERGENCY));
    CHECK(s.reason == reason);
    CHECK(s.abort_reason == abort_reason);
    // Latched: the stack stops aborting, the car stops, nothing changes
    stack.abort = false;
    stack.abort_reason = 0;
    stack.speed_ms = 0;
    stack.finished = true;
    stack.run(car, 2000);
    s = dv_status();
    CHECK(s.status == int(dv::Status::EMERGENCY));
    CHECK(s.reason == reason);
    CHECK_FALSE(s.relay);
    CHECK(car.vcu.get_current_state() != READY_TO_DRIVE);
  }
}

namespace {

// The torque request the VCU took this pass (the pedal's or the stack's),
// from vcu_pi_status
double request_nm() {
  ksu::can::vcu_pi_status m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  return m.vcu_pi_driver_torque;
}

double commanded_nm(Car &car) {
  Car::InverterCommand cmd{};
  REQUIRE(car.last_inverter_command(&cmd));
  return cmd.torque_nm;
}

// Staged, Go, Driving, rolling
void driving(Car &car, FakeStack &stack) {
  stage(car, stack, dv::Mission::AUTOCROSS);
  stack.run(car, dv::READY_BEFORE_GO_MS);
  press_go(car, stack);
  stack.run(car, dv::DRIVING_HOLD_MS); // DD.3.2.3
  REQUIRE(car.vcu.dv_out.stack_drives);
  car.vcu.dv_hardware.brakes_engaged = false;
  stack.speed_ms = 5;
}

} // namespace

TEST_CASE("Driving: the stack's torque in place of the pedal") {
  Car car;
  FakeStack stack;
  driving(car, stack);

  stack.torque_nm = 40;
  stack.run(car, 200);
  CHECK(request_nm() == doctest::Approx(40).epsilon(0.01));
  CHECK(commanded_nm(car) > 0);
  CHECK(commanded_nm(car) <= doctest::Approx(40).epsilon(0.01));

  SUBCASE("held to the drivetrain's most") {
    stack.torque_nm = 6000;
    stack.run(car, 200);
    CHECK(request_nm() ==
          doctest::Approx(car.drivetrain.max_request()).epsilon(0.01));
  }
  SUBCASE("the pedal adds nothing") {
    stack.torque_nm = 0;
    car.set_throttle(1.0);
    stack.run(car, 200);
    CHECK(request_nm() == 0);
    CHECK(commanded_nm(car) == 0);
  }
  SUBCASE("the stack going quiet: no torque from the pass it's stale") {
    stack.talking = false;
    uint32_t waited = 0;
    while (car.vcu.dv_out.stack_drives && waited < 1000) {
      stack.run(car, 1);
      waited++;
    }
    CHECK(waited <= ksu::can::dv_drive_command::kStaleAfterMs + 10);
    stack.run(car, 10); // the next request and inverter command out
    CHECK(request_nm() == 0);
    CHECK(commanded_nm(car) == 0);
  }
  SUBCASE("Finished asked for while rolling: still the stack's (#543); "
          "accepted at a standstill: no torque, whatever the stack asks") {
    stack.finished = true;
    stack.run(car, 200);
    CHECK(car.vcu.dv_out.stack_drives);
    CHECK(request_nm() == doctest::Approx(40).epsilon(0.01));
    stack.speed_ms = 0;
    stack.run(car, dv::STANDSTILL_HOLD_MS + 100);
    CHECK_FALSE(car.vcu.dv_out.stack_drives);
    CHECK(request_nm() == 0);
    CHECK(commanded_nm(car) == 0);
  }
}

TEST_CASE("Driverless Mode: no torque from the pedal before Driving") {
  Car car;
  FakeStack stack;
  stage(car, stack, dv::Mission::ACCELERATION);
  REQUIRE(car.vcu.dv_out.status == dv::Status::READY);
  car.set_throttle(1.0);
  stack.run(car, 500);
  CHECK(request_nm() == 0);
  CHECK(commanded_nm(car) == 0);
}

namespace {
bool actuators_steering_enabled() {
  ksu::can::vcu_dv_actuators m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN2), &m));
  return m.vcu_dv_steering_enable;
}
} // namespace

TEST_CASE("[DD.3.2.2] Driverless Mode: ready to drive only from Go, with no "
          "RTD button") {
  Car car;
  FakeStack stack;
  stage(car, stack, dv::Mission::ACCELERATION);
  REQUIRE(car.vcu.dv_out.status == dv::Status::READY);
  // Ready is not ready to drive: the TS is active and waiting for Go
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);

  SUBCASE("the RTD button, brake held: nothing") {
    car.set_hydraulic_brake(0.5);
    car.dash_rtd_button(true);
    stack.run(car, dv::READY_BEFORE_GO_MS + 500);
    car.dash_rtd_button(false);
    CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
  }
  SUBCASE("Go before the 5 s in Ready: nothing") {
    stack.run(car, dv::READY_BEFORE_GO_MS - 1000);
    press_go(car, stack);
    CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
    CHECK(car.vcu.dv_out.status == dv::Status::READY);
  }
  SUBCASE("Go after 5 s: the buzzer, then ready to drive, then Driving") {
    stack.run(car, dv::READY_BEFORE_GO_MS);
    car.vcu.dv_hardware.go = true;
    stack.run(car, 100);
    car.vcu.dv_hardware.go = false;
    CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENABLED);
    // [DT.2.2.2] not driving, no steering, until it is
    CHECK_FALSE(car.vcu.dv_out.stack_drives);
    CHECK_FALSE(actuators_steering_enabled());
    stack.run(car, RTD_BUZZER_DURATION_MS + 100);
    CHECK(car.vcu.get_current_state() == READY_TO_DRIVE);
    // [DD.3.2.3] and not for the first 3 s of Driving
    CHECK_FALSE(car.vcu.dv_out.stack_drives);
    stack.run(car, dv::DRIVING_HOLD_MS);
    CHECK(car.vcu.dv_out.stack_drives);
    CHECK(actuators_steering_enabled());
  }
  SUBCASE("the TS dropping out after Go: no ready to drive") {
    stack.run(car, dv::READY_BEFORE_GO_MS);
    car.vcu.dv_hardware.go = true;
    stack.run(car, 100);
    car.vcu.dv_hardware.go = false;
    car.precharge_state(0); // the TS gives up
    stack.run(car, 100);
    car.make_ts_healthy();
    stack.run(car, 3000);
    CHECK(car.vcu.get_current_state() != READY_TO_DRIVE);
  }
}

// DT.1.1.4: with the DSMS on nobody is in the car, the DSO may activate the TS
// (the TS button, hardware: stage() does it) and no other manual step is done
// at the vehicle. So the whole start, TS active to the stack's torque, happens
// with the brake pedal and the throttle untouched and the RTD button never
// pressed: only the DSB, the remote stop's Go and the stack
TEST_CASE("[DT.1.1.4] the start needs no manual step: no brake pedal, no RTD "
          "button, from the TS active to the stack's torque") {
  Car car;
  FakeStack stack;
  car.set_brake(0);
  car.set_throttle(0);
  stage(car, stack, dv::Mission::ACCELERATION);
  REQUIRE(car.vcu.dv_out.status == dv::Status::READY);
  stack.run(car, dv::READY_BEFORE_GO_MS);
  press_go(car, stack);
  REQUIRE(car.vcu.dv_out.status == dv::Status::DRIVING);
  stack.run(car, dv::DRIVING_HOLD_MS);
  car.vcu.dv_hardware.brakes_engaged = false;
  stack.speed_ms = 5;
  stack.torque_nm = 40;
  stack.run(car, 300);
  CHECK(car.vcu.get_current_state() == READY_TO_DRIVE);
  CHECK(car.vcu.dv_out.stack_drives);
  CHECK(request_nm() == doctest::Approx(40).epsilon(0.01));
  CHECK(commanded_nm(car) > 0);
}

// The supplement has no rule on switching modes with the TS active; this is
// our reading of DD.3.2.2 (only Go gives ready to drive) and DT.2.2.2
TEST_CASE("[DD.3.2.2][DT.2.2.2] the DSMS on while ready to drive from the "
          "RTD button: back to not ready, until Go") {
  Car car;
  FakeStack stack;
  car.drive_to_rtd();
  REQUIRE(car.vcu.get_current_state() == READY_TO_DRIVE);
  auto &hw = car.vcu.dv_hardware;
  hw.mission = dv::Mission::SKIDPAD;
  hw.dsms_on = true;
  hw.ebs = dv::Ebs::ARMED;
  hw.dsb_ok = true;
  hw.brakes_engaged = true;
  car.set_throttle(1.0);
  stack.run(car, 300);
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
  CHECK(car.vcu.dv_out.status == dv::Status::READY);
  CHECK_FALSE(car.vcu.dv_out.stack_drives);
  CHECK_FALSE(actuators_steering_enabled());
  CHECK(commanded_nm(car) == 0);
  Car::InverterCommand cmd{};
  REQUIRE(car.last_inverter_command(&cmd));
  CHECK_FALSE(cmd.enable);

  stack.run(car, dv::READY_BEFORE_GO_MS);
  car.dash_rtd_button(true);
  car.set_hydraulic_brake(0.5);
  stack.run(car, 500);
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
  press_go(car, stack);
  CHECK(car.vcu.get_current_state() == READY_TO_DRIVE);
  stack.run(car, dv::DRIVING_HOLD_MS); // DD.3.2.3
  CHECK(car.vcu.dv_out.stack_drives);
}

TEST_CASE("leaving Driverless Mode while Ready: the DSMS off is a fault, and "
          "Go is forgotten") {
  Car car;
  FakeStack stack;
  stage(car, stack, dv::Mission::SKIDPAD);
  stack.run(car, dv::READY_BEFORE_GO_MS);
  car.vcu.dv_hardware.dsms_on = false;
  stack.run(car, 100);
  CHECK(car.vcu.dv_out.status != dv::Status::READY);
  CHECK_FALSE(car.vcu.dv_out.close_relay);
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
  // The DSMS back on (the run's over: relay stays open): no stale Go
  car.vcu.dv_hardware.dsms_on = true;
  stack.run(car, 500);
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
}

namespace {
// Go given, the buzzer playing
void go_and_buzz(Car &car, FakeStack &stack) {
  stack.run(car, dv::READY_BEFORE_GO_MS);
  car.vcu.dv_hardware.go = true;
  stack.run(car, 100);
  car.vcu.dv_hardware.go = false;
  REQUIRE(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENABLED);
}
} // namespace

TEST_CASE("[DD.3.2.2][DT.2.2.2] Driving, the TS lost and back: no ready to "
          "drive without a new Go, and no steering meanwhile") {
  Car car;
  FakeStack stack;
  driving(car, stack);
  stack.run(car, 200);
  REQUIRE(car.vcu.dv_out.stack_drives);

  car.precharge_state(0); // the TS drops out
  stack.run(car, 100);
  CHECK_FALSE(car.vcu.dv_out.stack_drives);
  CHECK_FALSE(car.vcu.dv_out.close_relay);
  CHECK(car.vcu.driverless.reason() == dv::Reason::TS_LOST);
  CHECK_FALSE(actuators_steering_enabled());

  car.make_ts_healthy(); // and it comes back; the EBS never fired
  stack.run(car, RTD_BUZZER_DURATION_MS + 1000);
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
  CHECK_FALSE(car.vcu.dv_out.stack_drives);
  CHECK_FALSE(actuators_steering_enabled());
}

TEST_CASE("[DD.3.2.2] the DSMS or the mission switched off during the "
          "buzzer: not ready to drive") {
  Car car;
  FakeStack stack;
  stage(car, stack, dv::Mission::ACCELERATION);
  go_and_buzz(car, stack);
  SUBCASE("the DSMS off") {
    car.vcu.dv_hardware.dsms_on = false;
  }
  SUBCASE("the mission to manual") {
    car.vcu.dv_hardware.mission = dv::Mission::MANUAL;
  }
  SUBCASE("the mission to none") {
    car.vcu.dv_hardware.mission = dv::Mission::NONE;
  }
  car.set_throttle(1.0);
  stack.run(car, RTD_BUZZER_DURATION_MS + 1000);
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
  CHECK(commanded_nm(car) == 0);
}

TEST_CASE("[DD.3.2.2] the mission switched to another driverless mission "
          "during the buzzer: not ready to drive") {
  Car car;
  FakeStack stack;
  stage(car, stack, dv::Mission::ACCELERATION);
  go_and_buzz(car, stack);
  car.vcu.dv_hardware.mission = dv::Mission::SKIDPAD;
  stack.run(car, RTD_BUZZER_DURATION_MS + 1000);
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
  CHECK_FALSE(car.vcu.dv_out.stack_drives);
}

TEST_CASE("[DT.3.1] a fault during the buzzer: the relay opens, Emergency, "
          "never ready to drive") {
  Car car;
  FakeStack stack;
  stage(car, stack, dv::Mission::ACCELERATION);
  go_and_buzz(car, stack);
  dv::Reason want = dv::Reason::NONE;
  SUBCASE("the DSB's fault") {
    car.vcu.dv_hardware.dsb_ok = false;
    want = dv::Reason::DSB_FAULT;
  }
  SUBCASE("the brakes let go") {
    car.vcu.dv_hardware.brakes_engaged = false;
    want = dv::Reason::BRAKE_RELEASED;
  }
  stack.run(car, 50);
  CHECK_FALSE(car.vcu.dv_out.close_relay);
  CHECK(car.vcu.driverless.reason() == want);
  car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED; // the EBS answers
  car.set_throttle(1.0);
  stack.run(car, RTD_BUZZER_DURATION_MS + 1000);
  CHECK(car.vcu.dv_out.status == dv::Status::EMERGENCY);
  CHECK(car.vcu.get_current_state() != READY_TO_DRIVE);
  CHECK(car.vcu.get_current_state() != TRACTIVE_SYSTEM_ENABLED);
  CHECK_FALSE(car.vcu.dv_out.stack_drives);
  CHECK(commanded_nm(car) == 0);
}

TEST_CASE("[DD.3.2.2] Go in the same pass the DSMS goes off: not ready to "
          "drive") {
  Car car;
  FakeStack stack;
  stage(car, stack, dv::Mission::ACCELERATION);
  stack.run(car, dv::READY_BEFORE_GO_MS);
  car.vcu.dv_hardware.go = true;
  car.vcu.dv_hardware.dsms_on = false;
  stack.run(car, 100);
  car.vcu.dv_hardware.go = false;
  car.set_throttle(1.0);
  stack.run(car, RTD_BUZZER_DURATION_MS + 1000);
  CHECK(car.vcu.get_current_state() != READY_TO_DRIVE);
  CHECK(car.vcu.get_current_state() != TRACTIVE_SYSTEM_ENABLED);
  CHECK_FALSE(car.vcu.dv_out.stack_drives);
  CHECK(commanded_nm(car) == 0);
}

TEST_CASE("[DT.2.2.2] ready to drive by Go, then the DSMS off or the mission "
          "changed while Driving: the pedal never takes over") {
  Car car;
  FakeStack stack;
  driving(car, stack);
  stack.run(car, 200);
  REQUIRE(car.vcu.get_current_state() == READY_TO_DRIVE);
  SUBCASE("the DSMS off") {
    car.vcu.dv_hardware.dsms_on = false;
  }
  SUBCASE("the mission changed") {
    car.vcu.dv_hardware.mission = dv::Mission::SKIDPAD;
  }
  car.set_throttle(1.0);
  stack.torque_nm = 0;
  stack.run(car, 500);
  CHECK_FALSE(car.vcu.dv_out.stack_drives);
  CHECK_FALSE(actuators_steering_enabled());
  CHECK(request_nm() == 0);
  CHECK(commanded_nm(car) == 0);
}

TEST_CASE("the run ending (Emergency, Finished): the VCU back to energized, "
          "inverter off") {
  Car car;
  FakeStack stack;
  driving(car, stack);
  stack.run(car, 200);
  REQUIRE(car.vcu.get_current_state() == READY_TO_DRIVE);
  SUBCASE("Emergency: the remote stop") {
    car.vcu.dv_hardware.remote_stop = true;
    stack.run(car, 50);
    car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED;
    stack.run(car, 100);
    CHECK(car.vcu.dv_out.status == dv::Status::EMERGENCY);
  }
  SUBCASE("Finished") {
    stack.finished = true;
    stack.speed_ms = 0;
    stack.run(car, 600);
    car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED;
    stack.run(car, 100);
    CHECK(car.vcu.dv_out.status == dv::Status::FINISHED);
  }
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
  CHECK(commanded_nm(car) == 0);
}

TEST_CASE("the driver's car (DSMS off) still needs the brake and the RTD "
          "button") {
  Car car;
  FakeStack stack;
  stack.talking = false;
  car.drive_to_ts_active();
  stack.run(car, 500);
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED);
  car.dash_rtd_button(true);
  stack.run(car, 500);
  CHECK(car.vcu.get_current_state() == TRACTIVE_SYSTEM_ENERGIZED); // no brake
  car.set_hydraulic_brake(0.5);
  stack.run(car, 3000);
  CHECK(car.vcu.get_current_state() == READY_TO_DRIVE);
}

TEST_CASE("the DSMS off: the driver's car, the pedal as before") {
  Car car;
  FakeStack stack;
  stack.talking = false;
  car.drive_to_rtd();
  car.set_throttle(0.5);
  stack.run(car, 200);
  CHECK(request_nm() > 0);
  CHECK(commanded_nm(car) > 0);
}

namespace {

struct Actuators {
  bool steering_enable;
  double steering_deg, brake_bar;
};

// The last vcu_dv_actuators, on the inverter bus
Actuators actuators() {
  ksu::can::vcu_dv_actuators m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN2), &m));
  return {bool(m.vcu_dv_steering_enable), m.vcu_dv_steering_target,
          m.vcu_dv_brake_target};
}

} // namespace

TEST_CASE("[DT.2.2.2] vcu_dv_actuators: steering only in Driving, the "
          "brakes held before it") {
  Car car;
  FakeStack stack;
  stack.steer_deg = 12;
  stack.brake_bar = 7;

  SUBCASE("the DSMS off: nothing") {
    stack.run(car, 200);
    const Actuators a = actuators();
    CHECK_FALSE(a.steering_enable);
    CHECK(a.brake_bar == 0);
  }
  SUBCASE("Ready: the VCU holds the brakes, the steering idles") {
    stage(car, stack, dv::Mission::SKIDPAD);
    REQUIRE(car.vcu.dv_out.status == dv::Status::READY);
    const Actuators a = actuators();
    CHECK_FALSE(a.steering_enable);
    CHECK(a.steering_deg == 0);
    CHECK(a.brake_bar == doctest::Approx(dv::HOLD_BRAKE_BAR));
  }
  SUBCASE("Driving: the stack's, the steering held to its limit") {
    driving(car, stack);
    stack.run(car, 100);
    Actuators a = actuators();
    CHECK(a.steering_enable);
    CHECK(a.steering_deg == doctest::Approx(12).epsilon(0.01));
    CHECK(a.brake_bar == doctest::Approx(7).epsilon(0.01));
    stack.steer_deg = -90;
    stack.run(car, 100);
    a = actuators();
    CHECK(a.steering_deg == doctest::Approx(-dv::STEER_LIMIT_DEG));

    // Finished asked for while rolling (#543): still the stack's steering
    // and brakes, at least the hold's pressure; the VCU accepts Finished
    // only at a standstill
    stack.finished = true;
    stack.brake_bar = 50;
    stack.run(car, 100);
    a = actuators();
    CHECK(a.steering_enable);
    CHECK(a.brake_bar == doctest::Approx(50).epsilon(0.01));
    stack.brake_bar = 5; // too weak: the floor
    stack.run(car, 100);
    CHECK(actuators().brake_bar == doctest::Approx(dv::HOLD_BRAKE_BAR));
    stack.finished = false; // taken back: the stack's own again
    stack.run(car, 100);
    CHECK(actuators().brake_bar == doctest::Approx(5).epsilon(0.01));
  }
}

TEST_CASE("the SIL's Driverless System frames: in to dv_hardware, out the "
          "VCU's pins") {
  Car car;
  sim::SimInputs inputs;
  dv::Inputs hw;
  hw.mission = dv::Mission::AUTOCROSS;
  hw.dsms_on = true;
  hw.dsb_ok = true;
  hw.brakes_engaged = false;
  hw.go = true;
  hw.remote_stop = true;
  hw.steering_ok = false;
  hw.ebs = dv::Ebs::ARMED;
  can_message m;
  m.id = sim::SIM_DV_INPUTS;
  m.length = 8;
  sim::encode_dv(hw, m.buf.byte);
  REQUIRE(inputs.on_frame(m, 1000));

  inputs.apply(car, 1100);
  const dv::Inputs &got = car.vcu.dv_hardware;
  CHECK(got.mission == dv::Mission::AUTOCROSS);
  CHECK(got.dsms_on);
  CHECK(got.dsb_ok);
  CHECK_FALSE(got.brakes_engaged);
  CHECK(got.go);
  CHECK(got.remote_stop);
  CHECK_FALSE(got.steering_ok);
  CHECK(got.ebs == dv::Ebs::ARMED);
  CHECK_FALSE(inputs.fresh(1100)); // the pedals' frame is its own

  // Not heard for the timeout: all off
  inputs.apply(car, 1000 + sim::SIM_INPUTS_TIMEOUT_MS + 1);
  CHECK_FALSE(car.vcu.dv_hardware.dsms_on);
  CHECK(car.vcu.dv_hardware.ebs == dv::Ebs::UNAVAILABLE);

  dv::Outputs o;
  o.close_relay = true;
  o.light = dv::Light::BLUE;
  o.light_lit = true;
  o.alert_sound = true;
  uint8_t d[8];
  sim::encode_outputs(o, d);
  CHECK(d[0] == 0x07);
  CHECK(d[1] == uint8_t(dv::Light::BLUE));
}

#if VEHICLE_HAS_CASCADIA
TEST_CASE("[DO.1.1.1] the VectorNav quiet at the end: the motors' speed is "
          "the standstill (#543)") {
  Car car;
  FakeStack stack;
  driving(car, stack);
  stack.run(car, 500);
  stack.finished = true;
  stack.speed_ms = 0;
  stack.vectornav = false;

  SUBCASE("no motor speed heard either: no Finished") {
    stack.run(car, 1000);
    CHECK(car.vcu.dv_out.status == dv::Status::DRIVING);
    CHECK(car.vcu.dv_out.close_relay);
  }
  SUBCASE("the motor turning: no Finished") {
    stack.motor_rpm = 300;
    stack.run(car, 1000);
    CHECK(car.vcu.dv_out.status == dv::Status::DRIVING);
    CHECK(car.vcu.dv_out.close_relay);
  }
  SUBCASE("the motor stopped: Finished") {
    stack.motor_rpm = 0;
    stack.run(car, 1000);
    CHECK_FALSE(car.vcu.dv_out.close_relay);
    car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED;
    stack.run(car, 50);
    CHECK(car.vcu.dv_out.status == dv::Status::FINISHED);
  }
}

namespace {

// The stack's dv_regen_command: rl and rr (the EMRAX's two halves), now
void send_regen(double rl, double rr) {
  static ksu::can::Tx<ksu::can::dv_regen_command> regen; // its counter runs on
  regen.msg.dv_regen_rl = rl;
  regen.msg.dv_regen_rr = rr;
  can_message m;
  m.id = ksu::can::dv_regen_command::kId;
  m.length = regen.encode(m.buf.byte);
  sim::bus(TEENSY_CAN3).inject(m);
}

// What the VCU reports it commands, fl fr rl rr (vcu_motor_torque_commands)
ksu::can::vcu_motor_torque_commands motor_report() {
  ksu::can::vcu_motor_torque_commands m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  return m;
}

} // namespace

TEST_CASE("rwd_emrax in Driving: the stack's regen at the rear axle "
          "(docs/regen.md, \"rwd_emrax\"), bounded against its hydraulics") {
  const double ratio = vehicle::THIS.drives[0].gear_ratio;
  const double eff = vehicle::THIS.drives[0].gear_eff;
  const double b = vehicle::THIS.brake_bias_front;
  // The rear's most share at no deceleration (VectorNav's accel here is 0)
  const double s = (1 - car_model::FRONT_WEIGHT) - REGEN_REAR_SHARE_MARGIN;
  Car car;
  FakeStack stack;
  driving(car, stack);
  stack.speed_ms = 20;
  stack.motor_rpm = int(20 * 60 / WHEEL_CIRCUMFRANCE_M * ratio);
  stack.torque_nm = 0;
  stack.brake_bar = 40; // 600 N m of hydraulics
  // The stack's regen with its drive command, the BMS's limits every 800 ms
  auto run = [&](double rl, double rr, uint32_t ms, bool regen = true) {
    for (uint32_t t = 0; t < ms; t += 10) {
      if (t % 800 == 0)
        car.bms_charge_limit(200, 600);
      if (regen)
        send_regen(rl, rr);
      stack.run(car, 10);
    }
  };
  // 600 N m of hydraulics at the bias: 390 front, 210 rear
  const double room_motor =
      (s * 600 - (1 - b) * 600) / (1 - s) * eff / ratio;
  REQUIRE(room_motor > 20);

  // The two rear halves together, at the EMRAX
  run(10, 10, 300);
  CHECK(commanded_nm(car) == doctest::Approx(-20).epsilon(0.01));
  // ...reported back halved, as the stack asks
  CHECK(motor_report().vcu_motor_torque_rl == doctest::Approx(-10).epsilon(0.01));
  CHECK(motor_report().vcu_motor_torque_rr == doctest::Approx(-10).epsilon(0.01));
  CHECK(motor_report().vcu_motor_torque_fl == 0);

  SUBCASE("more than the balance allows on 600 N m of hydraulics: cut to it") {
    run(40, 40, 300);
    CHECK(commanded_nm(car) == doctest::Approx(-room_motor).epsilon(0.01));
  }
  SUBCASE("braking at 0.7 g: past the rear's ideal with the bias alone, none") {
    stack.accel_ms2 = -0.7 * car_model::G;
    run(40, 40, 300);
    CHECK(commanded_nm(car) == 0);
  }
  SUBCASE("the EMRAX turning backwards: none") {
    stack.motor_rpm = -1; // no longer sent: it stays as set here
    car.inverter_motor_rpm(-2000);
    run(10, 10, 300);
    CHECK(commanded_nm(car) == 0);
  }
  SUBCASE("the stack's pressure gone: no hydraulics, so no room for regen") {
    stack.brake_bar = 0;
    run(25, 25, 300);
    CHECK(commanded_nm(car) == 0);
  }
  SUBCASE("its regen frame quiet: none within its stale_after, not a fault") {
    run(0, 0, ksu::can::dv_regen_command::kStaleAfterMs + 30, false);
    CHECK(commanded_nm(car) == 0);
    CHECK(car.vcu.dv_out.stack_drives);
  }
  SUBCASE("the stack aborts: no regen, the hydraulics stop the car") {
    stack.abort = true;
    run(25, 25, 100);
    CHECK(commanded_nm(car) >= 0);
  }
}
#endif
