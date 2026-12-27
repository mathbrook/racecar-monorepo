#pragma once

// The energy and thermal side of a driverless endurance run (big-sim --mission endurance, #538),
// scored beside DvScore's laps, time, cones and stop. FSAE Rules 2027:
//
//   - energy used (D.13, EV.3.2.6): the time integral of the pack's voltage times its current, as
//     the Energy Meter logs it, signed, so net: what regen puts back comes off what's used, in
//     full (D.13.4.2, "full credit is given for energy recovered through regenerative braking").
//     Each lap's net, and what regen put back in it and over the run, are reported apart (#557);
//     efficiency (D.13.3.2, D.13.4.4) is on the net;
//   - the Energy Meter's violations (EV.3.4.1): over 80 kW (EV.3.3.1) continuously for 100 ms or
//     more, or in the 500 ms moving average; each one 60 s on the time in endurance (EV.3.5.2).
//     Drawn from the pack: EV.3.3.1's "maximum power" is read as the power out. Regen's peak is
//     reported too (the BMS's charge limit keeps it far under 80 kW either way);
//   - the BMS's view of the pack, from its CAN frames: SOC, every cell's temperature and the lowest
//     cell voltage. The cells must stay below the lower of the cell datasheet's maximum and 60 C
//     (EV.8.5.2) and above its minimum voltage (EV.8.4.2), and the pack must not run flat;
//   - efficiency (D.13.4.5): the EV ceiling is 20.02 kg CO2 / 100 km at 0.65 kg CO2 / kWh
//     (D.13.4.1 c), about 30.8 kWh / 100 km; over it the car scores no efficiency points
//     (D.13.3.2). Reported, not a failure.
//
// Pure: the plant feeds it each tick (step), each lap's end (lap) and what the BMS says
// (observe_bms). BmsWatch gathers the BMS's frames from a CAN reader's thread.

#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace ksu_daq::sim {

struct EnduranceLimits {
  double cell_temp_max_c = 45;  // EV.8.5.2: min(the cell datasheet's maximum, 60 C)
  double cell_v_min = 3.0;      // EV.8.4.2: the cell datasheet's minimum
  double power_max_w = 80e3;    // EV.3.3.1
  double soc_min = 0.0;         // the pack run flat at or under this
};

struct EnduranceResult {
  double energy_kwh = 0;    // net, out of the pack
  double regen_kwh = 0;     // put back
  std::vector<double> lap_energy_kwh;        // each lap's net
  std::vector<double> lap_regen_kwh;         // ...and what regen put back in it
  double peak_regen_kw = 0;                  // the most power into the pack
  double peak_power_kw = 0;
  int power_violations = 0;  // EV.3.4.1
  std::optional<double> soc_start, soc_end;
  std::optional<double> cell_temp_start_c, cell_temp_peak_c, cell_temp_peak_at_s;
  std::optional<double> cell_v_min;
  std::vector<std::string> failures;
  bool passed() const { return failures.empty(); }
};

class EnduranceScore {
 public:
  explicit EnduranceScore(EnduranceLimits limits);

  // Each tick of dt seconds at time t: the pack's terminal voltage (V) and current (A, + out of it)
  void step(double t, double pack_v, double pack_i, double dt);
  // A lap's end, at time t: the energy since the last one is that lap's
  void lap(double t);
  // What the BMS reports, once it has: its SOC (0-1), the hottest cell (C), the lowest cell (V)
  void observe_bms(std::optional<double> soc, std::optional<double> hottest_c, std::optional<double> lowest_v,
                   double t);

  EnduranceResult result() const;
  const EnduranceLimits& limits() const { return limits_; }

  static constexpr double kViolationS = 0.1;   // EV.3.4.1: continuously this long
  static constexpr double kAverageS = 0.5;     // EV.3.4.1: or in this moving average
  static constexpr double kViolationPenaltyS = 60;  // EV.3.5.2
  // D.13.4.5's EV ceiling over D.13.4.1 c's factor: kWh per 100 km
  static constexpr double kEfficiencyMaxKwhPer100Km = 20.02 / 0.65;

 private:
  EnduranceLimits limits_;
  double energy_j_ = 0, regen_j_ = 0, lap_start_j_ = 0, lap_regen_start_j_ = 0, peak_w_ = 0, peak_regen_w_ = 0;
  std::vector<double> lap_j_, lap_regen_j_;
  double over_s_ = 0;  // continuously over the limit for
  std::deque<std::pair<double, double>> window_;  // (dt, power) over the last kAverageS
  double window_s_ = 0, window_j_ = 0;
  bool violating_ = false;
  int violations_ = 0;
  std::optional<double> soc_start_, soc_end_, temp_start_, temp_peak_, temp_peak_t_, v_min_;
};

// The BMS's frames, from a CAN reader's thread to the plant's: the latest SOC, the hottest cell
// since the last take(), the lowest cell voltage since then
class BmsWatch {
 public:
  void on_soc(double fraction);
  void on_cell_temp(double celsius);
  void on_low_cell_v(double volts);
  struct Seen {
    std::optional<double> soc, hottest_c, lowest_v;
  };
  // What was seen since the last take (the SOC: the latest, kept)
  Seen take();

 private:
  std::mutex m_;
  std::optional<double> soc_, hottest_, lowest_;
};

}  // namespace ksu_daq::sim
