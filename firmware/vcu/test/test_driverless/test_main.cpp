// The Driverless System Status and the VCU's half of a driverless run
// (driverless.hpp, sim/AUTONOMY.md). Tests cite the rule they check, from
// the FSAE Driverless Supplement 2026.
#include <sim_test_main.hpp>

#include <driverless.hpp>

using dv::Ebs;
using dv::Light;
using dv::Mission;
using dv::Reason;
using dv::Status;

namespace {

// The hardware around the VCU, as simply as it behaves: the shutdown circuit
// closes through the DV relay and the remote stop, the EBS activates when
// the circuit opens after it's been closed, the DSB holds pressure when the
// VCU asks and the stack's not driving, and the TS is active only with the
// circuit closed (once someone presses the TS activation button)
struct Bench {
  dv::DriverlessSystem dv;
  dv::Inputs in;
  dv::Outputs out;
  uint32_t now = 0;
  bool ts_button = false;
  bool sdc_was_closed = false;
  // false: the test says when the VCU is in ready to drive (the buzzer gap,
  // the TS lost)
  bool auto_vehicle = true;

  Bench() {
    in.stack_alive = true;
    in.standstill = true;
  }

  // One 10 ms pass of the loop, then the hardware's answer. The EBS
  // activates the moment the circuit opens: nothing waits to decide
  void tick() {
    out = dv.step(in, now);
    const bool sdc_closed = out.close_relay && !in.remote_stop;
    if (sdc_closed)
      sdc_was_closed = true;
    else if (sdc_was_closed && in.ebs == Ebs::ARMED)
      in.ebs = Ebs::ACTIVATED;
    in.ts_active = sdc_closed && ts_button;
    // The VCU takes the car to ready to drive when asked (the buzzer first)
    if (auto_vehicle)
      in.vehicle_ready = out.ready_to_drive && in.ts_active;
    in.brakes_engaged =
        in.ebs == Ebs::ACTIVATED || (out.hold_brakes && in.dsb_ok);
    now += 10;
  }
  void run(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10)
      tick();
  }

  // The DSO stages the car: picks the mission, switches the DSMS on, the
  // DSB passes its startup check (arming the EBS), the TS goes active
  void stage(Mission m) {
    in.mission = m;
    in.dsms_on = true;
    in.dsb_ok = true;
    in.ebs = Ebs::ARMED;
    run(100);
    ts_button = true;
    run(100);
  }
  void press_go() {
    in.go = true;
    run(50);
    in.go = false;
    run(50);
  }
  // Staged, Ready for 5 s, Go: Driving, the car rolling
  void drive(Mission m) {
    stage(m);
    REQUIRE(dv.status() == Status::READY);
    run(dv::READY_BEFORE_GO_MS);
    press_go();
    REQUIRE(dv.status() == Status::DRIVING);
    in.standstill = false;
  }
  // The DSO lets the EBS go (the deactivation points) and switches off
  void reset() {
    in.ebs = Ebs::UNAVAILABLE;
    in.dsms_on = false;
    in.remote_stop = false;
    ts_button = false;
    sdc_was_closed = false;
    run(100);
  }
};

} // namespace

TEST_CASE("[DO.1.1.1] Off until the Driverless System is set up") {
  Bench b;
  b.run(1000);
  CHECK(b.dv.status() == Status::OFF);
  CHECK_FALSE(b.out.close_relay);
  CHECK(b.out.light == Light::OFF);
  CHECK_FALSE(b.out.alert_sound);

  SUBCASE("the manual driving mission is the driver's car") {
    b.stage(Mission::MANUAL);
    b.run(10000);
    CHECK(b.dv.status() == Status::OFF);
    CHECK_FALSE(b.out.close_relay);
    CHECK_FALSE(b.out.hold_brakes);
  }
  SUBCASE("no mission") {
    b.stage(Mission::NONE);
    CHECK(b.dv.status() == Status::OFF);
  }
}

TEST_CASE("[DO.1.1.1] Ready with every condition met, Off without any one") {
  for (int missing = -1; missing < 5; missing++) {
    CAPTURE(missing);
    Bench b;
    b.in.mission = Mission::AUTOCROSS;
    b.in.dsms_on = missing != 0;
    b.in.dsb_ok = missing != 1;
    b.in.ebs = missing == 2 ? Ebs::UNAVAILABLE : Ebs::ARMED;
    b.ts_button = missing != 3;
    if (missing == 4)
      b.in.mission = Mission::NONE;
    b.run(500);
    CHECK(b.dv.status() == (missing < 0 ? Status::READY : Status::OFF));
    if (missing < 0) {
      CHECK(b.out.close_relay);
      CHECK(b.out.hold_brakes);
      CHECK(b.out.light == Light::YELLOW);
      CHECK(b.out.light_lit);
      CHECK(b.dv.mission() == Mission::AUTOCROSS);
    }
  }
}

TEST_CASE("[DT.4] the DV relay closes only once the brakes hold pressure") {
  Bench b;
  b.in.mission = Mission::ACCELERATION;
  b.in.dsms_on = true;
  b.in.ebs = Ebs::ARMED;
  b.in.dsb_ok = true;
  b.out = b.dv.step(b.in, 0);
  CHECK_FALSE(b.out.close_relay); // asks for pressure first
  CHECK(b.out.hold_brakes);
  b.in.brakes_engaged = true;
  b.out = b.dv.step(b.in, 10);
  CHECK(b.out.close_relay);
}

TEST_CASE("[DD.3.2.2] Driving only by Go, after at least 5 s in Ready") {
  Bench b;
  b.stage(Mission::ACCELERATION);
  REQUIRE(b.dv.status() == Status::READY);

  SUBCASE("too soon: ignored, and it stays Ready") {
    b.run(dv::READY_BEFORE_GO_MS - 500);
    b.press_go();
    CHECK(b.dv.status() == Status::READY);
    CHECK_FALSE(b.out.stack_drives);
    b.run(500);
    b.press_go();
    CHECK(b.dv.status() == Status::DRIVING);
  }
  SUBCASE("a Go held from too soon doesn't count when 5 s pass") {
    b.run(dv::READY_BEFORE_GO_MS - 500);
    b.in.go = true;
    b.run(1000);
    CHECK(b.dv.status() == Status::READY);
  }
  SUBCASE("not without a stack to drive") {
    b.run(dv::READY_BEFORE_GO_MS);
    b.in.stack_alive = false;
    b.press_go();
    CHECK(b.dv.status() == Status::READY);
  }
  SUBCASE("in time") {
    b.run(dv::READY_BEFORE_GO_MS);
    b.press_go();
    CHECK(b.dv.status() == Status::DRIVING);
    CHECK(b.out.light == Light::YELLOW);
    // DD.3.2.3: the stack drives once the hold is over
    b.run(dv::DRIVING_HOLD_MS);
    CHECK(b.out.stack_drives);
    CHECK_FALSE(b.out.hold_brakes);
  }
}

TEST_CASE("[DD.3.2.2] ready to drive is asked for only by an accepted Go") {
  Bench b;
  b.stage(Mission::ACCELERATION);
  REQUIRE(b.dv.status() == Status::READY);
  b.run(dv::READY_BEFORE_GO_MS - 500);
  b.press_go(); // too soon
  CHECK_FALSE(b.out.ready_to_drive);
  b.run(1000);
  CHECK_FALSE(b.out.ready_to_drive); // Ready alone doesn't ask for it
  b.press_go();
  CHECK(b.out.ready_to_drive);
}

TEST_CASE("[DT.2.2.2] Driving, and the steering, wait for the VCU to be ready "
          "to drive") {
  Bench b;
  b.stage(Mission::ACCELERATION);
  b.run(dv::READY_BEFORE_GO_MS);
  b.in.go = true;
  b.tick();
  b.in.go = false;
  // Go taken; the buzzer's playing
  b.in.vehicle_ready = false;
  b.out = b.dv.step(b.in, b.now);
  CHECK(b.out.ready_to_drive);
  CHECK(b.dv.status() == Status::READY);
  CHECK_FALSE(b.out.stack_drives);
  b.in.vehicle_ready = true;
  b.out = b.dv.step(b.in, b.now + 10);
  CHECK(b.dv.status() == Status::DRIVING);
  CHECK_FALSE(b.out.stack_drives); // DD.3.2.3: not for the first 3 s
  b.out = b.dv.step(b.in, b.now + 10 + dv::DRIVING_HOLD_MS);
  CHECK(b.out.stack_drives);
}

TEST_CASE("[DD.3.2.3] the car doesn't start moving until it has been in "
          "Driving for 3 s") {
  Bench b;
  b.stage(Mission::ACCELERATION);
  b.run(dv::READY_BEFORE_GO_MS);
  b.press_go();
  REQUIRE(b.dv.status() == Status::DRIVING);
  // press_go ran 50 ms past the Go edge, of which Driving is the last ones
  const uint32_t driving_at = b.now;

  SUBCASE("for 3 s the stack is not let drive and the VCU holds the brakes") {
    while (b.now - driving_at < dv::DRIVING_HOLD_MS - 100) {
      b.tick();
      CHECK(b.dv.status() == Status::DRIVING);
      CHECK_FALSE(b.out.stack_drives);
      CHECK(b.out.hold_brakes);
      CHECK(b.out.close_relay);
    }
    b.run(300);
    CHECK(b.out.stack_drives);
    CHECK_FALSE(b.out.hold_brakes);
  }
  SUBCASE("the hold is not a fault: a quiet-then-fresh stack is fine") {
    b.run(dv::DRIVING_HOLD_MS + 500);
    CHECK(b.dv.status() == Status::DRIVING);
    CHECK(b.out.close_relay);
  }
  SUBCASE("a fault during the hold still ends in Emergency") {
    b.run(1000);
    b.in.stack_alive = false;
    b.run(100);
    CHECK_FALSE(b.out.close_relay);
    CHECK(b.dv.reason() == Reason::STACK_SILENT);
  }
}

TEST_CASE("[DD.3.2.3] the inspection is exempt: the wheels turn on stands, "
          "the car doesn't move") {
  Bench b;
  b.drive(Mission::INSPECTION);
  CHECK(b.out.stack_drives);
}

TEST_CASE("[DD.3.2.2] Go taken, then the TS lost before ready to drive: Go "
          "again") {
  Bench b;
  b.stage(Mission::ACCELERATION);
  b.run(dv::READY_BEFORE_GO_MS);
  b.in.go = true;
  b.tick();
  b.in.go = false;
  b.in.vehicle_ready = false;
  b.out = b.dv.step(b.in, b.now);
  REQUIRE(b.out.ready_to_drive);
  b.in.ts_active = false;
  b.out = b.dv.step(b.in, b.now + 10);
  CHECK_FALSE(b.out.ready_to_drive);
}

TEST_CASE("[DT.2.2.2][DD.3.2.2] Driving, the VCU out of ready to drive: the "
          "relay opens, and the old Go is gone") {
  Bench b;
  b.auto_vehicle = false;
  b.stage(Mission::ACCELERATION);
  b.run(dv::READY_BEFORE_GO_MS);
  b.in.vehicle_ready = true;
  b.press_go();
  REQUIRE(b.dv.status() == Status::DRIVING);
  b.in.standstill = false;

  b.in.vehicle_ready = false; // drop_out()
  b.tick();
  CHECK_FALSE(b.out.stack_drives);
  CHECK_FALSE(b.out.ready_to_drive);
  b.tick();
  CHECK_FALSE(b.out.close_relay);
  CHECK(b.dv.reason() == Reason::TS_LOST);

  // The TS back with the EBS still armed: no Go, no ready to drive
  b.in.ebs = Ebs::ARMED;
  b.in.vehicle_ready = true;
  b.run(1000);
  CHECK_FALSE(b.out.ready_to_drive);
  CHECK_FALSE(b.out.stack_drives);
}

TEST_CASE("[DD.3.2.2] Go taken, the buzzer playing, the car stops being "
          "ready: no ready to drive asked for any more") {
  Bench b;
  b.auto_vehicle = false;
  b.stage(Mission::ACCELERATION);
  b.run(dv::READY_BEFORE_GO_MS);
  b.in.go = true;
  b.tick();
  b.in.go = false;
  b.tick();
  CHECK(b.out.ready_to_drive); // the buzzer: the VCU isn't there yet
  CHECK(b.dv.status() == Status::READY);
  b.in.dsms_on = false;
  b.run(100);
  CHECK_FALSE(b.out.ready_to_drive);
}

TEST_CASE("[DT.2.2.2] the stack drives only when ready to drive") {
  Bench b;
  b.stage(Mission::SKIDPAD);
  for (int i = 0; i < 100; i++) {
    b.tick();
    CHECK_FALSE(b.out.stack_drives);
  }
  b.run(dv::READY_BEFORE_GO_MS);
  b.press_go();
  b.run(dv::DRIVING_HOLD_MS);
  CHECK(b.out.stack_drives);
  b.in.stack_finished = true;
  b.in.standstill = true;
  b.run(1000);
  REQUIRE(b.dv.status() == Status::FINISHED);
  CHECK_FALSE(b.out.stack_drives);
}

TEST_CASE("[DO.1.1.1] a standstill is one that lasts: a frame under the line "
          "while rolling doesn't open the relay") {
  Bench b;
  b.drive(Mission::ACCELERATION);
  b.run(4000);
  b.in.stack_finished = true;
  b.run(500);
  for (int i = 0; i < 50; ++i) { // every third frame under 0.1 m/s
    b.in.standstill = i % 3 == 0;
    b.tick();
    CHECK(b.out.close_relay);
    CHECK(b.dv.status() == Status::DRIVING);
  }
  b.in.standstill = true;
  b.run(dv::STANDSTILL_HOLD_MS - 20);
  CHECK(b.out.close_relay);
  b.run(500);
  CHECK(b.dv.status() == Status::FINISHED);
}

TEST_CASE("[DO.1.1.1] Finished: the mission done, at a standstill, the EBS "
          "activated") {
  Bench b;
  b.drive(Mission::ACCELERATION);
  b.run(4000);

  // The stack asks for Finished while still rolling (#543): not accepted
  // until the car stands (DO.1.1.1). The stack still drives (it brakes the
  // car itself), the relay stays closed, the VCU doesn't brake for it
  b.in.stack_finished = true;
  b.run(500);
  CHECK(b.dv.status() == Status::DRIVING);
  CHECK(b.out.stack_drives);
  CHECK(b.out.close_relay);
  CHECK_FALSE(b.out.hold_brakes);

  b.in.standstill = true;
  b.run(500);
  CHECK(b.dv.status() == Status::FINISHED);
  CHECK(b.dv.reason() == Reason::NONE);
  CHECK(b.out.light == Light::BLUE);
  CHECK(b.out.light_lit);
  CHECK_FALSE(b.out.alert_sound);

  SUBCASE("the stack going quiet once it's finished is no fault") {
    b.in.stack_alive = false;
    b.run(1000);
    CHECK(b.dv.status() == Status::FINISHED);
  }
  SUBCASE("the speed's noise at a standstill: Finished holds") {
    for (int i = 0; i < 20; ++i) {
      b.in.standstill = i % 3 != 0;
      b.tick();
      CHECK(b.dv.status() == Status::FINISHED);
    }
  }
  SUBCASE("a remote stop after it: Emergency") {
    b.in.remote_stop = true;
    b.run(100);
    CHECK(b.dv.status() == Status::EMERGENCY);
    CHECK(b.dv.reason() == Reason::REMOTE_STOP);
  }
}

TEST_CASE("[DO.1.3.2] inspection: Finished when the stack asks, 25 to 30 s "
          "after Go") {
  Bench b;
  b.stage(Mission::INSPECTION);
  b.run(dv::READY_BEFORE_GO_MS);
  b.auto_vehicle = false; // the VCU's buzzer before ready to drive
  b.press_go();
  const uint32_t go_at = b.now - 100; // press_go's Go edge
  REQUIRE(b.out.ready_to_drive);
  b.run(2150 - 100);
  CHECK(b.dv.status() == Status::READY);
  b.in.vehicle_ready = true;
  b.tick();
  REQUIRE(b.dv.status() == Status::DRIVING);
  const uint32_t driving_at = b.now - 10;
  // On stands: the drivetrain turns, the car (the VectorNav) stands. The
  // stack's sweep ends 26 s into Driving (InspectionDriver::kDriveS) and it
  // asks for Finished
  b.run(26000);
  CHECK(b.dv.status() == Status::DRIVING);
  CHECK(b.out.stack_drives);
  b.in.stack_finished = true;
  while (b.dv.status() != Status::FINISHED && b.now - go_at < 40000)
    b.tick();
  CHECK(b.dv.status() == Status::FINISHED);
  CHECK(b.now - driving_at >= 25000);
  CHECK(b.now - go_at <= 30000);
}

TEST_CASE("[DO.1.3.2] inspection: the stack never asks, the VCU's backstop "
          "ends it inside 30 s of Go") {
  Bench b;
  b.stage(Mission::INSPECTION);
  b.run(dv::READY_BEFORE_GO_MS);
  b.auto_vehicle = false;
  b.press_go();
  const uint32_t go_at = b.now - 100; // press_go's Go edge
  b.run(2150 - 100); // the buzzer: the worst case for a timer from Driving
  b.in.vehicle_ready = true;
  b.tick();
  REQUIRE(b.dv.status() == Status::DRIVING);

  SUBCASE("on stands, the car still: Finished") {
    b.in.standstill = true;
    while (b.dv.status() == Status::DRIVING && b.now - go_at < 40000)
      b.tick();
    CHECK(b.dv.status() == Status::FINISHED);
    CHECK(b.dv.reason() == Reason::NONE);
    CHECK(b.now - go_at >= 25000);
    CHECK(b.now - go_at <= 30000);
  }
  SUBCASE("the car moving: Emergency, inspection overrun") {
    b.in.standstill = false;
    while (b.dv.status() == Status::DRIVING && b.now - go_at < 40000)
      b.tick();
    CHECK(b.dv.status() == Status::EMERGENCY);
    CHECK(b.dv.reason() == Reason::INSPECTION_OVERRUN);
    CHECK(b.now - go_at >= dv::INSPECTION_END_MS);
    CHECK(b.now - go_at <= 30000);
  }
}

TEST_CASE("[DO.1.3.2] the backstop is the inspection's only") {
  Bench b;
  b.drive(Mission::AUTOCROSS);
  b.run(60000);
  CHECK(b.dv.status() == Status::DRIVING);
  CHECK(b.out.close_relay);
}

TEST_CASE("[DD.3.2.3] the stack's Finished in the 3 s hold isn't taken") {
  Bench b;
  b.drive(Mission::ACCELERATION);
  b.in.standstill = true; // standing at the line
  b.in.stack_finished = true;
  b.run(dv::DRIVING_HOLD_MS - 100);
  CHECK(b.dv.status() == Status::DRIVING);
  CHECK(b.out.close_relay);

  SUBCASE("taken back before the hold ends: the run goes on") {
    b.in.stack_finished = false;
    b.run(2000);
    CHECK(b.dv.status() == Status::DRIVING);
    CHECK(b.out.stack_drives);
  }
  SUBCASE("still asked for after the hold: Finished then") {
    b.run(500);
    CHECK(b.dv.status() == Status::FINISHED);
  }
}

TEST_CASE("the brake floor: once the stack asks for Finished, until it's "
          "accepted (#543)") {
  Bench b;
  b.drive(Mission::AUTOCROSS);
  b.run(4000);
  CHECK_FALSE(b.out.brake_floor);
  b.in.stack_finished = true;
  b.tick();
  CHECK(b.out.stack_drives);
  CHECK(b.out.brake_floor);
  b.in.standstill = true;
  b.run(500);
  REQUIRE(b.dv.status() == Status::FINISHED);
  CHECK_FALSE(b.out.brake_floor);
}

TEST_CASE("[DO.1.1.1] the stack's Finished while rolling: the stack still "
          "drives, and going quiet is still a fault (#543)") {
  Bench b;
  b.drive(Mission::AUTOCROSS);
  b.run(4000);
  b.in.stack_finished = true;
  b.run(1000);
  REQUIRE(b.dv.status() == Status::DRIVING);
  CHECK(b.out.stack_drives);

  SUBCASE("the stack goes quiet: Emergency, stack silent") {
    b.in.stack_alive = false;
    b.in.stack_finished = false; // its frames no longer valid
    b.run(50);
    CHECK_FALSE(b.out.close_relay);
    CHECK(b.dv.status() == Status::EMERGENCY);
    CHECK(b.dv.reason() == Reason::STACK_SILENT);
  }
  SUBCASE("the stack takes it back: Driving on, no Finished at the stop") {
    b.in.stack_finished = false;
    b.in.standstill = true;
    b.run(1000);
    CHECK(b.dv.status() == Status::DRIVING);
    CHECK(b.out.close_relay);
    b.in.stack_finished = true;
    b.run(500);
    CHECK(b.dv.status() == Status::FINISHED);
  }
  SUBCASE("a fault in the pass the car would have stood: Emergency") {
    b.in.standstill = true;
    b.run(dv::STANDSTILL_HOLD_MS - 10);
    b.in.steering_ok = false;
    b.run(500);
    CHECK(b.dv.status() == Status::EMERGENCY);
    CHECK(b.dv.reason() == Reason::STEERING_FAULT);
  }
}

TEST_CASE("[DO.1.1.1] the stack's Finished counts only in Driving") {
  Bench b;
  b.stage(Mission::ACCELERATION);
  b.in.stack_finished = true;
  b.run(dv::READY_BEFORE_GO_MS);
  CHECK(b.dv.status() == Status::READY);
  CHECK(b.out.close_relay);
}

TEST_CASE("[DT.3.3] the remote stop: Emergency, the alert sound") {
  Bench b;
  b.drive(Mission::EBS_TEST);
  b.run(3000);
  b.in.remote_stop = true;
  b.tick();
  CHECK_FALSE(b.out.close_relay);
  while (b.dv.status() != Status::EMERGENCY && b.now < 60000)
    b.tick();
  REQUIRE(b.dv.status() == Status::EMERGENCY);
  CHECK(b.dv.reason() == Reason::REMOTE_STOP);
  CHECK(b.out.light == Light::BLUE);
  CHECK_FALSE(b.out.stack_drives);

  SUBCASE("[DT.1.4.2] the sound: 1-5 Hz at 50%, for 8-10 s") {
    const uint32_t start = b.now - 10; // the pass that went to Emergency
    uint32_t on = 0, edges = 0, last_on = 0;
    bool was = false;
    for (uint32_t t = start; t < start + 15000; t += 10) {
      if (t != start)
        b.tick();
      on += b.out.alert_sound;
      edges += b.out.alert_sound && !was;
      was = b.out.alert_sound;
      if (b.out.alert_sound)
        last_on = t;
    }
    const uint32_t sounding_ms = last_on + 10 - start;
    CHECK(sounding_ms >= 8000);
    CHECK(sounding_ms <= 10000);
    const double hz = edges * 1000.0 / sounding_ms;
    CHECK(hz >= 1);
    CHECK(hz <= 5);
    CHECK(on * 10.0 / sounding_ms == doctest::Approx(0.5).epsilon(0.1));
  }
  SUBCASE("letting the remote stop go doesn't end it") {
    b.in.remote_stop = false;
    b.in.standstill = true;
    b.in.stack_finished = true;
    b.run(1000);
    CHECK(b.dv.status() == Status::EMERGENCY);
  }
}

TEST_CASE("[DO.1.1.3] the lights flash in Driving and Emergency") {
  Bench b;
  b.drive(Mission::AUTOCROSS);
  int toggles = 0;
  bool was = b.out.light_lit;
  for (int i = 0; i < 200; i++) {
    b.tick();
    toggles += b.out.light_lit != was;
    was = b.out.light_lit;
  }
  CHECK(toggles >= 4); // 2 s: at least 1 Hz
  CHECK(toggles <= 20); // at most 5 Hz
}

TEST_CASE("faults while driving: the relay opens, Emergency, and why") {
  struct Case {
    const char *name;
    void (*fault)(Bench &);
    Reason reason;
  };
  const Case cases[] = {
      {"the stack goes quiet", [](Bench &b) { b.in.stack_alive = false; },
       Reason::STACK_SILENT},
      {"the steering faults", [](Bench &b) { b.in.steering_ok = false; },
       Reason::STEERING_FAULT},
      {"the DSB's monitoring fails", [](Bench &b) { b.in.dsb_ok = false; },
       Reason::DSB_FAULT},
      {"the DSMS is switched off", [](Bench &b) { b.in.dsms_on = false; },
       Reason::DSMS_OFF},
      {"the mission switch moves",
       [](Bench &b) { b.in.mission = Mission::SKIDPAD; },
       Reason::MISSION_CHANGED},
      {"the EBS activates on its own",
       [](Bench &b) { b.in.ebs = Ebs::ACTIVATED; }, Reason::EBS_TRIGGERED},
  };
  for (const Case &c : cases) {
    CAPTURE(c.name);
    Bench b;
    b.drive(Mission::AUTOCROSS);
    b.run(2000);
    c.fault(b);
    b.run(50);
    CHECK_FALSE(b.out.close_relay);
    CHECK(b.dv.status() == Status::EMERGENCY);
    CHECK(b.dv.reason() == c.reason);

    // Stopped, and the stack (if it's still there) says it's done: still
    // Emergency. Finished is only a mission this ended
    b.in.standstill = true;
    b.in.stack_finished = true;
    b.run(1000);
    CHECK(b.dv.status() == Status::EMERGENCY);
  }
}

TEST_CASE("[DT.3.1.3] the DSB failing in Ready: Emergency") {
  Bench b;
  b.stage(Mission::SKIDPAD);
  REQUIRE(b.dv.status() == Status::READY);
  b.in.dsb_ok = false; // the DSB loses pressure
  b.run(200);
  CHECK(b.dv.status() == Status::EMERGENCY);
  CHECK(b.dv.reason() == Reason::DSB_FAULT);
}

TEST_CASE("one run per DSMS cycle; the next run starts clean") {
  Bench b;
  b.drive(Mission::ACCELERATION);
  b.in.stack_alive = false;
  b.run(500);
  REQUIRE(b.dv.status() == Status::EMERGENCY);

  // The EBS released, the DSMS still on: Off, and the relay stays open
  b.in.ebs = Ebs::UNAVAILABLE;
  b.in.stack_alive = true;
  b.run(500);
  CHECK(b.dv.status() == Status::OFF);
  b.in.ebs = Ebs::ARMED; // the startup check passed again
  b.sdc_was_closed = false;
  b.run(500);
  CHECK_FALSE(b.out.close_relay);
  CHECK(b.dv.status() == Status::OFF);
  CHECK(b.dv.reason() == Reason::STACK_SILENT); // kept for dv_status

  // The DSMS off and on: a new run
  b.reset();
  CHECK(b.dv.status() == Status::OFF);
  CHECK(b.dv.mission() == Mission::NONE);
  b.in.standstill = true;
  b.drive(Mission::ACCELERATION);
  CHECK(b.dv.reason() == Reason::NONE);
}

TEST_CASE("the brakes letting go before driving: Emergency") {
  dv::DriverlessSystem d;
  dv::Inputs in;
  in.mission = Mission::SKIDPAD;
  in.dsms_on = true;
  in.ebs = Ebs::ARMED;
  in.dsb_ok = true;
  in.brakes_engaged = true;
  in.ts_active = true;
  in.stack_alive = true;
  d.step(in, 0);
  REQUIRE(d.step(in, 10).status == Status::READY);
  in.brakes_engaged = false;
  CHECK_FALSE(d.step(in, 20).close_relay);
  CHECK(d.reason() == Reason::BRAKE_RELEASED);
  in.ebs = Ebs::ACTIVATED;
  CHECK(d.step(in, 30).status == Status::EMERGENCY);
}

TEST_CASE("[DT.3.2.2] the EBS activating with its cause: the cause is why") {
  // The EBS activates the moment the DSB fails, so the VCU hears both in
  // the same frame: the DSB's fault is the reason, not the EBS
  Bench b;
  b.drive(Mission::AUTOCROSS);
  b.in.dsb_ok = false;
  b.in.ebs = Ebs::ACTIVATED;
  b.tick();
  CHECK_FALSE(b.out.close_relay);
  CHECK(b.dv.status() == Status::EMERGENCY);
  CHECK(b.dv.reason() == Reason::DSB_FAULT);
}

// The stack ends the run (#539, dv_abort): the stack decides every driving
// matter, the VCU only supervises. Its abort is one more fault: the relay
// opens, the EBS brakes, Emergency until the EBS is released (DO.1.1.1, its
// flowchart: the EBS activated without the mission finished is Emergency)
TEST_CASE("[DO.1.1.1] the stack's abort mid-run: Emergency, the stack's reason") {
  Bench b;
  b.drive(Mission::TRACKDRIVE);
  b.run(3000);
  b.in.stack_abort = true;
  b.in.stack_abort_reason = dv::AbortReason::OFF_COURSE;
  b.tick();
  CHECK_FALSE(b.out.close_relay); // the same pass
  CHECK_FALSE(b.out.stack_drives);
  b.tick(); // the EBS answers the circuit
  REQUIRE(b.dv.status() == Status::EMERGENCY);
  CHECK(b.dv.reason() == Reason::STACK_ABORT);
  CHECK(b.dv.abort_reason() == dv::AbortReason::OFF_COURSE);
  CHECK(b.out.light == Light::BLUE);
  CHECK(b.out.alert_sound); // DT.1.4.2
  CHECK_FALSE(b.out.ready_to_drive);

  SUBCASE("it holds: stopped, the abort gone, the stack finished") {
    b.in.standstill = true;
    b.in.stack_abort = false;
    b.in.stack_abort_reason = dv::AbortReason::NONE;
    b.in.stack_finished = true;
    b.run(2000);
    CHECK(b.dv.status() == Status::EMERGENCY);
    CHECK(b.dv.reason() == Reason::STACK_ABORT);
    CHECK(b.dv.abort_reason() == dv::AbortReason::OFF_COURSE);
    CHECK_FALSE(b.out.close_relay);
  }
  SUBCASE("Go again does nothing") {
    b.in.stack_abort = false;
    b.run(dv::READY_BEFORE_GO_MS);
    b.press_go();
    CHECK(b.dv.status() == Status::EMERGENCY);
    CHECK_FALSE(b.out.close_relay);
  }
  SUBCASE("Off once the EBS is released; the stack still aborting: no new run") {
    b.reset();
    CHECK(b.dv.status() == Status::OFF);
    b.stage(Mission::TRACKDRIVE); // a new DSMS cycle
    CHECK_FALSE(b.out.close_relay);
    CHECK(b.dv.status() == Status::OFF);
    b.in.stack_abort = false; // the stack restarted
    b.in.stack_abort_reason = dv::AbortReason::NONE;
    b.run(100);
    CHECK(b.out.close_relay);
    CHECK(b.dv.status() == Status::READY);
    CHECK(b.dv.reason() == Reason::NONE);
    CHECK(b.dv.abort_reason() == dv::AbortReason::NONE);
  }
}

TEST_CASE("[DO.1.1.1] the stack's abort in Ready and before it: Emergency") {
  Bench b;
  SUBCASE("in Ready, before Go") {
    b.stage(Mission::AUTOCROSS);
    REQUIRE(b.dv.status() == Status::READY);
    b.run(2000);
  }
  SUBCASE("the relay closed, the TS not yet active (Off)") {
    b.in.mission = Mission::AUTOCROSS;
    b.in.dsms_on = true;
    b.in.dsb_ok = true;
    b.in.ebs = Ebs::ARMED;
    b.run(100);
    REQUIRE(b.out.close_relay);
    REQUIRE(b.dv.status() == Status::OFF);
  }
  b.in.stack_abort = true;
  b.in.stack_abort_reason = dv::AbortReason::STACK_FAULT;
  b.run(20);
  CHECK_FALSE(b.out.close_relay);
  CHECK(b.dv.status() == Status::EMERGENCY);
  CHECK(b.dv.reason() == Reason::STACK_ABORT);
  CHECK(b.dv.abort_reason() == dv::AbortReason::STACK_FAULT);
  b.in.stack_abort = false;
  b.run(dv::READY_BEFORE_GO_MS);
  b.press_go();
  CHECK(b.dv.status() == Status::EMERGENCY);
}

TEST_CASE("the stack aborting before the relay closes: it never closes") {
  Bench b;
  b.in.stack_abort = true;
  b.in.stack_abort_reason = dv::AbortReason::PERCEPTION_LOST;
  b.stage(Mission::ACCELERATION);
  b.run(dv::READY_BEFORE_GO_MS);
  b.press_go();
  CHECK_FALSE(b.out.close_relay);
  CHECK(b.dv.status() == Status::OFF);
  CHECK_FALSE(b.out.ready_to_drive);
  CHECK(b.out.hold_brakes); // the DSB still holds the car
  // Said, so the DSO knows why the car never reaches Ready
  CHECK(b.dv.abort_holds_relay());
  CHECK(b.dv.held_reason() == dv::AbortReason::PERCEPTION_LOST);
  CHECK(b.dv.reason() == Reason::NONE); // no run to have ended
  // The stack restarted: the relay closes, nothing held
  b.in.stack_abort = false;
  b.in.stack_abort_reason = dv::AbortReason::NONE;
  b.run(100);
  CHECK(b.out.close_relay);
  CHECK(b.dv.status() == Status::READY);
  CHECK_FALSE(b.dv.abort_holds_relay());
  CHECK(b.dv.held_reason() == dv::AbortReason::NONE);
}

TEST_CASE("the stack's abort with its Finished asked, before the "
          "standstill: Emergency") {
  Bench b;
  b.drive(Mission::AUTOCROSS);
  b.run(1000);
  b.in.stack_finished = true;
  b.run(500); // braking, still rolling
  REQUIRE(b.out.close_relay);
  b.in.stack_abort = true;
  b.in.stack_abort_reason = dv::AbortReason::OFF_COURSE;
  b.in.standstill = true; // stopping as it aborts
  b.run(500);
  CHECK(b.dv.status() == Status::EMERGENCY);
  CHECK(b.dv.reason() == Reason::STACK_ABORT);
}

TEST_CASE("repeated aborts: one Emergency, the first reason kept") {
  Bench b;
  b.drive(Mission::TRACKDRIVE);
  b.run(1000);
  b.in.stack_abort = true;
  b.in.stack_abort_reason = dv::AbortReason::PERCEPTION_LOST;
  b.run(20);
  REQUIRE(b.dv.status() == Status::EMERGENCY);
  const uint32_t at = b.now - 10;
  // The abort coming and going, with other reasons: nothing changes, and the
  // alert sound runs its 9 s once, not restarted by each
  for (int i = 0; i < 1500; i++) {
    b.in.stack_abort = i % 7 < 3;
    b.in.stack_abort_reason =
        i % 2 ? dv::AbortReason::OFF_COURSE : dv::AbortReason::STACK_FAULT;
    b.tick();
    CHECK(b.dv.status() == Status::EMERGENCY);
    CHECK_FALSE(b.out.close_relay);
  }
  CHECK(b.dv.reason() == Reason::STACK_ABORT);
  CHECK(b.dv.abort_reason() == dv::AbortReason::PERCEPTION_LOST);
  CHECK(b.now - at > dv::ALERT_MS);
  CHECK_FALSE(b.out.alert_sound);
}

TEST_CASE("an earlier fault stays the reason: the remote stop, then the abort") {
  Bench b;
  b.drive(Mission::AUTOCROSS);
  b.run(1000);
  b.in.remote_stop = true;
  b.in.stack_abort = true;
  b.in.stack_abort_reason = dv::AbortReason::OFF_COURSE;
  b.run(50);
  CHECK(b.dv.status() == Status::EMERGENCY);
  CHECK(b.dv.reason() == Reason::REMOTE_STOP);
  CHECK(b.dv.abort_reason() == dv::AbortReason::NONE);
}

TEST_CASE("[DO.1.1.1] the stack's abort after Finished: Finished holds") {
  // The relay is open, the EBS activated, the mission finished at a
  // standstill and the remote stop didn't open the circuit: still the
  // flowchart's Finished. There's no run left to end
  Bench b;
  b.drive(Mission::AUTOCROSS);
  b.run(dv::DRIVING_HOLD_MS + 1000); // past the hold (DD.3.2.3)
  b.in.stack_finished = true;
  b.in.standstill = true;
  b.run(500);
  REQUIRE(b.dv.status() == Status::FINISHED);
  b.in.stack_abort = true;
  b.in.stack_abort_reason = dv::AbortReason::STACK_FAULT;
  b.run(1000);
  CHECK(b.dv.status() == Status::FINISHED);
  CHECK(b.dv.reason() == Reason::NONE);
  CHECK(b.dv.abort_reason() == dv::AbortReason::NONE);
  CHECK_FALSE(b.out.alert_sound);
}

// DD.3.2.3's 3 s hold (#511) with the stack's abort (#539): the hold only keeps
// the stack from driving; the faults and the abort are checked all through it
TEST_CASE("[DD.3.2.3] the stack's abort during the 3 s hold: the relay opens, "
          "Emergency") {
  Bench b;
  b.drive(Mission::AUTOCROSS);
  b.in.standstill = true; // the car stands through the hold
  b.run(dv::DRIVING_HOLD_MS / 2);
  REQUIRE(b.dv.status() == Status::DRIVING);
  REQUIRE_FALSE(b.out.stack_drives); // in the hold
  REQUIRE(b.out.hold_brakes);
  // The stack's post-abort command is 0 torque and 50 bar: what the hold
  // wants anyway, so it mustn't be taken as the hold being kept
  b.in.stack_abort = true;
  b.in.stack_abort_reason = dv::AbortReason::STACK_FAULT;
  b.tick();
  CHECK_FALSE(b.out.close_relay); // the same pass, mid-hold
  b.tick();
  CHECK(b.dv.status() == Status::EMERGENCY);
  CHECK(b.dv.reason() == Reason::STACK_ABORT);
  CHECK(b.dv.abort_reason() == dv::AbortReason::STACK_FAULT);
  // The hold running out changes nothing: no Driving, the stack never drives
  b.run(dv::DRIVING_HOLD_MS);
  CHECK(b.dv.status() == Status::EMERGENCY);
  CHECK_FALSE(b.out.stack_drives);
  CHECK_FALSE(b.out.close_relay);
}

TEST_CASE("[DD.3.2.3] the stack's abort after the 3 s hold, mid-run: "
          "Emergency") {
  Bench b;
  b.drive(Mission::AUTOCROSS);
  b.run(dv::DRIVING_HOLD_MS + 500);
  REQUIRE(b.out.stack_drives); // past the hold, driving
  b.in.stack_abort = true;
  b.in.stack_abort_reason = dv::AbortReason::OFF_COURSE;
  b.tick();
  CHECK_FALSE(b.out.close_relay);
  CHECK_FALSE(b.out.stack_drives);
  b.tick();
  CHECK(b.dv.status() == Status::EMERGENCY);
  CHECK(b.dv.reason() == Reason::STACK_ABORT);
  CHECK(b.dv.abort_reason() == dv::AbortReason::OFF_COURSE);
}
