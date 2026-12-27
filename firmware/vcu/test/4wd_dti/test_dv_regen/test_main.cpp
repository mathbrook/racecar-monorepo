// The stack's regen in Driverless Mode (docs/regen.md, "Driverless"):
// dv_regen_command asks each hub motor for its regen, the VCU only bounds
// it (the speed rule, the BMS's charge limit and pack voltage, each motor's
// limit, the hydraulic bias) and never takes it outside Driving.
#include <sim_test_main.hpp>

#include <cmath>
#include <driverless.hpp>
#include <sim_car.hpp>
#include <vehicle.hpp>

using sim::Car;

namespace {

double hub_rpm_at(double ms) {
  return ms * 60 / WHEEL_CIRCUMFRANCE_M * vehicle::HUB_RATIO;
}

// The autonomy stack: dv_drive_command and dv_regen_command at 100 Hz, and
// the car rolling at speed_ms (VectorNav and every hub)
struct Stack {
  ksu::can::Tx<ksu::can::dv_drive_command> drive;
  ksu::can::Tx<ksu::can::dv_regen_command> regen;
  bool talking = true, regen_talking = true;
  double torque_nm = 0, brake_bar = 0;
  double regen_nm[4] = {}; // fl, fr, rl, rr at the motor
  bool abort = false;
  double speed_ms = 0;

  void send() {
    drive.msg.dv_torque_request = torque_nm;
    drive.msg.dv_brake_pressure = brake_bar;
    drive.msg.dv_abort = abort;
    can_message m;
    m.id = ksu::can::dv_drive_command::kId;
    m.length = drive.encode(m.buf.byte);
    if (talking)
      sim::bus(TEENSY_CAN3).inject(m);
    regen.msg.dv_regen_fl = regen_nm[0];
    regen.msg.dv_regen_fr = regen_nm[1];
    regen.msg.dv_regen_rl = regen_nm[2];
    regen.msg.dv_regen_rr = regen_nm[3];
    can_message r;
    r.id = ksu::can::dv_regen_command::kId;
    r.length = regen.encode(r.buf.byte);
    if (talking && regen_talking)
      sim::bus(TEENSY_CAN3).inject(r);
  }
  void run(Car &car, uint32_t ms) {
    for (uint32_t i = 0; i < ms; i++) {
      if (sim::now() % 10 == 0) {
        send();
        car.vectornav(speed_ms, 0, 0);
        for (size_t h = 0; h < Car::HUBS; h++)
          car.hub_rpm(h, hub_rpm_at(speed_ms));
      }
      car.run_for(1);
    }
  }
  void ask_all(double nm) {
    for (double &r : regen_nm)
      r = nm;
  }
};

// Staged, Go, through the 3 s hold: the stack drives at speed_ms
void to_driving(Car &car, Stack &stack, double charge_a = 200) {
  car.bms_charge_limit(charge_a, 600);
  car.drive_to_ts_active();
  auto &hw = car.vcu.dv_hardware;
  hw.mission = dv::Mission::TRACKDRIVE;
  hw.dsms_on = true;
  hw.ebs = dv::Ebs::ARMED;
  hw.dsb_ok = true;
  hw.brakes_engaged = true;
  hw.steering_ok = true;
  stack.run(car, 200 + dv::READY_BEFORE_GO_MS);
  hw.go = true;
  stack.run(car, 50);
  hw.go = false;
  stack.run(car, RTD_BUZZER_DURATION_MS + 200 + dv::DRIVING_HOLD_MS);
  hw.brakes_engaged = false;
  REQUIRE(car.vcu.driverless.status() == dv::Status::DRIVING);
  REQUIRE(car.vcu.dv_out.stack_drives);
  // The BMS's charger message every 800 ms, as the Orion
  car.bms_charge_limit(charge_a, 600);
}

double total(Car &car) {
  double t = 0;
  for (size_t i = 0; i < Car::HUBS; i++)
    t += car.last_hub_torque(i);
  return t;
}

// Every 500 ms the BMS's limit again, so it never goes stale
void run_with_bms(Car &car, Stack &stack, uint32_t ms, double charge_a = 200) {
  for (uint32_t t = 0; t < ms; t += 500) {
    car.bms_charge_limit(charge_a, 600);
    stack.run(car, ms - t < 500 ? ms - t : 500);
  }
}

const double B = vehicle::THIS.brake_bias_front;

} // namespace

TEST_CASE("Driving: each motor's regen as the stack asks, the brake over its "
          "torque") {
  Car car;
  Stack stack;
  stack.speed_ms = 15;
  to_driving(car, stack);
  stack.torque_nm = 200; // and it still asks for torque: braking wins
  stack.regen_nm[0] = stack.regen_nm[1] = 6;
  stack.regen_nm[2] = stack.regen_nm[3] = 6 * (1 - B) / B;
  run_with_bms(car, stack, 200);
  CHECK(car.last_hub_torque(0) == doctest::Approx(-6).epsilon(0.01));
  CHECK(car.last_hub_torque(1) == doctest::Approx(-6).epsilon(0.01));
  CHECK(car.last_hub_torque(2) ==
        doctest::Approx(-6 * (1 - B) / B).epsilon(0.01));
  // Reported back on vcu_motor_torque_commands, for the stack's hydraulics
  ksu::can::vcu_motor_torque_commands m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  CHECK(m.vcu_motor_torque_fl == doctest::Approx(-6).epsilon(0.01));
  // No regen asked: its torque again
  stack.ask_all(0);
  run_with_bms(car, stack, 100);
  CHECK(total(car) > 0);
}

TEST_CASE("each motor held to its limit at its speed") {
  Car car;
  Stack stack;
  stack.speed_ms = 25;
  to_driving(car, stack, 1000);
  stack.ask_all(40); // more than any F-MOT has
  run_with_bms(car, stack, 200, 1000);
  const double curve =
      motors::max_torque_nm(motors::DTI_FMOT, hub_rpm_at(25));
  CHECK(car.last_hub_torque(0) == doctest::Approx(-curve).epsilon(0.01));
  CHECK(car.last_hub_torque(0) >= -motors::DTI_FMOT.peak_torque_nm - 0.01);
}

TEST_CASE("the rear's share held to the hydraulic bias's: never more rearward") {
  Car car;
  Stack stack;
  stack.speed_ms = 15;
  to_driving(car, stack);
  stack.ask_all(8); // half and half: more to the rear than the bias
  run_with_bms(car, stack, 200);
  const double front = -(car.last_hub_torque(0) + car.last_hub_torque(1));
  const double rear = -(car.last_hub_torque(2) + car.last_hub_torque(3));
  CHECK(front == doctest::Approx(16).epsilon(0.01));
  CHECK(rear == doctest::Approx(16 * (1 - B) / B).epsilon(0.01));
  // More to the front than the bias: as asked
  stack.regen_nm[2] = stack.regen_nm[3] = 1;
  run_with_bms(car, stack, 200);
  CHECK(car.last_hub_torque(2) == doctest::Approx(-1).epsilon(0.01));
  // Rear only: none (the hydraulics' balance can't be kept)
  stack.regen_nm[0] = stack.regen_nm[1] = 0;
  stack.regen_nm[2] = stack.regen_nm[3] = 8;
  run_with_bms(car, stack, 200);
  CHECK(total(car) == doctest::Approx(0).epsilon(0.001));
}

TEST_CASE("[EV.3.3.3] the stack's regen: none at 5 km/h or less, fading in to "
          "8 km/h") {
  Car car;
  Stack stack;
  stack.speed_ms = 15;
  to_driving(car, stack);
  stack.regen_nm[0] = stack.regen_nm[1] = 5;
  stack.speed_ms = 1.38;
  run_with_bms(car, stack, 100);
  CHECK(total(car) == 0);
  stack.speed_ms = 6.5 / 3.6;
  run_with_bms(car, stack, 100);
  CHECK(car.last_hub_torque(0) == doctest::Approx(-2.5).epsilon(0.02));
  stack.speed_ms = 8.0 / 3.6;
  run_with_bms(car, stack, 100);
  CHECK(car.last_hub_torque(0) == doctest::Approx(-5).epsilon(0.02));
}

TEST_CASE("the BMS's charge limit: held to it, none when it allows none") {
  Car car;
  Stack stack;
  stack.speed_ms = 20;
  to_driving(car, stack, 20); // 20 A at 450 V: 9 kW into the pack
  stack.regen_nm[0] = stack.regen_nm[1] = 20;
  run_with_bms(car, stack, 200, 20);
  const double omega = hub_rpm_at(20) * 2 * M_PI / 60;
  const double into_pack_w = -total(car) * omega * REGEN_EFFICIENCY;
  CHECK(into_pack_w <= 20 * 450.0 + 20);
  CHECK(into_pack_w > 0.95 * 20 * 450.0);
  // The cells at their maximum: the BMS allows no charge (not heard at all
  // is the same path, test_regen)
  run_with_bms(car, stack, 200, 0);
  CHECK(total(car) == 0);
}

TEST_CASE("[EV.3.3.2] high SOC: the pack near 600 V takes no regen") {
  Car car;
  Stack stack;
  stack.speed_ms = 20;
  to_driving(car, stack);
  stack.regen_nm[0] = stack.regen_nm[1] = 5;
  // A full pack: 144 cells at 4.2 V is 604.8 V, over the fade
  for (size_t i = 0; i < Car::HUBS; i++)
    car.hub_bus_voltage(i, 604.8);
  run_with_bms(car, stack, 200);
  CHECK(total(car) == 0);
  // Half way through the fade: half of it
  for (size_t i = 0; i < Car::HUBS; i++)
    car.hub_bus_voltage(i, (REGEN_BUS_V_FADE + REGEN_BUS_V_MAX) / 2);
  run_with_bms(car, stack, 200);
  CHECK(car.last_hub_torque(0) == doctest::Approx(-2.5).epsilon(0.02));
}

TEST_CASE("the regen frame quiet: no regen, the stack still drives") {
  Car car;
  Stack stack;
  stack.speed_ms = 15;
  to_driving(car, stack);
  stack.regen_nm[0] = stack.regen_nm[1] = 5;
  run_with_bms(car, stack, 100);
  REQUIRE(total(car) < 0);
  stack.regen_talking = false;
  run_with_bms(car, stack, ksu::can::dv_regen_command::kStaleAfterMs + 30);
  CHECK(total(car) == 0);
  CHECK(car.vcu.driverless.status() == dv::Status::DRIVING);
}

TEST_CASE("[DT.3.2] an emergency while regenerating: the regen stops at once, "
          "the EBS's hydraulics brake") {
  Car car;
  Stack stack;
  stack.speed_ms = 15;
  to_driving(car, stack);
  stack.regen_nm[0] = stack.regen_nm[1] = 5;
  run_with_bms(car, stack, 100);
  REQUIRE(total(car) < 0);

  SUBCASE("the remote stop") { car.vcu.dv_hardware.remote_stop = true; }
  SUBCASE("the stack's abort") { stack.abort = true; }
  SUBCASE("the stack silent") { stack.talking = false; }
  // The relay opens: the stack no longer drives, no regen from that pass
  run_with_bms(car, stack, ksu::can::dv_drive_command::kStaleAfterMs + 30);
  CHECK_FALSE(car.vcu.dv_out.close_relay);
  CHECK_FALSE(car.vcu.dv_out.stack_drives);
  CHECK(total(car) == 0);
  for (size_t i = 0; i < Car::HUBS; i++) {
    Car::HubCommand c{};
    REQUIRE(car.last_hub_command(i, &c));
    CHECK(c.ac_current_a == 0);
  }
  // ...and the EBS's hydraulics stop the car: Emergency
  car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED;
  run_with_bms(car, stack, 100);
  CHECK(car.vcu.driverless.status() == dv::Status::EMERGENCY);
  // And the stack's regen asked for again does nothing
  stack.talking = true;
  run_with_bms(car, stack, 200);
  CHECK(total(car) == 0);
}

TEST_CASE("out of READY_TO_DRIVE while regenerating: it reports giving "
          "none, not the regen it last sent") {
  Car car;
  Stack stack;
  stack.speed_ms = 15;
  to_driving(car, stack);
  stack.regen_nm[0] = stack.regen_nm[1] = 5;
  run_with_bms(car, stack, 100);
  ksu::can::vcu_motor_torque_commands m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  REQUIRE(m.vcu_motor_torque_fl < 0);
  // Driverless Mode ends (the DSMS off): back to energized at once, no
  // command that pass. The stack's hydraulics read this report
  car.vcu.dv_hardware.dsms_on = false;
  run_with_bms(car, stack, 50);
  REQUIRE(car.vcu.get_current_state() != READY_TO_DRIVE);
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  CHECK(m.vcu_motor_torque_fl == 0);
  CHECK(m.vcu_motor_torque_fr == 0);
  CHECK(car.vcu.drivetrain->motor_torque(0) == 0);
}

TEST_CASE("before Driving (the hold): the stack's regen isn't taken") {
  Car car;
  Stack stack;
  stack.speed_ms = 15;
  stack.ask_all(5);
  car.bms_charge_limit(200, 600);
  car.drive_to_ts_active();
  auto &hw = car.vcu.dv_hardware;
  hw.mission = dv::Mission::TRACKDRIVE;
  hw.dsms_on = true;
  hw.ebs = dv::Ebs::ARMED;
  hw.dsb_ok = true;
  hw.brakes_engaged = true;
  hw.steering_ok = true;
  stack.run(car, 200 + dv::READY_BEFORE_GO_MS);
  hw.go = true;
  stack.run(car, 50);
  hw.go = false;
  stack.run(car, RTD_BUZZER_DURATION_MS + 500);
  REQUIRE(car.vcu.driverless.status() == dv::Status::DRIVING);
  REQUIRE_FALSE(car.vcu.dv_out.stack_drives);
  CHECK(total(car) == 0);
}
