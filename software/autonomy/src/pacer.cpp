#include "ksu_autonomy/pacer.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>

namespace ksu_autonomy {

namespace {

constexpr double kJoulesPerKwh = 3.6e6;

}  // namespace

double PacerConfig::energy_above_end(double soc) const {
  if (table_soc.empty()) {
    return 0;
  }
  if (soc <= table_soc.front()) {  // under soc_end: overspent, on the first step's slope
    return table_kwh[0] +
           (table_kwh[1] - table_kwh[0]) * (soc - table_soc[0]) / (table_soc[1] - table_soc[0]);
  }
  if (soc >= table_soc.back()) {
    return table_kwh.back();
  }
  const auto j = size_t(std::upper_bound(table_soc.begin(), table_soc.end(), soc) - table_soc.begin()) - 1;
  return table_kwh[j] +
         (table_kwh[j + 1] - table_kwh[j]) * (soc - table_soc[j]) / (table_soc[j + 1] - table_soc[j]);
}

bool pacer_config_from_plan(const std::string& plan_json_path, PacerConfig& config, bool& has,
                            std::string& error) {
  has = false;
  std::ifstream file(plan_json_path);
  if (!file) {
    error = plan_json_path + ": can't read it";
    return false;
  }
  const nlohmann::json doc = nlohmann::json::parse(file, nullptr, false);
  if (doc.is_discarded()) {
    error = plan_json_path + ": not JSON";
    return false;
  }
  const auto plan = doc.find("plan");
  if (plan == doc.end() || !plan->is_object() || !plan->contains("pacer")) {
    return true;  // not an endurance plan: no pacer
  }
  try {
    const auto& p = plan->at("pacer");
    PacerConfig c = config;
    c.laps = p.at("laps").get<int>();
    c.soc_end = p.at("soc_end").get<double>();
    c.usable_kwh = p.at("usable_kwh").get<double>();
    c.lap_kwh = p.at("lap_kwh").get<double>();
    c.pace_min = p.value("pace_min", c.pace_min);
    c.pace_max = p.value("pace_max", c.pace_max);
    c.table_soc = p.at("energy_above_end").at("soc").get<std::vector<double>>();
    c.table_kwh = p.at("energy_above_end").at("kwh").get<std::vector<double>>();
    const bool table_ok = c.table_soc.size() >= 2 && c.table_soc.size() == c.table_kwh.size() &&
                          std::is_sorted(c.table_soc.begin(), c.table_soc.end()) &&
                          std::adjacent_find(c.table_soc.begin(), c.table_soc.end()) == c.table_soc.end();
    if (c.laps <= 0 || !(c.usable_kwh > 0) || !(c.lap_kwh > 0) || !(c.soc_end >= 0 && c.soc_end < 1) ||
        !(c.pace_min > 0 && c.pace_min <= 1 && c.pace_max >= 1) || !table_ok) {
      error = plan_json_path +
              ": plan.pacer: laps, usable_kwh and lap_kwh must be positive, soc_end in 0..1, "
              "pace_min <= 1 <= pace_max, and the energy table's SOC rising";
      return false;
    }
    config = c;
    has = true;
    return true;
  } catch (const std::exception& e) {
    error = plan_json_path + ": plan.pacer: " + e.what();
    return false;
  }
}

double energy_laps(int laps_done, size_t i, const std::vector<double>& e_cum, const std::vector<double>& s,
                   double length) {
  if (e_cum.size() == s.size() && !e_cum.empty() && e_cum.back() > 0) {
    return laps_done + std::clamp(e_cum[i] / e_cum.back(), 0.0, 1.0);
  }
  return laps_done + (s.empty() || length <= 0 ? 0.0 : std::clamp(s[i] / length, 0.0, 1.0));
}

Pacer::Pacer(PacerConfig config) : config_(std::move(config)) {
  state_.lap_kwh_at_1 = config_.lap_kwh;
  state_.remaining_kwh = config_.usable_kwh;
  state_.need_lap_kwh = config_.usable_kwh / config_.laps;
}

void Pacer::on_power(double t, double volts, double amps) {
  const double watts = volts * amps;
  if (last_power_t_ >= 0) {
    const double dt = t - last_power_t_;
    if (dt > config_.stale_s) {
      gap_ = true;  // frames lost: what was spent meanwhile is the SOC's to say
    } else if (dt > 0) {
      state_.energy_vi_kwh += 0.5 * (watts + last_power_w_) * dt / kJoulesPerKwh;
    }
  }
  last_power_t_ = t;
  last_power_w_ = watts;
}

void Pacer::on_soc(double /*t*/, double soc) {
  if (state_.soc_start < 0) {
    state_.soc_start = soc;
  }
  state_.soc = soc;
  soc_sum_ += soc;
  vi_at_soc_sum_ += state_.energy_vi_kwh;
  ++soc_n_;
}

bool Pacer::update(double t, double laps_done) {
  const PacerConfig& c = config_;
  state_.laps_done = laps_done;
  // The current not heard lately, or never: the integral says nothing, the SOC is the energy spent
  if (last_power_t_ < 0 || t - last_power_t_ > c.stale_s) {
    gap_ = true;
  }
  const int sector = int(std::floor(laps_done * c.sectors));
  if (sector <= sector_) {
    return false;
  }
  sector_ = sector;
  // What the pack had above soc_end at the start: the SOC first heard's (full: the plan's usable)
  const double usable = state_.soc_start >= 0 ? c.energy_above_end(state_.soc_start) : c.usable_kwh;

  // The SOC's word on what was spent, over the frames since the last update against the integral at
  // each: draws the integral a little toward it, or after a gap sets it there
  const bool anchored = soc_n_ > 0;
  if (anchored) {
    const double soc_avg = soc_sum_ / soc_n_, vi_avg = vi_at_soc_sum_ / soc_n_;
    const double spent = usable - c.energy_above_end(soc_avg);
    const double off = spent - vi_avg;
    offset_kwh_ = gap_ ? off : offset_kwh_ + c.soc_weight * (off - offset_kwh_);
    state_.energy_soc_kwh = spent + (state_.energy_vi_kwh - vi_avg);
    soc_sum_ = vi_at_soc_sum_ = 0;
    soc_n_ = 0;
  }
  const double used = state_.energy_vi_kwh + offset_kwh_;
  state_.energy_used_kwh = used;

  // What a lap costs at pace 1, from this sector's energy (not the first: the start from standing).
  // Across a gap the integral's figure is the SOC's: taken only when the SOC set both ends of the
  // sector, and a quarter as much (its 0.5 % steps are a third of a sector's energy)
  const double dd = laps_done - prev_laps_;
  const bool soc_both_ends = gap_ && anchored && prev_anchored_;
  if ((!gap_ || soc_both_ends) && prev_laps_ > 0 && dd > 0.5 / c.sectors) {
    const double sample = (used - prev_used_) / dd / std::pow(state_.pace, c.exponent);
    const double w = gap_ ? c.rate_weight / 4 : c.rate_weight;
    state_.lap_kwh_at_1 = rated_ ? state_.lap_kwh_at_1 + w * (sample - state_.lap_kwh_at_1) : sample;
    rated_ = true;
  }

  // The pace that spends what's left over the laps left
  state_.remaining_kwh = usable - used;
  const double laps_left = c.laps - laps_done;
  if (laps_left > 1e-3 && state_.lap_kwh_at_1 > 0) {
    state_.need_lap_kwh = state_.remaining_kwh / laps_left;
    state_.pace_target =
        std::clamp(std::pow(std::max(state_.need_lap_kwh, 0.0) / state_.lap_kwh_at_1, 1.0 / c.exponent),
                   c.pace_min, c.pace_max);
    const double step = std::clamp(c.gain * (state_.pace_target - state_.pace), -c.step_max, c.step_max);
    state_.pace = std::clamp(state_.pace + step, c.pace_min, c.pace_max);
  }
  state_.end_margin_kwh = state_.remaining_kwh -
                          std::max(laps_left, 0.0) * state_.lap_kwh_at_1 * std::pow(state_.pace, c.exponent);
  state_.gap = gap_;
  ++state_.updates;
  prev_used_ = used;
  prev_laps_ = laps_done;
  // A gap holds until an SOC frame has set the integral to what the SOC says
  gap_ = gap_ && !anchored;
  prev_anchored_ = anchored;
  return true;
}

}  // namespace ksu_autonomy
