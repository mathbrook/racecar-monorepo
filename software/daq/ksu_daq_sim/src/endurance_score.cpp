#include "ksu_daq/sim/endurance_score.hpp"

#include <algorithm>

#include <format>

namespace ksu_daq::sim {

namespace {
constexpr double kJPerKwh = 3.6e6;
}

EnduranceScore::EnduranceScore(EnduranceLimits limits) : limits_(limits) {}

void EnduranceScore::step(double /*t*/, double pack_v, double pack_i, double dt) {
  if (dt <= 0) {
    return;
  }
  const double w = pack_v * pack_i;
  energy_j_ += w * dt;
  if (w < 0) {
    regen_j_ -= w * dt;
    peak_regen_w_ = std::max(peak_regen_w_, -w);
  }
  peak_w_ = std::max(peak_w_, w);

  // EV.3.4.1: over the limit continuously for 100 ms, or over it in the 500 ms moving average
  over_s_ = w > limits_.power_max_w ? over_s_ + dt : 0;
  window_.emplace_back(dt, w);
  window_s_ += dt;
  window_j_ += w * dt;
  while (!window_.empty() && window_s_ - window_.front().first >= kAverageS - 1e-12) {
    window_s_ -= window_.front().first;
    window_j_ -= window_.front().first * window_.front().second;
    window_.pop_front();
  }
  const bool averaged_over = window_s_ >= kAverageS - dt - 1e-12 && window_j_ / window_s_ > limits_.power_max_w;
  const bool violating = over_s_ >= kViolationS - 1e-9 || averaged_over;
  if (violating && !violating_) {
    ++violations_;
  }
  violating_ = violating;
}

void EnduranceScore::lap(double /*t*/) {
  lap_j_.push_back(energy_j_ - lap_start_j_);
  lap_start_j_ = energy_j_;
  lap_regen_j_.push_back(regen_j_ - lap_regen_start_j_);
  lap_regen_start_j_ = regen_j_;
}

void EnduranceScore::observe_bms(std::optional<double> soc, std::optional<double> hottest_c,
                                 std::optional<double> lowest_v, double t) {
  if (soc) {
    if (!soc_start_) {
      soc_start_ = soc;
    }
    soc_end_ = soc;
  }
  if (hottest_c) {
    if (!temp_start_) {
      temp_start_ = hottest_c;
    }
    if (!temp_peak_ || *hottest_c > *temp_peak_) {
      temp_peak_ = hottest_c;
      temp_peak_t_ = t;
    }
  }
  if (lowest_v && (!v_min_ || *lowest_v < *v_min_)) {
    v_min_ = lowest_v;
  }
}

EnduranceResult EnduranceScore::result() const {
  EnduranceResult r;
  r.energy_kwh = energy_j_ / kJPerKwh;
  r.regen_kwh = regen_j_ / kJPerKwh;
  for (const double j : lap_j_) {
    r.lap_energy_kwh.push_back(j / kJPerKwh);
  }
  for (const double j : lap_regen_j_) {
    r.lap_regen_kwh.push_back(j / kJPerKwh);
  }
  r.peak_regen_kw = peak_regen_w_ / 1e3;
  r.peak_power_kw = peak_w_ / 1e3;
  r.power_violations = violations_;
  r.soc_start = soc_start_;
  r.soc_end = soc_end_;
  r.cell_temp_start_c = temp_start_;
  r.cell_temp_peak_c = temp_peak_;
  r.cell_temp_peak_at_s = temp_peak_t_;
  r.cell_v_min = v_min_;
  if (!soc_end_ || !temp_peak_ || !v_min_) {
    r.failures.push_back("the BMS's SOC, cell temperatures or cell voltages were never heard");
  }
  if (temp_peak_ && *temp_peak_ >= limits_.cell_temp_max_c) {
    r.failures.push_back(std::format("a cell reached {:.1f} C, at or over the limit {:.1f} C (EV.8.5.2)", *temp_peak_,
                                     limits_.cell_temp_max_c));
  }
  if (v_min_ && *v_min_ < limits_.cell_v_min) {
    r.failures.push_back(
        std::format("a cell fell to {:.3f} V, under the minimum {:.2f} V (EV.8.4.2)", *v_min_, limits_.cell_v_min));
  }
  if (soc_end_ && *soc_end_ <= limits_.soc_min) {
    r.failures.push_back(std::format("the pack ran flat: SOC {:.1f} %", 100 * *soc_end_));
  }
  return r;
}

void BmsWatch::on_soc(double fraction) {
  const std::lock_guard<std::mutex> lock(m_);
  soc_ = fraction;
}

void BmsWatch::on_cell_temp(double celsius) {
  const std::lock_guard<std::mutex> lock(m_);
  hottest_ = hottest_ ? std::max(*hottest_, celsius) : celsius;
}

void BmsWatch::on_low_cell_v(double volts) {
  const std::lock_guard<std::mutex> lock(m_);
  lowest_ = lowest_ ? std::min(*lowest_, volts) : volts;
}

BmsWatch::Seen BmsWatch::take() {
  const std::lock_guard<std::mutex> lock(m_);
  Seen s{soc_, hottest_, lowest_};
  hottest_.reset();
  lowest_.reset();
  return s;
}

}  // namespace ksu_daq::sim
