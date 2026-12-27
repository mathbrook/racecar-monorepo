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
  // The steering runs away to full lock, silently: the car leaves the line, the stack's supervisor
  // ends the run (dv_abort, off course) and the VCU goes to Emergency for it (#539)
  kOffCourse,
  // The stack's commands lost on both its paths, the on-board link and the DAQ bus (#582): the stack
  // cuts them itself (ksu_autonomy_driver --link-fault both-dead), the same time into Driving; to the
  // VCU it's a silent stack. One path lost is no fault at all (big-sim --fault link-dead, can-dead)
  kLinksDead,
};

struct FaultInfo {
  std::string_view name;  // on the command line
  uint8_t reason;         // the vcu_dv_reason it must end with
  bool while_ready;       // injected in Ready (else Driving): the brakes only matter before driving
  double default_at_s;
  std::string_view rule;  // what the VCU is held to
  // The vcu_dv_abort_reason it must end with too (0: none to check), and how long from the fault
  // to Emergency (0: FaultCheck::kEmergencyWithinS); the stack has to see the car leave the line
  uint8_t abort_reason = 0;
  double within_s = 0;
};
const FaultInfo& info(FaultKind k);

struct FaultSpec {
  FaultKind kind;
  double at_s;  // into Ready or Driving
};
// "NAME" or "NAME@SEC"
std::optional<FaultSpec> parse_fault(std::string_view text);

// Put the fault in. The stack's pid is kill(2)'d to silence it (<= 0: none). False if it
// couldn't be. links-dead is the stack's own doing: nothing to put in here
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
    uint8_t abort_reason = 0;  // vcu_dv_abort_reason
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

  // This fault's: its own, or kEmergencyWithinS
  double within_s() const {
    const double w = info(spec_.kind).within_s;
    return w > 0 ? w : kEmergencyWithinS;
  }

 private:
  FaultSpec spec_;
  std::optional<double> phase_since_, injected_t_, emergency_t_, opened_t_, brakes_t_;
  bool injected_sent_ = false, done_ = false;
  std::vector<std::string> failures_;
};

// A different kind of fault: the stack's perception goes away while it drives (the mapped
// autocross, big-sim --map), and the car must slow, not trip. Nothing here opens the circuit: the
// stack is still alive on CAN, so the VCU goes on (DD.3.2.2 is untouched); the driver's supervisor
// (software/autonomy supervisor.hpp) holds the car to a creep and, past its budget, stops it.
//   perception-lost       the sensors fall silent for 2.5 s (their tokens stay: a node that hangs);
//                         the car slows, creeps, and resumes when the cones are back
//   perception-lost-long  the sensors die for 10 s (their tokens go too): the car slows, then
//                         stops, and resumes when they are back
struct PerceptionFaultSpec {
  bool node_dies;  // the sensors' tokens go with their messages
  double at_s;     // into Driving
  double gap_s;    // how long perception is gone
};
// "perception-lost[@SEC]" or "perception-lost-long[@SEC]"
std::optional<PerceptionFaultSpec> parse_perception_fault(std::string_view text);

class PerceptionLossCheck {
 public:
  explicit PerceptionLossCheck(PerceptionFaultSpec spec) : spec_(spec) {}

  struct Tick {
    double t;  // the run's time, s
    DvStatus status;
    double speed_mps;
    int mode;            // the supervisor's last status: 0 not heard, 1 nominal, 2 creep, 3 stopped
    bool reason_given;   // that status had a reason
  };
  void step(const Tick& tick);

  // The sensors' cones are to be withheld now / their tokens withdrawn
  bool cut() const { return phase_ == Phase::kCut; }
  bool tokens_gone() const { return cut() && spec_.node_dies; }

  bool done() const { return done_; }
  const std::vector<std::string>& failures() const { return failures_; }
  bool passed() const { return done_ && failures_.empty(); }
  // What it saw, for the log: the speed at the cut, the lowest in the gap, the supervisor's
  // modes in the gap
  std::string summary() const;

  static constexpr double kPhaseWithinS = 30;  // to get to Driving
  // A car that slows for the loss is this much slower than it was by the end of the gap, or
  // under it already
  static constexpr double kSlowedByMps = 1.5;
  static constexpr double kStoppedMps = 0.3;
  // After the sensors are back: nominal, and this much faster than the slowest, within this
  static constexpr double kResumedByMps = 1.0;
  static constexpr double kResumeWithinS = 8;

 private:
  enum class Phase { kWaiting, kCut, kRestored };
  void fail(std::string what) {
    failures_.push_back(std::move(what));
    done_ = true;
  }

  PerceptionFaultSpec spec_;
  Phase phase_ = Phase::kWaiting;
  std::optional<double> driving_since_;
  double cut_t_ = 0, restored_t_ = 0, speed_at_cut_ = 0, min_speed_ = 1e9;
  bool saw_creep_ = false, saw_stopped_ = false, reached_stop_ = false, saw_reason_ = false, saw_nominal_ = false;
  bool done_ = false;
  std::vector<std::string> failures_;
};

}  // namespace ksu_daq::sim::dv
