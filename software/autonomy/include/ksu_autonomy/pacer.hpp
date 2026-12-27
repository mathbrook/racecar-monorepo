#pragma once

// The endurance pacer (#575, sim/AUTONOMY.md "Endurance"): the stack's own, on the car computer. The
// pack holds enough for the laps only if the car paces itself, so the stack drives an energy-budgeted
// plan (kmslap export-endurance: trackdrive's line, its speeds the fastest within the pack's usable
// energy over the laps, lifting and coasting into the braking zones) and trims its pace from what the
// BMS says the car is really spending.
//
// The energy spent: the BMS's pack voltage times its current (0x6B1, + discharging: charging, as regen
// would, counts back), integrated as the frames come; drawn toward what the BMS's SOC (0x6B3) says
// through the pack's energy curve a little each update (soc_weight), and set to it after a gap in
// the current (frames lost, or none ever heard: then the SOC alone), the gap held until an SOC frame
// has set it, so the target is the SOC to finish at. Each sector (a quarter
// of the lap's planned energy) it compares the energy left with the laps left: the energy a lap the
// budget allows from here, over what a lap has been costing at this pace (energy a lap ~ pace^2),
// gives the pace that spends it; the pace moves `gain` of the way there, at most `step_max` an
// update, within [pace_min, pace_max] (and the follower never past the plan's v_max: trackdrive's
// speeds). What the laps don't need is spent as they go, down to the last; what is kept is the
// plan's soc_end. The VCU knows nothing of it (#543: the stack decides, the VCU bounds).

#include <string>
#include <vector>

namespace ksu_autonomy {

struct PacerConfig {
  int laps = 19;
  double soc_end = 0.10;  // the charge to finish with
  double usable_kwh = 0;  // from full down to soc_end, at the pack's terminals
  double lap_kwh = 0;     // the plan's energy a lap at pace 1 (the budget)
  double pace_min = 0.85, pace_max = 1.15;
  // kWh the pack gives from each SOC down to soc_end, at its terminals
  std::vector<double> table_soc, table_kwh;
  int sectors = 4;           // updates a lap, at equal shares of the plan's energy
  double gain = 0.5;         // of the way to the pace the budget asks for, each update
  double step_max = 0.04;    // the most the pace moves in an update
  double exponent = 2;       // a lap's energy against the pace (drag and braking both ~ v^2)
  double rate_weight = 0.5;  // how much a sector's energy moves what a lap costs
  double soc_weight = 0.1;   // how far each update draws the energy spent toward the SOC's
  double stale_s = 0.5;      // the current not heard for longer: a gap, not integrated

  // The pack's energy above soc_end at this SOC (the table's; under it, negative on its first step)
  double energy_above_end(double soc) const;
};

// A plan's plan.pacer (kmslap export-endurance) into config. has: whether the plan has one. False, and
// why in error, if the file can't be read or what it has isn't sound
bool pacer_config_from_plan(const std::string& plan_json_path, PacerConfig& config, bool& has,
                            std::string& error);

struct PacerState {
  double pace = 1, pace_target = 1;
  double laps_done = 0;        // the plan's energy-weighted laps (a sector is a quarter of a lap's)
  double energy_vi_kwh = 0;    // V x I, integrated
  double energy_used_kwh = 0;  // that, drawn to the SOC's
  double energy_soc_kwh = -1;  // what the SOC says was spent (-1: no SOC yet)
  double remaining_kwh = 0;    // to spend before soc_end
  double need_lap_kwh = 0;     // a lap from here may spend
  double lap_kwh_at_1 = 0;     // what a lap costs at pace 1, as measured
  double soc = -1, soc_start = -1;
  double end_margin_kwh = 0;  // left over at the finish if the pace holds (- : short)
  int updates = 0;
  bool gap = false;  // the current lost during the last sector: the SOC's energy taken
};

class Pacer {
 public:
  explicit Pacer(PacerConfig config);

  // Each frame of the BMS's pack voltage (V) and current (A, + discharging), at time t (s)
  void on_power(double t, double volts, double amps);
  // Each frame of its SOC (0..1)
  void on_soc(double t, double soc);
  // Every step the stack drives: how many of the plan's laps are done, by its energy (whole laps plus
  // the share of a lap's planned energy to where the car is). True when a sector ended and the pace
  // was trimmed
  bool update(double t, double laps_done);

  double pace() const { return state_.pace; }
  const PacerState& state() const { return state_; }
  const PacerConfig& config() const { return config_; }

 private:
  PacerConfig config_;
  PacerState state_;
  double last_power_t_ = -1, last_power_w_ = 0;
  bool gap_ = false;
  // The SOC heard since the last update, and the integral then, averaged over the same frames
  double soc_sum_ = 0, vi_at_soc_sum_ = 0;
  int soc_n_ = 0;
  double offset_kwh_ = 0;  // the SOC's correction to the integral
  double prev_used_ = 0, prev_laps_ = 0;
  int sector_ = 0;  // the sectors done
  bool rated_ = false, prev_anchored_ = false;
};

// The plan's energy-weighted place on its lap: laps_done plus the share of e_cum at point i (e_cum
// from the line's start; empty: by distance)
double energy_laps(int laps_done, size_t i, const std::vector<double>& e_cum, const std::vector<double>& s,
                   double length);

}  // namespace ksu_autonomy
