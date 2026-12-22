#pragma once

// An injected fault on a driverless run, and its check: the fault goes into the stub hardware
// (or kills the stack) at a set time into Ready or Driving, and the VCU must end the run in
// Emergency with the reason vcu_dv_reason gives for it (firmware/vcu docs/driverless.md,
// "Faults"), and the EBS must brake in time (DT.3.2). For big-sim --mission --fault.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ksu_daq/sim/dv_hardware.hpp"
#include "ksu_daq/sim/dv_score.hpp"

namespace ksu_daq::sim::dv {

enum class FaultKind : uint8_t {
  kRemoteStop,
  kStackSilent,
  kDsbFault,
  kSteeringFault,
  kDsmsOff,
  kMissionChanged,
  kBrakeReleased,
  kEbsTriggered,
};

struct FaultInfo {
  std::string_view name;  // on the command line
  uint8_t reason;         // the vcu_dv_reason it must end with
  bool while_ready;       // injected in Ready (else Driving): the brakes only matter before driving
  double default_at_s;
  std::string_view rule;  // what the VCU is held to
};
const FaultInfo& info(FaultKind k);

struct FaultSpec {
  FaultKind kind;
  double at_s;  // into Ready or Driving
};
// "NAME" or "NAME@SEC"
std::optional<FaultSpec> parse_fault(std::string_view text);

// Put the fault in. The stack's pid is kill(2)'d to silence it (<= 0: none). False if it
// couldn't be
bool inject(FaultKind k, DvHardware& hw, int stack_pid);

// The run's timeline, from the VCU's status and the hardware, every tick
class FaultCheck {
 public:
  explicit FaultCheck(FaultSpec spec) : spec_(spec) {}

  struct Tick {
    double t;  // the run's time, s
    DvStatus status;
    uint8_t reason;       // vcu_dv_reason
    bool circuit_closed;  // the shutdown circuit
    bool ebs_activated;
    bool brakes_engaged;  // the hardware's pressure at or over its engaged level
  };
  // True once, when the fault is to go in now
  bool inject_now(const Tick& tick);
  void step(const Tick& tick);
  bool done() const { return done_; }
  const std::vector<std::string>& failures() const { return failures_; }
  bool passed() const { return done_ && failures_.empty(); }
  // The fault to Emergency, and the circuit opening (or the EBS) to the brakes engaged; s
  std::optional<double> to_emergency_s() const;
  std::optional<double> to_brakes_s() const;

  // How long the run may take to get to the phase the fault goes into
  static constexpr double kPhaseWithinS = 30;
  // The VCU's detection, a loop pass and a frame; the stack's stale time (50 ms) is within it
  static constexpr double kEmergencyWithinS = 0.25;
  // DT.3.2: deceleration starts within 200 ms of the shutdown circuit opening
  static constexpr double kBrakesWithinS = 0.2;

 private:
  FaultSpec spec_;
  std::optional<double> phase_since_, injected_t_, emergency_t_, opened_t_, brakes_t_;
  bool injected_sent_ = false, done_ = false;
  std::vector<std::string> failures_;
};

}  // namespace ksu_daq::sim::dv
