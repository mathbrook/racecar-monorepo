// The endurance run's energy and pack, scored (#538): the Energy Meter's integral and its
// violations (EV.3.4.1), each lap's energy, and the BMS's cells against EV.8.4.2 and EV.8.5.2.
#include "ksu_daq/sim/endurance_score.hpp"

#include <gtest/gtest.h>

using ksu_daq::sim::BmsWatch;
using ksu_daq::sim::EnduranceLimits;
using ksu_daq::sim::EnduranceScore;

namespace {

constexpr double kDt = 1e-3;

// A healthy BMS: the pack nearly full and cool
void healthy(EnduranceScore& e, double t) { e.observe_bms(0.9, 30.0, 3.8, t); }

// Run power_w for seconds from t
double hold(EnduranceScore& e, double t, double seconds, double power_w, double volts = 500) {
  const int n = static_cast<int>(seconds / kDt + 0.5);
  for (int i = 0; i < n; ++i) {
    e.step(t, volts, power_w / volts, kDt);
    t += kDt;
  }
  return t;
}

}  // namespace

TEST(EnduranceScore, EnergyIsTheIntegralOfVoltageTimesCurrent) {
  EnduranceScore e({});
  double t = hold(e, 0, 36, 50e3);  // 50 kW for 36 s: 0.5 kWh
  t = hold(e, t, 3.6, -20e3);       // 20 kW back for 3.6 s: 0.02 kWh
  healthy(e, t);
  const auto r = e.result();
  EXPECT_NEAR(r.energy_kwh, 0.48, 1e-9);
  EXPECT_NEAR(r.regen_kwh, 0.02, 1e-9);
  EXPECT_NEAR(r.peak_power_kw, 50, 1e-9);
  EXPECT_EQ(r.power_violations, 0);
  EXPECT_TRUE(r.passed());
}

TEST(EnduranceScore, EachLapHasItsOwnEnergy) {
  EnduranceScore e({});
  double t = hold(e, 0, 36, 10e3);
  e.lap(t);
  t = hold(e, t, 72, 10e3);
  e.lap(t);
  const auto r = e.result();
  ASSERT_EQ(r.lap_energy_kwh.size(), 2u);
  EXPECT_NEAR(r.lap_energy_kwh[0], 0.1, 1e-9);
  EXPECT_NEAR(r.lap_energy_kwh[1], 0.2, 1e-9);
}

// D.13.4.2: regen counts in full, so a lap's energy is net; what it put back is reported apart (#557)
TEST(EnduranceScore, RegenComesOffEachLapInFullAndIsReportedApart) {
  EnduranceScore e({});
  double t = hold(e, 0, 36, 10e3);  // 0.1 kWh out
  t = hold(e, t, 9, -8e3);          // 0.02 kWh back at 8 kW
  e.lap(t);
  t = hold(e, t, 36, 10e3);
  e.lap(t);
  const auto r = e.result();
  ASSERT_EQ(r.lap_regen_kwh.size(), 2u);
  EXPECT_NEAR(r.lap_energy_kwh[0], 0.08, 1e-9);
  EXPECT_NEAR(r.lap_regen_kwh[0], 0.02, 1e-9);
  EXPECT_NEAR(r.lap_regen_kwh[1], 0, 1e-12);
  EXPECT_NEAR(r.energy_kwh, 0.18, 1e-9);
  EXPECT_NEAR(r.regen_kwh, 0.02, 1e-9);
  EXPECT_NEAR(r.peak_regen_kw, 8, 1e-9);
  EXPECT_NEAR(r.peak_power_kw, 10, 1e-9);  // EV.3.3.1: the power out
}

// EV.3.4.1: over 80 kW for 100 ms or more is a violation; 90 ms isn't, unless the 500 ms average is
TEST(EnduranceScore, OverEightyKilowattsForAHundredMillisecondsIsAViolation) {
  EnduranceScore e({});
  double t = hold(e, 0, 1, 40e3);
  t = hold(e, t, 0.09, 100e3);  // 90 ms over, the 500 ms average well under
  t = hold(e, t, 1, 40e3);
  EXPECT_EQ(e.result().power_violations, 0);
  t = hold(e, t, 0.1, 100e3);  // 100 ms
  t = hold(e, t, 1, 40e3);
  EXPECT_EQ(e.result().power_violations, 1);
  hold(e, t, 0.3, 100e3);  // another, counted apart
  EXPECT_EQ(e.result().power_violations, 2);
}

TEST(EnduranceScore, OverEightyKilowattsInTheHalfSecondAverageIsAViolation) {
  EnduranceScore e({});
  double t = hold(e, 0, 1, 40e3);
  // 50 ms over at 120 kW then 50 ms just under, for 0.6 s: never 100 ms over, the average 99.5 kW
  for (int i = 0; i < 6; ++i) {
    t = hold(e, t, 0.05, 120e3);
    t = hold(e, t, 0.05, 79e3);
  }
  EXPECT_EQ(e.result().power_violations, 1);
}

TEST(EnduranceScore, TheBmsGivesTheSocAndThePeakCell) {
  EnduranceScore e({});
  e.observe_bms(1.0, 25.0, 4.1, 0);
  e.observe_bms(0.6, 38.5, 3.5, 600);
  e.observe_bms(0.3, 37.0, 3.6, 1200);
  const auto r = e.result();
  EXPECT_DOUBLE_EQ(*r.soc_start, 1.0);
  EXPECT_DOUBLE_EQ(*r.soc_end, 0.3);
  EXPECT_DOUBLE_EQ(*r.cell_temp_start_c, 25.0);
  EXPECT_DOUBLE_EQ(*r.cell_temp_peak_c, 38.5);
  EXPECT_DOUBLE_EQ(*r.cell_temp_peak_at_s, 600);
  EXPECT_DOUBLE_EQ(*r.cell_v_min, 3.5);
  EXPECT_TRUE(r.passed());
}

// EV.8.5.2: below the lower of the datasheet's maximum and 60 C
TEST(EnduranceScore, ACellAtTheTemperatureLimitFails) {
  EnduranceLimits limits;
  limits.cell_temp_max_c = 45;
  EnduranceScore e(limits);
  e.observe_bms(0.8, 44.5, 3.7, 0);
  EXPECT_TRUE(e.result().passed());
  e.observe_bms(0.8, 45.0, 3.7, 1);
  EXPECT_FALSE(e.result().passed());
}

// EV.8.4.2: no cell under the datasheet's minimum
TEST(EnduranceScore, ACellUnderItsMinimumVoltageFails) {
  EnduranceScore e({});
  e.observe_bms(0.1, 30.0, 2.99, 0);
  EXPECT_FALSE(e.result().passed());
}

TEST(EnduranceScore, AFlatPackFails) {
  EnduranceScore e({});
  e.observe_bms(0.0, 30.0, 3.1, 0);
  EXPECT_FALSE(e.result().passed());
}

TEST(EnduranceScore, NoBmsHeardFails) {
  EnduranceScore e({});
  hold(e, 0, 1, 10e3);
  EXPECT_FALSE(e.result().passed());
}

TEST(EnduranceScore, TheEfficiencyCeilingIsAboutThirtyOneKilowattHoursPerHundredKilometres) {
  // D.13.4.5: 20.02 kg CO2 / 100 km; D.13.4.1 c: 0.65 kg CO2 / kWh
  EXPECT_NEAR(EnduranceScore::kEfficiencyMaxKwhPer100Km, 30.8, 0.01);
}

TEST(BmsWatch, TheHottestAndLowestSinceTheLastTakeTheLatestSoc) {
  BmsWatch w;
  EXPECT_FALSE(w.take().soc);
  w.on_soc(0.9);
  w.on_cell_temp(30);
  w.on_cell_temp(32.5);
  w.on_cell_temp(31);
  w.on_low_cell_v(3.8);
  w.on_low_cell_v(3.7);
  auto s = w.take();
  EXPECT_DOUBLE_EQ(*s.soc, 0.9);
  EXPECT_DOUBLE_EQ(*s.hottest_c, 32.5);
  EXPECT_DOUBLE_EQ(*s.lowest_v, 3.7);
  s = w.take();
  EXPECT_DOUBLE_EQ(*s.soc, 0.9);
  EXPECT_FALSE(s.hottest_c);
  EXPECT_FALSE(s.lowest_v);
}
