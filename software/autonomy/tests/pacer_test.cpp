// The endurance pacer (#575) on a car whose energy a lap goes as the pace squared: on budget, over it,
// under it, with a noisy and coarse SOC, a lap of the BMS's current lost, and a lap lost to a fault.
#include "ksu_autonomy/pacer.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>

namespace ksu_autonomy {
namespace {

constexpr int kLaps = 19;
constexpr double kUsable = 6.1, kSocEnd = 0.10;

PacerConfig config() {
  PacerConfig c;
  c.laps = kLaps;
  c.soc_end = kSocEnd;
  c.usable_kwh = kUsable;
  c.lap_kwh = kUsable / kLaps;
  for (int k = 0; k <= 18; ++k) {  // linear in SOC, as near enough the pack's
    const double soc = kSocEnd + (1 - kSocEnd) * k / 18.0;
    c.table_soc.push_back(soc);
    c.table_kwh.push_back(kUsable * (soc - kSocEnd) / (1 - kSocEnd));
  }
  return c;
}

struct Car {
  double factor = 1;  // its energy a lap over the plan's, at any pace
  double lap_s = 80;  // a lap at pace 1
  double volts = 550;
  int current_lost_lap = -1;  // the BMS's current not heard for this whole lap
  int fault_lap = -1;         // a lap that costs fault_extra more (a spin and its recovery)
  double fault_extra = 0;
  double soc_noise = 0, soc_step = 0;  // the SOC the BMS sends: noise (sd) and resolution
  bool current_never = false;          // 0x6B1 never heard: the SOC alone
};

struct Outcome {
  double soc_end = 0, time_s = 0;
  std::vector<double> paces;
  bool gap_seen = false;
  double last_need = 0;
};

Outcome drive(const Car& car) {
  Pacer pacer(config());
  std::mt19937 rng(7);
  std::normal_distribution<double> noise(0, 1);
  const double dt = 0.01;
  double t = 0, laps = 0, spent = 0;
  int step = 0;
  Outcome run;
  pacer.on_soc(0, 1.0);
  while (laps < kLaps && t < 4 * kLaps * car.lap_s) {
    const double pace = pacer.pace();
    const int lap = int(laps);
    double e_lap = car.factor * (kUsable / kLaps) * pace * pace;
    if (lap == car.fault_lap) {
      e_lap *= 1 + car.fault_extra;
    }
    const double d_laps = dt * pace / car.lap_s;
    const double d_kwh = e_lap * d_laps;
    spent += d_kwh;
    const double soc = 1 - spent / kUsable * (1 - kSocEnd);
    t += dt;
    laps += d_laps;
    if (lap != car.current_lost_lap && !car.current_never) {
      pacer.on_power(t, car.volts, d_kwh * 3.6e6 / dt / car.volts);
    }
    if (++step % 10 == 0) {  // the BMS's SOC every 100 ms
      double heard = soc + car.soc_noise * noise(rng);
      if (car.soc_step > 0) {
        heard = std::round(heard / car.soc_step) * car.soc_step;
      }
      pacer.on_soc(t, heard);
    }
    if (pacer.update(t, laps)) {
      run.paces.push_back(pacer.pace());
      run.gap_seen = run.gap_seen || pacer.state().gap;
      run.last_need = pacer.state().need_lap_kwh;
    }
    run.soc_end = soc;
  }
  run.time_s = t;
  return run;
}

double max_step(const Outcome& run) {
  double m = std::abs(run.paces.front() - 1);
  for (size_t k = 1; k < run.paces.size(); ++k) {
    m = std::max(m, std::abs(run.paces[k] - run.paces[k - 1]));
  }
  return m;
}

TEST(Pacer, OnBudgetHoldsThePlan) {
  const Outcome run = drive({});
  EXPECT_NEAR(run.soc_end, kSocEnd, 0.01);
  for (const double p : run.paces) {
    EXPECT_NEAR(p, 1.0, 0.03);
  }
}

TEST(Pacer, OverBudgetSlowsAndStillFinishesAtTheMargin) {
  const Outcome run = drive({.factor = 1.2});
  EXPECT_NEAR(run.soc_end, kSocEnd, 0.012);
  EXPECT_NEAR(run.paces[run.paces.size() / 2], 1 / std::sqrt(1.2), 0.03);
  EXPECT_LE(max_step(run), config().step_max + 1e-9);
}

TEST(Pacer, UnderBudgetSpendsTheSurplus) {
  const Outcome run = drive({.factor = 0.8});
  EXPECT_NEAR(run.soc_end, kSocEnd, 0.012);
  EXPECT_NEAR(run.paces[run.paces.size() / 2], 1 / std::sqrt(0.8), 0.03);
  EXPECT_LT(run.time_s, drive({}).time_s);
}

TEST(Pacer, FarUnderBudgetStopsAtItsBound) {
  const Outcome run = drive({.factor = 0.6});
  EXPECT_DOUBLE_EQ(run.paces.back(), config().pace_max);
  EXPECT_GT(run.soc_end, kSocEnd);  // more than it may spend: kept, not driven past trackdrive's speeds
}

TEST(Pacer, NoisyCoarseSocDoesNotShakeThePace) {
  // The BMS's 0.5 % SOC (0x6B3), and noise of 0.5 % on top
  const Outcome run = drive({.factor = 1.1, .soc_noise = 0.005, .soc_step = 0.005});
  EXPECT_NEAR(run.soc_end, kSocEnd, 0.012);
  EXPECT_LE(max_step(run), config().step_max + 1e-9);
  // settled: the second half's pace moves less than 1 % an update
  for (size_t k = run.paces.size() / 2 + 1; k < run.paces.size() - 4; ++k) {
    EXPECT_LT(std::abs(run.paces[k] - run.paces[k - 1]), 0.01) << "update " << k;
  }
}

TEST(Pacer, ALapOfCurrentLostIsTakenFromTheSoc) {
  const Outcome run = drive({.factor = 1.1, .current_lost_lap = 5});
  EXPECT_TRUE(run.gap_seen);
  EXPECT_NEAR(run.soc_end, kSocEnd, 0.012);
}

TEST(Pacer, NoCurrentEverHeardPacesOnTheSoc) {
  // Without 0x6B1 the integral stays at 0: taken alone it would say the pack is full and drive at
  // pace_max. Every update is a gap, the SOC's energy taken
  const Outcome run = drive({.factor = 1.2, .soc_step = 0.005, .current_never = true});
  EXPECT_TRUE(run.gap_seen);
  EXPECT_NEAR(run.soc_end, kSocEnd, 0.015);
  EXPECT_LT(run.paces[run.paces.size() / 2], 1.0);
}

TEST(Pacer, AGapHoldsUntilTheSocReanchorsIt) {
  Pacer pacer(config());
  pacer.on_soc(0, 1.0);
  for (int k = 0; k <= 100; ++k) {  // current heard to 1 s
    pacer.on_power(k * 0.01, 550, 50);
  }
  ASSERT_TRUE(pacer.update(1.0, 0.25));  // a sector, the SOC heard: anchored, no gap
  EXPECT_FALSE(pacer.state().gap);
  // The current lost, and no SOC this sector either: the gap is reported, and kept
  ASSERT_TRUE(pacer.update(30.0, 0.5));
  EXPECT_TRUE(pacer.state().gap);
  for (int k = 0; k <= 100; ++k) {
    pacer.on_power(31 + k * 0.01, 550, 50);
  }
  // The current back but still no SOC: still a gap (the integral missed the silence)
  ASSERT_TRUE(pacer.update(32.0, 0.75));
  EXPECT_TRUE(pacer.state().gap);
  // An SOC frame: the integral set to it; the gap ends after that update
  pacer.on_soc(32.5, 0.98);
  for (int k = 0; k <= 100; ++k) {
    pacer.on_power(32.0 + k * 0.01, 550, 50);
  }
  ASSERT_TRUE(pacer.update(33.0, 1.0));
  EXPECT_TRUE(pacer.state().gap);
  EXPECT_NEAR(pacer.state().energy_used_kwh, kUsable * 0.02 / (1 - kSocEnd), 0.01);
  pacer.on_soc(33.5, 0.979);
  for (int k = 1; k <= 100; ++k) {
    pacer.on_power(33.0 + k * 0.01, 550, 50);
  }
  ASSERT_TRUE(pacer.update(34.0, 1.25));
  EXPECT_FALSE(pacer.state().gap);
}

TEST(Pacer, ALapLostToAFaultIsMadeUpOnTheRest) {
  const Outcome clean = drive({});
  const Outcome run = drive({.fault_lap = 5, .fault_extra = 0.6});
  EXPECT_NEAR(run.soc_end, kSocEnd, 0.012);
  EXPECT_LT(run.paces.back(), 1.0);  // slower after it, to make it up
  EXPECT_GT(run.time_s, clean.time_s);
}

TEST(Pacer, EnergyLapsWeighsTheLapByThePlansEnergy) {
  const std::vector<double> s{0, 10, 20, 30}, e{0, 0.3, 0.3, 0.4};
  EXPECT_DOUBLE_EQ(energy_laps(2, 1, e, s, 40), 2.75);
  EXPECT_DOUBLE_EQ(energy_laps(2, 2, {}, s, 40), 2.5);
}

TEST(Pacer, ConfigFromAPlan) {
  const std::string path = ::testing::TempDir() + "/pacer_plan.json";
  {
    std::ofstream out(path);
    out << R"({"plan": {"pacer": {"laps": 19, "soc_end": 0.1, "usable_kwh": 6.1, "lap_kwh": 0.321,
              "pace_min": 0.85, "pace_max": 1.15,
              "energy_above_end": {"soc": [0.1, 0.55, 1.0], "kwh": [0, 3.0, 6.1]}}}})";
  }
  PacerConfig c;
  bool has = false;
  std::string error;
  ASSERT_TRUE(pacer_config_from_plan(path, c, has, error)) << error;
  EXPECT_TRUE(has);
  EXPECT_EQ(c.laps, 19);
  EXPECT_DOUBLE_EQ(c.energy_above_end(0.55), 3.0);
  EXPECT_LT(c.energy_above_end(0.05), 0);  // under soc_end: overspent
  {
    std::ofstream out(path);
    out << R"({"plan": {"kind": "trackdrive"}})";
  }
  ASSERT_TRUE(pacer_config_from_plan(path, c, has, error));
  EXPECT_FALSE(has);
  {
    std::ofstream out(path);
    out << R"({"plan": {"pacer": {"laps": 0, "soc_end": 0.1, "usable_kwh": 6.1, "lap_kwh": 0.3,
              "energy_above_end": {"soc": [0.1, 1.0], "kwh": [0, 6.1]}}}})";
  }
  EXPECT_FALSE(pacer_config_from_plan(path, c, has, error));
  std::remove(path.c_str());
}

}  // namespace
}  // namespace ksu_autonomy
