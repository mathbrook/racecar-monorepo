#pragma once

// The Cascadia CM-series inverter's behaviour (CM200DX in the car), one emulation for every
// simulation: the vehicle state machine, the enable lockout, the command timeout and the
// torque it delivers. protocols/DESIGN.md "One emulation per device".
//
// It knows nothing of CAN. A caller decodes M192 (the command), M167 (bus voltage) and
// parameter writes into CmInputs, calls step(), and encodes CmOutputs as M170 (states), M171
// (faults) and M172 (torque feedback). Signal names are the DBC's
// (protocols/can/spec/devices/cascadia_pm100/gen5-20240625.dbc).
//
// Sources: the Cascadia CM/PM CAN protocol manual, as protocols/DESIGN.md "One emulation
// per device" summarises it. The manual's PDF couldn't be fetched when this was written
// (cascadiamotion.com 404, manuals.online 403), so what is marked ASSUMED is from DESIGN.md
// and memory of the manual, not read off it. Check those against the PDF.

#include <cstdint>

namespace ksu_daq::models {

struct CascadiaCmParams {
  // The firmware's flux linkage (static analysis of the firmware; unconfirmed on hardware),
  // not the EMRAX datasheet's 0.0542. Iq = T / (1.5 * pole_pairs * psi_fw).
  double psi_fw = 0.051;  // Wb, EMRAX 228HV
  int pole_pairs = 10;
  double default_torque_limit_nm = 230.0;  // what VCU_INV_Torque_Limit_Command = 0 keeps
  double command_timeout_s = 0.5;          // ASSUMED: the CAN timeout parameter's value
  int counter_debounce = 20;               // identical nonzero rolling counters in a row (DESIGN.md)
  double hv_present_v = 30.0;              // DC bus above this starts the VSM on its way to ready
  double state_dwell_s = 0.05;             // time in each of states 0..4 on the way to ready
};

// M170 INV_VSM_State (the DBC's value table)
enum class CmVsm : uint8_t {
  Start = 0,
  PrechargeInit = 1,
  PrechargeActive = 2,
  PrechargeComplete = 3,
  Wait = 4,
  Ready = 5,
  Running = 6,
  Fault = 7,
};

// M171 INV_Run_Fault_Lo bits. Command lost is DESIGN.md's "RUN fault 0x800".
constexpr uint16_t kRunFaultCommandLost = 1u << 11;

struct CmCommand {  // one received M192
  double torque_nm = 0;
  double torque_limit_nm = 0;  // 0 = the default
  bool enable = false;
  bool direction = false;
  uint8_t counter = 0;
};

struct CmInputs {
  const CmCommand* command = nullptr;  // a message that arrived since the last step, if any
  double dc_bus_v = 0;                 // the HV bus at the inverter
  bool clear_faults = false;           // parameter 20 (fault clear) written 0 since the last step
};

struct CmOutputs {
  // M170
  CmVsm vsm_state = CmVsm::Start;
  uint8_t inverter_state = 0;  // 0 power up, 1 stop, 3 closed loop
  bool enable_state = false;   // INV_Inverter_Enable_State
  bool enable_lockout = true;  // INV_Inverter_Enable_Lockout
  bool direction = false;      // INV_Direction_Command
  // M171
  uint16_t run_fault_lo = 0;
  uint16_t run_fault_hi = 0;
  uint16_t post_fault_lo = 0;
  uint16_t post_fault_hi = 0;
  // What it delivers: the torque it controls to and the q-axis current for it. M172's
  // INV_Torque_Feedback is torque_nm (the firmware's psi, so the shaft makes psi_real/psi_fw
  // times as much: the motor model's job).
  double torque_nm = 0;
  double iq_a = 0;
  bool faulted() const { return run_fault_lo || run_fault_hi || post_fault_lo || post_fault_hi; }
};

class CascadiaCm {
 public:
  explicit CascadiaCm(CascadiaCmParams p = {}) : p_(p) {}
  // Advance dt seconds, with the command received in it (if any)
  const CmOutputs& step(double dt, const CmInputs& in);
  const CmOutputs& out() const { return out_; }

 private:
  void command(const CmCommand& c);
  void fault(uint16_t run_lo);

  CascadiaCmParams p_;
  CmOutputs out_;
  CmCommand last_{};
  bool commanded_ = false;  // any command since power-up (or fault clear)
  double since_command_s_ = 0;
  double dwell_s_ = 0;
  int same_counter_ = 0;
  bool counter_used_ = false;
  uint8_t prev_counter_ = 0;
};

}  // namespace ksu_daq::models
