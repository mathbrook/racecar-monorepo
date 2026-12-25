#pragma once

// The Cascadia CM-series inverter's behaviour (CM200DX in the car), one emulation for every
// simulation: the vehicle state machine, the enable lockout, the command timeout, the rolling
// counter and the torque it delivers. protocols/DESIGN.md "One emulation per device".
//
// It knows nothing of CAN. A caller decodes M192 (the command), M167 (bus voltage) and
// parameter writes into CmInputs, calls step(), and encodes CmOutputs as M170 (states), M171
// (faults) and M172 (torque feedback). Signal names are the DBC's
// (protocols/can/spec/devices/cascadia_pm100/gen5-20240625.dbc).
//
// Source: Cascadia Motion, "CM Software Users Manual", doc 0A-0163-04
// (https://www.cascadiamotion.com/_files/ugd/b5e2cb_e731a297509a4b2786cea7ef36199b7f.pdf).
// Section numbers below are its. What is not from it is marked ASSUMED.
//
// Not modelled: the pre-charge sequence's own checks (5.2: 3 s maximum pre-charge time, VDC
// out-of-range and pre-charge timeout faults), the speed mode, the discharge, and every
// other fault. The car pre-charges outside the inverter (the ACU), so the bus is up when
// the VSM walks its pre-charge states.

#include <cstdint>

namespace ksu_daq::models {

struct CascadiaCmParams {
  // The firmware's flux linkage (static analysis of the firmware; unconfirmed on hardware),
  // not the EMRAX datasheet's 0.0542. Iq = T / (1.5 * pole_pairs * psi_fw).
  double psi_fw = 0.051;  // Wb, EMRAX 228HV
  int pole_pairs = 10;
  // Motor_Torque_Limit_EEPROM (Table 45) is per motor. ASSUMED: 240 N m, the EMRAX 228HV's
  // datasheet peak ("for a few seconds"); the car's EEPROM isn't read. The KS6e dyno log
  // (analysis/kmslap/validation/overpeak.py) shows nothing clamps at 230: torque feedback
  // 229.9 and 244.2 N m at 239.9 commanded, so the limit is at least the VCU's 240.
  // VCU_INV_Torque_Limit_Command lowers it.
  double default_torque_limit_nm = 240.0;
  // The most q-axis current the firmware commands, A (Iq_Limit in the inverter's motor setup;
  // kmslap's Motor.I_qmax for the 228HV, "from Cascadia setup"). The KS6e log's Iq peaks at
  // 454.3 A against its motor's 453, so the cap is real. At psi_fw it is 259.5 N m: above the
  // VCU's 240, so it only binds when the limit is raised.
  double iq_limit_a = 339.0;
  // ESTIMATE, NOT DATA (there is no motor thermal data): the EMRAX datasheet peak holds "for a few
  // seconds". A time cap stands in for the heat. Torque over peak_hold_nm drains a budget of
  // peak_budget_s; once empty the torque is held to peak_hold_nm until the budget has refilled to
  // half, refilling at peak_refill_rate s per s while at or under peak_hold_nm. Default 5 s: the
  // KS6e dyno log (analysis/kmslap/validation/overpeak.py) has three stretches over 230 N m, the
  // longest 3.46 s (8.3 s in all, in 179 s), so the cap never contradicts what that car did, and
  // the rest is conservative. Negative peak_budget_s turns the cap off.
  double peak_hold_nm = 230.0;
  double peak_budget_s = 5.0;
  double peak_refill_rate = 0.2;
  // CAN_Timeout_(/3ms)_EEPROM, default 333 counts of 3 ms = 999 ms (8.7.1, 8.4 Table 45), and
  // only while CAN_Command_Message_Active = 1.
  double command_timeout_s = 0.999;
  bool command_message_active = true;
  // 8.12: CAN_Debounce_Counter_Max (manual default 20; 0 disables the rolling counter),
  // _Up_Count (default 5) and _Down_Count (default not stated: ASSUMED 1). The car's VCU never
  // sets the counter (always 0), so its inverter has the check off: 0 here.
  int debounce_max = 0;
  int debounce_up = 5;
  int debounce_down = 1;
  // The manual documents no lockout after a fault; ASSUMED off. Set to see the effect.
  bool lockout_on_fault = false;
  double hv_present_v = 30.0;  // DC bus above this starts the VSM on its way to ready
  double state_dwell_s = 0.05; // time in each of states 0..4 on the way to ready
};

// M170 INV_VSM_State (the DBC's value table; 5.1 Table 5). The manual's table calls 7 "Torque
// Ramp" but 5.6 and its heading say Fault is VSM_State=7, as the DBC does not list. 14 is
// "Shutdown in process", 15 "Recycle power".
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

// M171 INV_Run_Fault_Lo bits (Appendix D.2)
constexpr uint16_t kRunFaultHardwareGate = 0x0100;   // not clearable by the Clear Faults command
constexpr uint16_t kRunFaultCommandLost = 0x0800;    // CAN Command Message Lost

struct CmCommand {  // one received M192
  double torque_nm = 0;
  double torque_limit_nm = 0;  // 0 = the EEPROM's
  bool enable = false;
  bool direction = false;
  uint8_t counter = 0;  // U4, byte 5 bits 4-7 (8.12)
};

struct CmInputs {
  const CmCommand* command = nullptr;  // a message that arrived since the last step, if any
  double dc_bus_v = 0;                 // the HV bus at the inverter
  bool clear_faults = false;           // parameter 20 (Clear Faults, 5.6.2) written 0 since the last step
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
  // The hardware gate/desaturation fault, which only a power cycle clears (for fault tests)
  void inject_gate_fault() { fault(kRunFaultHardwareGate); }

 private:
  void command(const CmCommand& c);
  void fault(uint16_t run_lo);

  CascadiaCmParams p_;
  CmOutputs out_;
  CmCommand last_{};
  bool commanded_ = false;  // any command since power-up (or fault clear)
  double since_command_s_ = 0;
  double dwell_s_ = 0;
  double peak_left_s_ = -1;  // the above-peak budget left; -1 until first used
  bool peak_derated_ = false;
  bool have_expected_ = false;  // the rolling counter's expected value, set by the first message
  uint8_t expected_ = 0;
  int debounce_ = 0;
};

}  // namespace ksu_daq::models
