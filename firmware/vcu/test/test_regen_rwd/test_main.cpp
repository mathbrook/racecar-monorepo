// Regen on rwd_emrax (docs/regen.md, "rwd_emrax"): the EMRAX through the
// Cascadia, on top of the hydraulics that act from the start of the brake
// pedal's travel, at the rear only. The speed rule, the pack's limits, and
// the rear's share of all the braking held to max_rear_brake_share.
#include <sim_test_main.hpp>

#include <car_model.hpp>
#include <cmath>
#include <sim_car.hpp>
#include <vehicle.hpp>

using sim::Car;

namespace {

const double B = vehicle::THIS.brake_bias_front;      // 0.65
const double S = vehicle::THIS.max_rear_brake_share;  // 0.55
const double RATIO = vehicle::THIS.drives[0].gear_ratio;
const double EFF = vehicle::THIS.drives[0].gear_eff;

// The EMRAX's rpm with the rear wheels rolling at `ms`
double rpm_at(double ms) { return ms * 60 / WHEEL_CIRCUMFRANCE_M * RATIO; }

// The car rolling at `ms`, the rear wheels too, for `ms_run`: VectorNav every
// 10 ms, the BMS's limits every 800 ms, as the real ones
void roll(Car &car, double ms, uint32_t ms_run, double charge_a = 200) {
  car.inverter_motor_rpm(int16_t(std::lround(rpm_at(ms))));
  for (uint32_t t = 0; t < ms_run; t += 10) {
    if (t % 800 == 0 && charge_a >= 0)
      car.bms_charge_limit(charge_a, 600);
    car.vectornav(ms, 0, -8);
    car.run_for(10);
  }
}

double commanded(Car &car) {
  Car::InverterCommand cmd{};
  REQUIRE(car.last_inverter_command(&cmd));
  return cmd.torque_nm;
}

// What the pedal's regen should be at this travel, N m at the EMRAX: the
// balance's room on the hydraulics past the deadband
double expected_nm(double travel) {
  const double past = (travel - REGEN_BRAKE_DEADBAND) / (1 - REGEN_BRAKE_DEADBAND);
  const double hydraulic = past * car_model::MAX_BRAKE_TORQUE_NM;
  return (S - (1 - B)) / (1 - S) * hydraulic * EFF / RATIO;
}

// Ready to drive at 20 m/s with the BMS heard
void ready(Car &car) {
  car.bms_charge_limit(200, 600);
  car.drive_to_rtd();
  roll(car, 20, 200);
}

} // namespace

TEST_CASE("rwd_emrax regenerates on top of its hydraulics: no regen travel, "
          "the rear's share capped") {
  REQUIRE(vehicle::THIS.regen_brake_travel == 0);
  REQUIRE(S > 1 - B);
  Car car;
  ready(car);
  car.set_brake(0.5);
  roll(car, 20, 200);
  CHECK(commanded(car) == doctest::Approx(-expected_nm(0.5)).epsilon(0.01));
  CHECK(commanded(car) < -60);

  SUBCASE("the brake overrides the throttle") {
    car.set_throttle(0.8);
    roll(car, 20, 200);
    CHECK(commanded(car) < 0);
  }
  SUBCASE("released: none, and the throttle drives again") {
    car.set_brake(0);
    car.set_throttle(0.5);
    roll(car, 20, 200);
    CHECK(commanded(car) > 0);
  }
  SUBCASE("in the deadband: none") {
    car.set_brake(REGEN_BRAKE_DEADBAND / 2);
    roll(car, 20, 200);
    CHECK(commanded(car) == 0);
  }
}

TEST_CASE("rwd_emrax's regen keeps the rear's share of all the braking at "
          "most max_rear_brake_share (x10: brake travel)") {
  Car car;
  ready(car);
  for (int i = 1; i <= 10; i++) {
    const double travel = i / 10.0;
    CAPTURE(travel);
    car.set_brake(travel);
    roll(car, 20, 100);
    const double regen_wheel = -commanded(car) * RATIO / EFF;
    const double hydraulic = travel * car_model::MAX_BRAKE_TORQUE_NM;
    CHECK(regen_wheel >= 0);
    const double rear = (1 - B) * hydraulic + regen_wheel;
    CHECK(rear / (hydraulic + regen_wheel) <= S + 1e-3);
  }
}

TEST_CASE("the balance check binds on its own: a bigger ask is cut to the "
          "room on the hydraulics") {
  Car car;
  ready(car);
  auto &dt = car.drivetrain;
  dt.set_hydraulic_brake(600);
  dt.command(-200, sim::now()); // N m at the EMRAX, far over the room
  const double room = (S - (1 - B)) / (1 - S) * 600 * EFF / RATIO;
  CHECK(dt.motor_torque(0) == doctest::Approx(-room).epsilon(1e-6));
  dt.set_hydraulic_brake(0); // no hydraulics: regen alone would be all rear
  dt.command(-50, sim::now());
  CHECK(dt.motor_torque(0) == 0);
}

TEST_CASE("[EV.3.3.3] rwd_emrax: none at 5 km/h or less, fading in to 8") {
  Car car;
  ready(car);
  car.set_brake(0.5);
  SUBCASE("4.5 km/h: none") {
    roll(car, 4.5 / 3.6, 200);
    CHECK(commanded(car) == 0);
  }
  SUBCASE("6.5 km/h: half") {
    roll(car, 6.5 / 3.6, 200);
    CHECK(commanded(car) ==
          doctest::Approx(-0.5 * expected_nm(0.5)).epsilon(0.02));
  }
  SUBCASE("no VectorNav: none") {
    car.inverter_motor_rpm(int16_t(rpm_at(20)));
    car.run_for(500);
    CHECK(commanded(car) == 0);
  }
}

TEST_CASE("rwd_emrax's regen and the pack: the BMS's charge limit, and "
          "EV.3.3.2's fade to 595 V") {
  Car car;
  ready(car);
  car.set_brake(0.5);
  SUBCASE("its charge limit: the power into the pack at most CCL x V") {
    roll(car, 20, 200, 10); // 10 A at 450 V: 4.5 kW
    const double omega = rpm_at(20) * 2 * M_PI / 60;
    CHECK(-commanded(car) * omega * REGEN_EFFICIENCY <= 10 * 450 * 1.01);
    CHECK(commanded(car) < 0);
    // ...and the Cascadia holds it itself: its 0x202 charge limit
    roll(car, 20, 200, 10);
    CHECK(car.last_charge_limit() == 10);
  }
  SUBCASE("the Cascadia's charge limit no more than the old 60 A") {
    roll(car, 20, 200, 200);
    CHECK(car.last_charge_limit() == INVERTER_CHARGE_LIMIT);
  }
  SUBCASE("590 V on the bus: half; 596 V: none") {
    car.inverter_bus_voltage(590);
    roll(car, 20, 200);
    CHECK(commanded(car) ==
          doctest::Approx(-0.5 * expected_nm(0.5)).epsilon(0.02));
    car.inverter_bus_voltage(596);
    roll(car, 20, 200);
    CHECK(commanded(car) == 0);
  }
}

TEST_CASE("rwd_emrax: the BMS's charge limit never heard, no regen") {
  Car car; // the sim repeats what it's sent, so a car never sent it
  car.drive_to_rtd();
  car.set_brake(0.5);
  roll(car, 20, 300, -1);
  CHECK(commanded(car) == 0);
  CHECK(car.last_charge_limit() == 0);
}

TEST_CASE("rwd_emrax: a rear wheel locking takes its regen away") {
  Car car;
  ready(car);
  car.set_brake(0.8);
  roll(car, 20, 200);
  REQUIRE(commanded(car) < 0);
  // The rear wheels at 15 m/s with the car at 20: 25 % slip
  for (int t = 0; t < 20; t++) {
    car.inverter_motor_rpm(int16_t(rpm_at(15)));
    car.vectornav(20, 0, -8);
    car.run_for(10);
  }
  CHECK(commanded(car) == doctest::Approx(0).epsilon(0.01));
}

TEST_CASE("rwd_emrax: leaving ready to drive, no regen") {
  Car car;
  ready(car);
  car.set_brake(0.5);
  roll(car, 20, 200);
  REQUIRE(commanded(car) < 0);
  car.inverter_bus_voltage(0); // the tractive system gone
  roll(car, 20, 600);
  CHECK(car.vcu.get_current_state() != READY_TO_DRIVE);
  CHECK(commanded(car) >= 0);
  // ...and forgotten (clear_commands), so vcu_motor_torque_commands reports none
  CHECK(car.drivetrain.motor_torque(0) == 0);
  ksu::can::vcu_motor_torque_commands m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  CHECK(m.vcu_motor_torque_rl == 0);
  CHECK(m.vcu_motor_torque_rr == 0);
}
