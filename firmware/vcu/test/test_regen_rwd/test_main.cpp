// Regen on rwd_emrax (docs/regen.md, "rwd_emrax"): the EMRAX through the
// Cascadia, on top of the hydraulics that act from the start of the brake
// pedal's travel, at the rear only. Sized on the AN1's line pressures, held
// below the rear's ideal share of the braking at the car's deceleration;
// the speed rule, the pack's limits, forward only, the pedals' rules.
#include <sim_test_main.hpp>

#include <car_model.hpp>
#include <cmath>
#include <drivetrain.hpp>
#include <sim_car.hpp>
#include <vehicle.hpp>

using sim::Car;

namespace {

constexpr double G = car_model::G;
const double B = vehicle::THIS.brake_bias_front; // 0.65
const double RATIO = vehicle::THIS.drives[0].gear_ratio;
const double EFF = vehicle::THIS.drives[0].gear_eff;
const double PER_KPA = car_model::MAX_BRAKE_TORQUE_NM / car_model::FULL_BRAKE_KPA;

// The EMRAX's rpm with the rear wheels rolling at `ms`
double rpm_at(double ms) { return ms * 60 / WHEEL_CIRCUMFRANCE_M * RATIO; }

struct Rolling {
  double speed = 20;      // m/s, VectorNav's and the rear wheels'
  double decel_g = 0.2;   // VectorNav's deceleration
  double kpa = 3000;      // both lines (< 0: the AN1 quiet)
  double charge_a = 200;  // the BMS's CCL (< 0: never sent again)
  int direction = 1;      // the EMRAX turning forward (1) or back (-1)
};

// The car rolling for `ms`: VectorNav and the AN1 every 10 ms, the BMS every
// 800 ms, as the real ones
void roll(Car &car, const Rolling &r, uint32_t ms) {
  car.inverter_motor_rpm(int16_t(r.direction * std::lround(rpm_at(r.speed))));
  for (uint32_t t = 0; t < ms; t += 10) {
    if (t % 800 == 0 && r.charge_a >= 0)
      car.bms_charge_limit(r.charge_a, 600);
    car.vectornav(r.speed, 0, -r.decel_g * G);
    if (r.kpa >= 0)
      car.brake_pressure(r.kpa, r.kpa);
    car.run_for(10);
  }
}

double commanded(Car &car) {
  Car::InverterCommand cmd{};
  REQUIRE(car.last_inverter_command(&cmd));
  return cmd.torque_nm;
}

// The rear's most share of the braking at this deceleration
double share_max(double decel_g) {
  return (1 - car_model::FRONT_WEIGHT) -
         car_model::CG_HEIGHT_M / car_model::WHEELBASE_M * decel_g -
         REGEN_REAR_SHARE_MARGIN;
}

// The regen the balance leaves room for, N m at the EMRAX, both lines at kpa
double expected_nm(double kpa, double decel_g) {
  const double f = B * kpa * PER_KPA, r = (1 - B) * kpa * PER_KPA;
  const double s = share_max(decel_g);
  const double room = (s * (f + r) - r) / (1 - s);
  return room > 0 ? room * EFF / RATIO : 0;
}

// Ready to drive at 20 m/s with the BMS heard, the brake on
void ready(Car &car, Rolling r = {}) {
  car.bms_charge_limit(200, 600);
  car.drive_to_rtd();
  car.set_brake(0.5);
  roll(car, r, 300);
}

} // namespace

TEST_CASE("rwd_emrax's car: the rear's ideal share, and where regen reaches 0") {
  CHECK(car_model::FRONT_WEIGHT == doctest::Approx(0.5));
  CHECK(car_model::CG_HEIGHT_M / car_model::WHEELBASE_M ==
        doctest::Approx(0.1703).epsilon(0.001));
  // The hydraulic bias alone at the limit: (0.5 - 0.05 - 0.35) / 0.1703
  const double zero_g = (car_model::FRONT_WEIGHT - REGEN_REAR_SHARE_MARGIN -
                         (1 - B)) /
                        (car_model::CG_HEIGHT_M / car_model::WHEELBASE_M);
  CHECK(zero_g == doctest::Approx(0.587).epsilon(0.002));
  CHECK(Drivetrain::rear_regen_room(390, 210, 0.58 * G) > 0);
  CHECK(Drivetrain::rear_regen_room(390, 210, 0.59 * G) == 0);
  CHECK(Drivetrain::rear_regen_room(390, 210, 1.2 * G) == 0);
  CHECK(Drivetrain::rear_regen_room(0, 0, 0) == 0);
}

TEST_CASE("rwd_emrax regenerates on top of its hydraulics: light, medium and "
          "hard braking, the rear's share never over its ideal less 0.05") {
  for (double decel_g : {0.0, 0.2, 0.45, 0.55, 0.6, 0.8, 1.2}) {
    CAPTURE(decel_g);
    Car car;
    Rolling r;
    r.decel_g = decel_g;
    ready(car, r);
    const double nm = -commanded(car);
    // To the command's 0.1 N m and VectorNav's codec
    const double e = expected_nm(3000, decel_g);
    CAPTURE(e);
    CHECK(std::fabs(nm - e) <= 0.15 + 0.02 * e);
    // Hydraulic plus regen, the rear's share of it
    const double f = B * 3000 * PER_KPA, rear = (1 - B) * 3000 * PER_KPA;
    const double regen = nm * RATIO / EFF;
    if (regen > 0)
      CHECK((rear + regen) / (f + rear + regen) <= share_max(decel_g) + 1e-3);
    if (decel_g < 0.5)
      CHECK(nm > 1); // light braking, where endurance's regen is
    if (decel_g >= 0.6)
      CHECK(nm == 0); // hard: the hydraulic bias alone, never more rear
  }
}

TEST_CASE("rwd_emrax's regen needs a real press: the AN1's line pressure, the "
          "BSE past its deadband, the sensors sane") {
  SUBCASE("the AN1 quiet: none") {
    Car car;
    Rolling r;
    r.kpa = -1;
    ready(car, r);
    CHECK(commanded(car) == 0);
  }
  SUBCASE("under 300 kPa: none") {
    Car car;
    Rolling r;
    r.kpa = 250;
    ready(car, r);
    CHECK(commanded(car) == 0);
  }
  SUBCASE("pressure, but the BSE in its deadband (the two disagree): none") {
    Car car;
    ready(car);
    car.set_brake(REGEN_BRAKE_DEADBAND / 2);
    roll(car, Rolling{}, 200);
    CHECK(commanded(car) == 0);
  }
}

TEST_CASE("rwd_emrax: the throttle as it always was, and no regen unless it's "
          "released") {
  Car car;
  ready(car);
  REQUIRE(commanded(car) < 0);
  SUBCASE("the throttle at 10 % with the brake: it drives (no brake override), "
          "no regen") {
    car.set_throttle(0.10);
    roll(car, Rolling{}, 200);
    CHECK(commanded(car) > 0);
  }
  SUBCASE("EV.4.7.1 latched (brake and over 25 % throttle): neither drive nor "
          "regen until the throttle's back under 5 %") {
    car.set_throttle(0.5);
    roll(car, Rolling{}, 200);
    REQUIRE(car.pedals.get_apps_bse_fault_ok_low());
    CHECK(commanded(car) == 0);
    car.set_throttle(0.10); // still latched
    roll(car, Rolling{}, 200);
    REQUIRE(car.pedals.get_apps_bse_fault_ok_low());
    CHECK(commanded(car) == 0);
    car.set_throttle(0);
    roll(car, Rolling{}, 200);
    CHECK(commanded(car) < 0);
  }
}

TEST_CASE("rwd_emrax: no regen turning backwards (a car sliding back is "
          "driven, not braked)") {
  Car car;
  Rolling r;
  r.direction = -1;
  ready(car, r);
  CHECK(commanded(car) == 0);
  CHECK(car.drivetrain.motor_torque(0) == 0);
}

TEST_CASE("[EV.3.3.3] rwd_emrax: none at 5 km/h or less, fading in to 8") {
  Car car;
  ready(car);
  Rolling r;
  SUBCASE("4.5 km/h: none") {
    r.speed = 4.5 / 3.6;
    roll(car, r, 200);
    CHECK(commanded(car) == 0);
  }
  SUBCASE("6.5 km/h: half") {
    r.speed = 6.5 / 3.6;
    roll(car, r, 200);
    CHECK(commanded(car) ==
          doctest::Approx(-0.5 * expected_nm(3000, 0.2)).epsilon(0.03));
  }
}

TEST_CASE("rwd_emrax's regen and the pack: the BMS's charge limit, the "
          "Cascadia's 60 A, EV.3.3.2's fade to 595 V") {
  SUBCASE("its charge limit: the power into the pack at most CCL x V") {
    Car car;
    Rolling r;
    r.charge_a = 5; // 5 A at 450 V: 2.25 kW
    ready(car, r);
    const double omega = rpm_at(20) * 2 * M_PI / 60;
    CHECK(-commanded(car) * omega * REGEN_EFFICIENCY <= 5 * 450 * 1.01);
    CHECK(commanded(car) < 0);
    CHECK(car.last_charge_limit() == 5); // ...and the Cascadia's own
  }
  SUBCASE("the CCL over 60 A: the Cascadia's 60 A, in the VCU's sum too") {
    Car car;
    ready(car);
    CHECK(car.last_charge_limit() == INVERTER_CHARGE_LIMIT);
    auto &dt = car.drivetrain;
    dt.set_hydraulic_brake(1000, 0); // front only: room for plenty of regen
    dt.command(-200, sim::now());
    const double omega = rpm_at(20) * 2 * M_PI / 60;
    CHECK(-dt.motor_torque(0) * omega * REGEN_EFFICIENCY ==
          doctest::Approx(INVERTER_CHARGE_LIMIT * 450).epsilon(0.01));
  }
  SUBCASE("590 V on the bus: half; 596 V: none") {
    Car car;
    ready(car);
    car.inverter_bus_voltage(590);
    roll(car, Rolling{}, 200);
    CHECK(commanded(car) ==
          doctest::Approx(-0.5 * expected_nm(3000, 0.2)).epsilon(0.03));
    car.inverter_bus_voltage(596);
    roll(car, Rolling{}, 200);
    CHECK(commanded(car) == 0);
  }
}

TEST_CASE("rwd_emrax: the BMS's charge limit never heard, no regen") {
  Car car; // the sim repeats what it's sent, so a car never sent it
  car.drive_to_rtd();
  car.set_brake(0.5);
  Rolling r;
  r.charge_a = -1;
  roll(car, r, 300);
  CHECK(commanded(car) == 0);
  CHECK(car.last_charge_limit() == 0);
}

TEST_CASE("rwd_emrax: a rear wheel locking takes its regen away") {
  Car car;
  ready(car);
  REQUIRE(commanded(car) < 0);
  // The rear wheels at 15 m/s with the car at 20: 25 % slip
  for (int t = 0; t < 20; t++) {
    car.inverter_motor_rpm(int16_t(rpm_at(15)));
    car.vectornav(20, 0, -0.2 * G);
    car.brake_pressure(3000, 3000);
    car.run_for(10);
  }
  CHECK(commanded(car) == doctest::Approx(0).epsilon(0.01));
}

TEST_CASE("rwd_emrax: leaving ready to drive, no regen") {
  Car car;
  ready(car);
  REQUIRE(commanded(car) < 0);
  car.inverter_bus_voltage(0); // the tractive system gone
  roll(car, Rolling{}, 600);
  CHECK(car.vcu.get_current_state() != READY_TO_DRIVE);
  CHECK(commanded(car) >= 0);
  // ...and forgotten (clear_commands), so vcu_motor_torque_commands reports none
  CHECK(car.drivetrain.motor_torque(0) == 0);
  ksu::can::vcu_motor_torque_commands m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  CHECK(m.vcu_motor_torque_rl == 0);
  CHECK(m.vcu_motor_torque_rr == 0);
}
