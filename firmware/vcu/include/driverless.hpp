#pragma once
// The Driverless System Status (FSAE Driverless Supplement 2027, DO.1.1) and
// the VCU's half of a driverless run: when it closes the Driverless System
// relay in the shutdown circuit, when the stack may drive, whether the
// stack's Finished is accepted, and what the status lights and the alert
// sound show.
// docs/driverless.md has the diagrams, sim/AUTONOMY.md the plan; tests cite
// the rule they check.
//
// The stack decides, the VCU executes (#543). Every driving decision is the
// stack's: the mission, when it's done (it stops the car and asks for
// Finished), and when a run can't go on (dv_abort: off course, perception
// gone for good, its own fault; STACK_ABORT, #539). This keeps only what the
// rules make the Driverless System's and what must act whatever the stack
// says: the watchdog on the stack (silent: Emergency), the safety reactions
// (the remote stop, the DSMS, the mission switch, the EBS and DSB checks, the
// TS lost), the rules' timings (5 s before Go, the 3 s hold) and the
// flowchart's conditions on Finished (a standstill). Its only way to stop the
// car is the relay: opening it opens the shutdown circuit, and the EBS
// (hardware) brakes. So every fault ends the same way, relay open, EBS
// activated, Emergency.
//
// The flowchart (DO.1.1.1), as step() answers it:
//   EBS activated (opened after passing the startup check, DO.1.1.2)?
//     yes: mission finished (the stack asked, at a standstill), and the
//          shutdown circuit not opened by the remote stop -> Finished,
//          otherwise Emergency
//     no:  ready to drive (Go accepted, and the VCU is there) -> Driving
//          mission selected, DSMS on, DSB checks good, TS active and the
//          brakes engaged -> Ready
//          otherwise -> Off
// Two things the flowchart leaves to us: Emergency holds until the EBS is
// released (a remote stop let go doesn't make it Finished again), and a
// mission is finished only when this accepted the stack's Finished, never
// because the car happens to be stopped when a fault opens the circuit.
#include <stdint.h>

namespace dv {

// What the mission switch selects (DO.1.2.1). MANUAL is the driver's car:
// the Driverless System stays Off
enum class Mission : uint8_t {
  NONE = 0,
  MANUAL = 1,
  INSPECTION = 2,
  EBS_TEST = 3,
  ACCELERATION = 4,
  SKIDPAD = 5,
  AUTOCROSS = 6,
  TRACKDRIVE = 7,
};
// A mission the Driverless System drives
bool driverless(Mission m);

enum class Status : uint8_t {
  OFF = 0,
  READY = 1,
  DRIVING = 2,
  EMERGENCY = 3,
  FINISHED = 4,
};

// The EBS, as its monitor reports it (DO.1.1.2)
enum class Ebs : uint8_t {
  UNAVAILABLE = 0, // released, or the startup check not passed
  ARMED = 1,       // passed the startup check; opens the circuit -> brakes
  ACTIVATED = 2,   // the circuit opened after passing the check
};

// Why the last run went to Emergency (dv_status). Kept until the next
// run starts
enum class Reason : uint8_t {
  NONE = 0,
  REMOTE_STOP = 1,     // the remote stop opened the circuit
  STACK_SILENT = 2,    // while driving, the stack's commands stale or bad
  DSB_FAULT = 3,       // the DSB's monitoring failed
  STEERING_FAULT = 4,
  DSMS_OFF = 5,        // the DSMS switched off with the relay closed
  MISSION_CHANGED = 6, // the mission switch moved with the relay closed
  BRAKE_RELEASED = 7,  // the brakes let go before driving
  EBS_TRIGGERED = 8,   // activated without this opening the relay (lost
                       // power, the TS's own shutdown, ...)
  TS_LOST = 9,         // the VCU left ready to drive while driving (the TS
                       // dropped out)
  STACK_ABORT = 10,    // the stack ended the run (dv_abort): off course,
                       // perception gone for good, its own fault
  INSPECTION_OVERRUN = 11, // the inspection still Driving at its backstop
                           // (DO.1.3.2), the car not at a standstill
};

// Why the stack ended the run (dv_drive_command's dv_abort_reason), for the
// log: the VCU keeps it with STACK_ABORT and acts the same on every one
enum class AbortReason : uint8_t {
  NONE = 0, // an abort with no reason given is still an abort
  OFF_COURSE = 1,
  PERCEPTION_LOST = 2,
  STACK_FAULT = 3,
};

enum class Light : uint8_t { OFF = 0, YELLOW = 1, BLUE = 2 };

// DD.3.2.2: Ready at least this long before Go counts
constexpr uint32_t READY_BEFORE_GO_MS = 5000;
// DD.3.2.3: the car must not start moving until the Driverless System has
// been in Driving this long. The stack plans its start; this is the VCU's
// check: for this long the stack doesn't drive and the VCU holds the brakes.
// The inspection is exempt: it turns the wheels on stands, the car stays put
constexpr uint32_t DRIVING_HOLD_MS = 3000;
// DO.1.3.2: the inspection goes to Finished 25-30 s after Go. Its length is
// the stack's (it asks for Finished after its 26 s sweep); this is the VCU's
// backstop, from Go (the rule's start, and the earlier of Go and Driving, so
// the buzzer can't push it late): still Driving this long after Go, the VCU
// ends it, Finished at a standstill, otherwise Emergency (INSPECTION_OVERRUN).
// 0.5 s short of 30 s leaves the EBS its time to answer the relay (it
// activates within DT.3.2's 200 ms) and the status to show it
constexpr uint32_t INSPECTION_END_MS = 29500;
// DT.1.4.2: the alert sound's length (8-10 s) and both it and the flashing
// lights' half period (1-5 Hz at 50%; the rules give the lights no rate, so
// they share the sound's)
constexpr uint32_t ALERT_MS = 9000;
constexpr uint32_t FLASH_HALF_PERIOD_MS = 250; // 2 Hz
// At a standstill below this speed, m/s (the VCU's, from VectorNav)
constexpr double STANDSTILL_SPEED_MS = 0.1;
// ... for this long without a break: the VectorNav's speed is noisy, and a
// frame over the line mustn't make or break a standstill. The stack's
// Finished is accepted only then (DO.1.1.1). Finished, once there, holds
// without it (only the remote stop takes it to Emergency)
constexpr uint32_t STANDSTILL_HOLD_MS = 200;
// vcu_dv_actuators: the pressure the DSB holds when the VCU holds the
// brakes, bar, and the most the steering is sent either way, deg at the
// front wheels. Both stand-ins until the actuators are designed
constexpr double HOLD_BRAKE_BAR = 20;
constexpr double STEER_LIMIT_DEG = 30;

// What the VCU knows each pass, from its own inputs, the dash, the remote
// stop and the stack
struct Inputs {
  Mission mission = Mission::NONE; // the mission switch
  bool dsms_on = false;            // the Driverless System Master Switch
  Ebs ebs = Ebs::UNAVAILABLE;
  bool dsb_ok = false;        // the DSB's monitoring, good
  bool ts_active = false;     // tractive system active
  bool brakes_engaged = false; // the DSB holding pressure
  bool go = false;             // the remote stop's Go button
  bool vehicle_ready = false;  // the VCU is in ready to drive (the inverter's
                               // on, the buzzer's done)
  bool remote_stop = false;    // the remote stop has opened the circuit
  bool stack_alive = false;    // the stack's commands are fresh and valid
  // The stack asks for Finished: its mission done, the car stopped by it.
  // Accepted in Driving at a standstill that lasts; until then it drives on
  bool stack_finished = false;
  // The stack ends the run (dv_abort, or a reason without it): from any
  // good frame that's fresh, settled or not. With the relay closed it opens
  // it (Emergency); with the relay open it keeps it open. A corrupt frame
  // never clears it: it isn't read, and while driving it is itself a fault
  bool stack_abort = false;
  AbortReason stack_abort_reason = AbortReason::NONE;
  bool steering_ok = true;
  bool standstill = false; // every wheel stopped
};

struct Outputs {
  Status status = Status::OFF;
  // Close the Driverless System relay. Open, with the EBS armed, it
  // activates the EBS
  bool close_relay = false;
  // Go was accepted (DD.3.2.2): the VCU takes the car to ready to drive, as
  // the RTD button does in the driver's car. Held until the run ends
  bool ready_to_drive = false;
  // The stack's commands go to the actuators (Driving only, DT.2.2.2, and not
  // until DRIVING_HOLD_MS into it, DD.3.2.3)
  bool stack_drives = false;
  // The VCU holds the DSB's pressure itself (Driverless Mode, not driving)
  bool hold_brakes = false;
  // The stack drives and has asked for Finished: the brakes get at least
  // HOLD_BRAKE_BAR, its pressure or the hold's, whichever is more, until the
  // VCU accepts (a weak brake mustn't leave the car creeping for ever)
  bool brake_floor = false;
  Light light = Light::OFF;
  bool light_lit = false; // the light's on at this instant (it may flash)
  bool alert_sound = false; // the sound's on at this instant
};

class DriverlessSystem {
public:
  // Every pass of the loop
  Outputs step(const Inputs &in, uint32_t now_ms);

  Status status() const { return current; }
  Reason reason() const { return why; }
  // The stack's reason, when reason() is STACK_ABORT (NONE otherwise)
  AbortReason abort_reason() const { return abort_why; }
  // The stack is asking for an abort before this run's relay has closed: the
  // relay stays open (the car never reaches Ready), and this is its reason
  bool abort_holds_relay() const { return abort_held; }
  AbortReason held_reason() const { return held_why; }
  // The mission locked in when the relay closed (NONE when it's open)
  Mission mission() const { return locked; }

private:
  Status decide(const Inputs &in) const;
  // Open the relay for `r` (NONE: the mission's finished)
  void open_relay(Reason r);
  void start_over(); // the DSMS off and the EBS released: a new run

  Status current = Status::OFF;
  Reason why = Reason::NONE;
  AbortReason abort_why = AbortReason::NONE;
  bool abort_held = false; // the stack's abort holding the relay open before it closed
  AbortReason held_why = AbortReason::NONE;
  Mission locked = Mission::NONE;
  bool relay = false;
  bool relay_opened = false; // opened this run: stays open until start_over
  bool ready_to_drive = false;
  bool finished = false; // the stack's Finished accepted
  bool emergency = false; // latched until the EBS is released
  bool last_go = false;
  uint32_t ready_since_ms = 0;
  uint32_t driving_since_ms = 0;
  uint32_t go_at_ms = 0; // Go accepted (DD.3.2.2): the inspection's backstop
  uint32_t emergency_since_ms = 0;
  uint32_t moving_at_ms = 0; // the last pass not at a standstill
  bool stopped = false;      // at a standstill for STANDSTILL_HOLD_MS
};

} // namespace dv
