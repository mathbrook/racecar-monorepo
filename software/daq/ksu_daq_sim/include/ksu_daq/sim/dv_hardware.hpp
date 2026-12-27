#pragma once

// The Driverless System's hardware, as stubs for the big sim (sim/AUTONOMY.md, "Stub
// actuators"): the steering actuator, the DSB and its EBS, the remote stop, the DSMS and the
// mission switch. None of it is designed yet, so each is deliberately simple: a command, a
// first-order or rate-limited response, its state reported back. A real design changes the
// numbers in Params, not the interface.
//
// They talk to the VCU's SIL as the hardware would talk to the VCU (firmware/vcu
// docs/driverless.md):
//   - in: vcu_dv_actuators (the inverter bus: the steering's enable and target, the DSB's
//     pressure) and SIM_VCU_OUTPUTS (vcan_sim: the DV relay, what the VCU's pin would do);
//   - out: SIM_DV_INPUTS (vcan_sim: what the VCU's pins and the actuators would tell it).
// The frames' layout is firmware/vcu lib/vcu_sim/sim_inputs.hpp's.

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace ksu_daq::sim::dv {

// The mission switch (FSAE DV DO.1.2.1), as the VCU numbers them (dv::Mission)
enum class Mission : uint8_t {
  kNone = 0,
  kManual = 1,
  kInspection = 2,
  kEbsTest = 3,
  kAcceleration = 4,
  kSkidpad = 5,
  kAutocross = 6,
  kTrackdrive = 7,
};
// "inspection", "ebs-test", "acceleration", "skidpad", "autocross", "trackdrive", "manual"
std::optional<Mission> mission_from_name(std::string_view name);
std::string_view mission_name(Mission m);

// The EBS, as its monitor reports it (dv::Ebs)
enum class Ebs : uint8_t { kUnavailable = 0, kArmed = 1, kActivated = 2 };

// The status light's colour (dv::Light)
enum class Light : uint8_t { kOff = 0, kYellow = 1, kBlue = 2 };

constexpr uint32_t kSimDvInputs = 0x702;   // to the SIL
constexpr uint32_t kSimVcuOutputs = 0x710; // from it

struct Params {
  double steer_rate_deg_s = 180; // the front wheels' slew rate (~800 deg/s at the wheel)
  double steer_max_deg = 30;     // the front wheels' lock
  double dsb_tau_s = 0.05;       // the DSB's pressure lag
  double engaged_bar = 15;       // at or over this, the brakes are engaged
  double startup_check_s = 0.5;  // the DSB holds engaged this long: the EBS's startup check
  // The EBS activates the moment it has a reason; its pressure then builds with this lag.
  // DT.3.2's 200 ms is a limit on the hardware, checked against the pressure
  double ebs_bar = 80;
  double ebs_tau_s = 0.05;
  double go_hold_s = 0.3;        // how long a press of Go reads pressed
};

// What the VCU last sent the hardware
struct VcuCommands {
  bool relay_closed = false;      // SIM_VCU_OUTPUTS: the DV relay
  bool actuators_fresh = false;   // vcu_dv_actuators heard within its stale_after
  bool steering_enable = false;
  double steering_target_deg = 0;
  double brake_target_bar = 0;
};

// SIM_VCU_OUTPUTS, decoded
struct VcuOutputs {
  bool relay_closed = false;
  bool light_lit = false;
  bool alert_sound = false;
  Light light = Light::kOff;
};
VcuOutputs decode_vcu_outputs(const uint8_t data[8]);

// What the sim can break: flags on the stubs, so a test can check each ends in Emergency
struct Faults {
  bool steering_stuck = false;  // it stops moving, and says so
  // It runs to full lock whatever it's told, and says nothing: the car leaves the line, which
  // only the stack can see (its supervisor ends the run, #539)
  bool steering_runaway = false;
  bool dsb_fault = false;       // it loses pressure, and its monitoring says so
  bool ebs_power_loss = false;  // the EBS loses power: it brakes (DT.3.2.2)
  bool brake_released = false;  // the DSB lets go of its pressure, and says nothing
};

class DvHardware {
 public:
  explicit DvHardware(Params params = {}) : p_(params) {}

  // The DSO: the DSMS and the mission switch
  void set_dsms(bool on) { dsms_ = on; }
  void select(Mission m) { mission_ = m; }
  // The remote stop: Go reads pressed for a moment; Stop opens the shutdown circuit and
  // stays open
  void press_go() { go_left_s_ = p_.go_hold_s; }
  void press_stop() { stopped_ = true; }
  // The EBS let go at its deactivation points, and the remote stop reset: ready for another
  // run
  void release();

  Faults faults;

  // One step of `dt` seconds with the VCU's latest commands
  void step(double dt, const VcuCommands& vcu);

  bool dsms() const { return dsms_; }
  Mission mission() const { return mission_; }
  Ebs ebs() const { return ebs_; }
  // The shutdown circuit: the DV relay and the remote stop's relay in series
  bool shutdown_closed() const { return shutdown_closed_; }
  bool stopped() const { return stopped_; }
  // The steering actuator has the wheel (else the driver, or nobody, steers)
  bool steering_engaged() const { return steering_engaged_; }
  double steering_deg() const { return steering_deg_; }
  // The brake pressure: the DSB's or the EBS's, whichever is more
  double brake_bar() const;
  bool brakes_engaged() const { return brake_bar() >= p_.engaged_bar; }

  // SIM_DV_INPUTS for the VCU
  std::array<uint8_t, 8> vcu_inputs() const;

 private:
  Params p_;
  bool dsms_ = false;
  Mission mission_ = Mission::kNone;
  bool stopped_ = false;
  double go_left_s_ = 0;

  Ebs ebs_ = Ebs::kUnavailable;
  double held_s_ = 0;          // the DSB held engaged this long (the startup check)
  bool shutdown_closed_ = false;
  bool was_closed_ = false;    // closed since the EBS armed
  double dsb_bar_ = 0, ebs_bar_ = 0;

  bool steering_engaged_ = false;
  double steering_deg_ = 0;
};

}  // namespace ksu_daq::sim::dv
