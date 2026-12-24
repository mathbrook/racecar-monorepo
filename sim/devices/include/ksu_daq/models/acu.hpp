#pragma once

// Our ACU (accumulator control unit): the shutdown circuit's IMD and AMS (BMS) relays with
// their latches, the precharge sequence, the AIRs, and the DC bus voltage that results. One
// emulation for every simulation (protocols/DESIGN.md "One emulation per device"), written as
// CascadiaCm is: step(dt, inputs) -> outputs, no CAN, a params struct.
//
// A caller fills AcuInputs from its world (the IMD's OKHS line, the BMS's enable output, the
// BSPD's relay, the TS-on switch, the pack voltage) and encodes AcuOutputs as 0x6A
// acu_shutdown_status (imd/bms relay state, gpio state, IMD pwm) and 0x69 precharge_status
// (precharge_state, precharge_errorCode), as protocols/can/spec/messages.yaml has them. The
// VCU wants both fresh, both relays closed, precharge_state == 2 and a bus voltage over its
// minimum before it lets the driver into Ready to Drive.
//
// Rules (Formula SAE Rules 2027 v1.0, as firmware/vcu/docs/requirements.md cites them):
//  - EV.8, the shutdown circuit: IMD, BMS (AMS) and BSPD all in series; an IMD or AMS fault
//    opens it, latched, and only a manual reset closes it again.
//  - EV.10.4.2, TS active: the AIRs closed.
//  - Precharge: the AIRs close only after precharge has brought the bus to at least 90% of
//    the accumulator voltage; and a discharge to under 60 V within 5 s of the shutdown
//    circuit opening. Both are tested here against these numbers. The rule numbers for them
//    (the EV.5/EV.6 "precharge" and "discharge" rules) are NOT in the repo: look them up in the
//    rules PDF before citing one.
//
// ASSUMED (not read from our ACU's firmware or schematic; check on the real board), each
// marked at its parameter or behaviour:
//  - the sequence and its timing, the error codes, and that the TS-on switch is a level
//    (ts_request) the ACU watches;
//  - that precharge_status's sender is the ACU (messages.yaml says tcu);
//  - the DV emergency stop, as one more series contact, is not latched by the ACU.
//
// Not modelled: AIR weld/stuck detection, the pack's current (the caller's voltage already
// includes any sag), the charger, the IMD's fault codes (its PWM is 10 Hz/5% healthy and 0
// when faulted), GLV power loss.

#include <cstdint>

namespace ksu_daq::models {

struct AcuParams {
  // Precharge goes through a resistor into the inverter's capacitance: v' = (V - v) / tau.
  // ASSUMED: R*C = 0.4 s (e.g. 1 kohm and 400 uF); real tau from the car's resistor and
  // the CM200DX's capacitor.
  double precharge_tau_s = 0.4;
  // The rule's minimum is 90%. ASSUMED: the ACU waits for 95%, a margin for its voltage reading.
  double precharge_fraction = 0.95;
  // ASSUMED: precharge not done within this fails (the CM's own limit is 3 s, 5.2 of its manual).
  double precharge_timeout_s = 5.0;
  // ASSUMED: from the threshold being reached to AIR+ closed (the contactor's time); the
  // precharge relay opens when AIR+ closes.
  double air_close_s = 0.05;
  // ASSUMED: precharge is refused below this accumulator voltage
  double min_pack_v = 30.0;
  // The bus bleeds through a discharge resistor: v' = -v / tau. ASSUMED 1.5 s, which is
  // under 60 V in 5 s from 600 V (needs tau < 5 / ln(600 / 60) = 2.17 s).
  double discharge_tau_s = 1.5;
};

enum class AcuPrecharge : uint8_t { Standby = 0, Precharging = 1, Online = 2, Error = 3 };  // 0x69
// precharge_errorCode. ASSUMED values: the ACU's firmware defines them.
enum class AcuError : uint8_t { None = 0, Timeout = 1, NoPackVoltage = 2 };

struct AcuInputs {
  bool imd_ok = true;       // the IMD's OKHS output (acu_imd_gpio_state)
  bool bms_ok = true;       // the BMS's enable output (acu_bms_gpio_state)
  bool bspd_ok = true;      // the BSPD's relay, in series
  bool dv_ok = true;        // the driverless system's emergency stop (EBS relay), in series
  bool ts_request = false;  // the TS-on switch: precharge and close the AIRs while true
  bool reset = false;       // the manual reset of the IMD/AMS latches (and a precharge error)
  double pack_v = 0;        // the accumulator voltage at its terminals (the caller's sag included)
};

struct AcuOutputs {
  // 0x6A acu_shutdown_status
  bool imd_relay_closed = true;
  bool bms_relay_closed = true;
  bool imd_gpio_ok = true;
  bool bms_gpio_ok = true;
  uint8_t imd_pwm_hz = 10;
  uint8_t imd_pwm_duty = 5;  // percent
  // 0x69 precharge_status
  AcuPrecharge precharge_state = AcuPrecharge::Standby;
  AcuError error = AcuError::None;
  // The contacts and what they make
  bool sdc_closed = true;  // the whole shutdown circuit
  bool precharge_relay = false;
  bool air_neg = false;
  bool air_pos = false;
  bool ts_active = false;  // EV.10.4.2: both AIRs closed
  double dc_bus_v = 0;     // feeds CmInputs::dc_bus_v
};

class Acu {
 public:
  explicit Acu(AcuParams p = {}) : p_(p) {}
  const AcuOutputs& step(double dt, const AcuInputs& in);
  const AcuOutputs& out() const { return out_; }

 private:
  enum class Seq { Standby, Precharging, Closing, Online, Error };
  void open_all();

  AcuParams p_;
  AcuOutputs out_;
  Seq seq_ = Seq::Standby;
  double t_s_ = 0;  // time in the sequence's state
  bool imd_latched_ = false;
  bool ams_latched_ = false;
};

}  // namespace ksu_daq::models
