// The Driverless System in the VCU: the stack's dv_drive_command in over the
// DAQ bus, vcu_dv_status out, and a run through the whole firmware. The
// hardware that isn't on CAN yet (the DSMS, the EBS, the remote stop) is
// set on the VCU directly, as the board's glue will.
#include <doctest.h>

#include <driverless.hpp>
#include <sim_car.hpp>

using sim::Car;

namespace {

// The autonomy stack, sending its command at 100 Hz while `talking`, and
// VectorNav its speed with it
struct FakeStack {
  ksu::can::Tx<ksu::can::dv_drive_command> tx;
  bool talking = true;
  bool finished = false;
  double speed_ms = 0;

  void send() {
    tx.msg.dv_torque_request = 50;
    tx.msg.dv_mission_finished = finished;
    can_message m;
    m.id = ksu::can::dv_drive_command::kId;
    m.length = tx.encode(m.buf.byte);
    sim::bus(TEENSY_CAN3).inject(m);
  }

  void run(Car &car, uint32_t ms) {
    for (uint32_t i = 0; i < ms; i++) {
      if (sim::now() % 10 == 0) {
        if (talking)
          send();
        car.vectornav(speed_ms, 0, 0);
      }
      car.run_for(1);
    }
  }
};

struct DvStatus {
  int status, mission, reason, ebs, rejected;
  bool relay, stack_drives, stack_alive;
};

DvStatus dv_status() {
  ksu::can::vcu_dv_status m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  return {m.vcu_dv_state,       m.vcu_dv_mission,
          m.vcu_dv_reason,       m.vcu_dv_ebs,
          m.vcu_dv_rejected_frames, bool(m.vcu_dv_relay_closed),
          bool(m.vcu_dv_stack_drives), bool(m.vcu_dv_stack_alive)};
}

// The DSO stages the car for `m`: the DSMS on, the DSB checked and holding,
// the EBS armed, the TS active
void stage(Car &car, FakeStack &stack, dv::Mission m) {
  car.drive_to_rtd(); // the TS active (the DV start sequence comes later)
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
  stack.run(car, 50);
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
  CHECK(s.stack_drives);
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
    CHECK(s.relay); // still rolling
    CHECK_FALSE(s.stack_drives);
    stack.speed_ms = 0;
    stack.run(car, 100);
    s = dv_status();
    CHECK_FALSE(s.relay);
    car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED;
    stack.run(car, 50);
    s = dv_status();
    CHECK(s.status == int(dv::Status::FINISHED));
    CHECK(s.reason == int(dv::Reason::NONE));
  }
}
