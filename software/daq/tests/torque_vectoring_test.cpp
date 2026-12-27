// Torque vectoring for the hub motor cars (torque_vectoring.hpp, hub_torque_controller.hpp):
//   - parity with kmslap's TorqueController, yaw and qp, on the inputs it was given
//     (tests/vectors/torque_control_<mode>_<vehicle>.csv, codegen/gen_torque_control.py)
//   - the QP solver on problems with known answers
//   - what goes to the VCU: drive only, each motor within its limit, the sum within the driver's
//   - the frame, as the VCU's pi_frame::encode_motors makes it and its receiver takes it
//   - the bus side: when it asks for control, the steer it uses, the yaw rate request
#include "ksu_daq/control/hub_torque_controller.hpp"
#include "ksu_daq/control/pi_command.hpp"
#include "ksu_daq/control/small_qp.hpp"
#include "ksu_daq/control/torque_vectoring.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "ksu_can.hpp"

using namespace ksu_daq::control;

namespace {

const std::string kData = KSU_DAQ_DATA;
constexpr double kPi = 3.141592653589793;

TorqueCar load_car(const std::string& vehicle) {
  std::string error;
  const auto params = ksu_daq::models::VehicleParams::load(kData + "/vehicle_params/" + vehicle + ".toml", error);
  EXPECT_TRUE(params) << error;
  const auto calibration =
    ksu_daq::models::VehicleParams::load(kData + "/vehicle_params/torque_control/" + vehicle + ".toml", error);
  EXPECT_TRUE(calibration) << error;
  auto car = TorqueCar::from(*params, *calibration, error);
  EXPECT_TRUE(car) << error;
  return *car;
}

struct Csv {
  std::vector<std::string> header;
  std::vector<std::vector<double>> rows;
  size_t col(const std::string& name) const {
    const auto it = std::find(header.begin(), header.end(), name);
    EXPECT_NE(it, header.end()) << name;
    return size_t(it - header.begin());
  }
};

Csv read_csv(const std::string& path) {
  Csv out;
  std::ifstream in(path);
  EXPECT_TRUE(in) << path;
  std::string line;
  std::getline(in, line);
  std::stringstream h(line);
  for (std::string field; std::getline(h, field, ',');) {
    out.header.push_back(field);
  }
  while (std::getline(in, line)) {
    std::vector<double> row;
    std::stringstream r(line);
    for (std::string field; std::getline(r, field, ',');) {
      row.push_back(std::strtod(field.c_str(), nullptr));
    }
    out.rows.push_back(std::move(row));
  }
  return out;
}

// --- parity with kmslap

struct ParityCase {
  std::string vehicle;
  TorqueVectoring::Mode mode;
  std::string name;
};

class Parity : public testing::TestWithParam<ParityCase> {};

TEST_P(Parity, MatchesKmslap) {
  const auto& c = GetParam();
  const std::string path = kData + "/tests/vectors/torque_control_" + c.name + "_" + c.vehicle + ".csv";
  const Csv v = read_csv(path);
  ASSERT_GT(v.rows.size(), 1000u) << path;
  TorqueVectoring tv(load_car(c.vehicle), c.mode, 0.01);

  const char* wheels[] = {"fl", "fr", "rl", "rr"};
  const size_t ask = v.col("ask"), steer = v.col("steer"), vx = v.col("vx"), yaw = v.col("yaw_rate"),
               ax = v.col("ax"), ay = v.col("ay"), plan_steer = v.col("plan_steer"), plan_yaw = v.col("plan_yaw"),
               yaw_ref = v.col("yaw_ref"), yaw_moment = v.col("yaw_moment");
  size_t omega[4], motor[4];
  for (int w = 0; w < 4; ++w) {
    omega[w] = v.col(std::string("omega_") + wheels[w]);
    motor[w] = v.col(std::string("motor_") + wheels[w]);
  }
  // qp: qpOASES's tolerances against this solver's, fed back through the last torques
  const double tol = c.mode == TorqueVectoring::Mode::kQp ? 1e-5 : 1e-9;
  double worst = 0;
  int not_optimal = 0, most_iterations = 0;
  for (size_t i = 0; i < v.rows.size(); ++i) {
    const auto& row = v.rows[i];
    TorqueVectoring::Inputs in;
    in.ask = row[ask];
    in.steer = row[steer];
    for (int w = 0; w < 4; ++w) {
      in.omega[size_t(w)] = row[omega[w]];
    }
    in.vx = row[vx];
    in.yaw_rate = row[yaw];
    in.ax = row[ax];
    in.ay = row[ay];
    if (std::isfinite(row[plan_steer])) {
      in.plan = TorqueVectoring::Plan{row[plan_steer], row[plan_yaw]};
    }
    const auto out = tv.step(in);
    not_optimal += !out.qp_optimal;
    most_iterations = std::max(most_iterations, out.qp_iterations);
    for (int w = 0; w < 4; ++w) {
      const double want = row[motor[w]], got = out.motor_nm[size_t(w)];
      worst = std::max(worst, std::abs(got - want));
      ASSERT_NEAR(got, want, tol * std::max(1.0, std::abs(want))) << "row " << i + 1 << " motor " << wheels[w];
    }
    ASSERT_NEAR(out.yaw_ref, row[yaw_ref], 1e-9) << "row " << i + 1;
    ASSERT_NEAR(out.yaw_moment, row[yaw_moment], 1e-6 * std::max(1.0, std::abs(row[yaw_moment]))) << "row " << i + 1;
  }
  EXPECT_EQ(not_optimal, 0);
  std::cout << c.vehicle << " " << c.name << ": " << v.rows.size() << " steps, worst motor torque difference " << worst
            << " N m, QP iterations up to " << most_iterations << "\n";
}

INSTANTIATE_TEST_SUITE_P(Vehicles, Parity,
                         testing::Values(ParityCase{"4wd_dti", TorqueVectoring::Mode::kYaw, "yaw"},
                                         ParityCase{"4wd_dti", TorqueVectoring::Mode::kQp, "qp"},
                                         ParityCase{"4wd_amk", TorqueVectoring::Mode::kYaw, "yaw"},
                                         ParityCase{"4wd_amk", TorqueVectoring::Mode::kQp, "qp"}),
                         [](const auto& info) { return info.param.vehicle.substr(4) + "_" + info.param.name; });

// --- the QP solver

TEST(SmallQp, UnconstrainedOptimum) {
  // 0.5 (x - [1, 2])' diag(2, 4) (x - [1, 2]): x = [1, 2]
  small_qp::Problem p;
  p.n = 2;
  p.h[0][0] = 2;
  p.h[1][1] = 4;
  p.g = {-2, -8};
  p.lb = {-small_qp::kInf, -small_qp::kInf};
  p.ub = {small_qp::kInf, small_qp::kInf};
  const auto r = small_qp::solve(p, {});
  EXPECT_TRUE(r.optimal);
  EXPECT_NEAR(r.x[0], 1, 1e-12);
  EXPECT_NEAR(r.x[1], 2, 1e-12);
}

TEST(SmallQp, BoundsAndRowsActive) {
  // min |x - [3, 3]|^2 with x <= 2 each and x0 + x1 <= 3: x = [1.5, 1.5]
  small_qp::Problem p;
  p.n = 2;
  p.h[0][0] = p.h[1][1] = 2;
  p.g = {-6, -6};
  p.lb = {0, 0};
  p.ub = {2, 2};
  p.rows = 1;
  p.a[0] = {1, 1};
  p.lo[0] = -small_qp::kInf;
  p.hi[0] = 3;
  auto r = small_qp::solve(p, {});
  EXPECT_TRUE(r.optimal);
  EXPECT_NEAR(r.x[0], 1.5, 1e-12);
  EXPECT_NEAR(r.x[1], 1.5, 1e-12);
  // ...pulled towards [3, 0]: x0 at its bound 2, x1 = 0 at its
  p.g = {-6, 0};
  r = small_qp::solve(p, {});
  EXPECT_TRUE(r.optimal);
  EXPECT_NEAR(r.x[0], 2, 1e-12);
  EXPECT_NEAR(r.x[1], 0, 1e-12);
}

TEST(SmallQp, RandomProblemsMeetKkt) {
  // Random 4-variable problems shaped like the allocation's: every answer feasible and no
  // feasible step from it does better (checked by random feasible perturbations)
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> u(-1, 1);
  for (int trial = 0; trial < 500; ++trial) {
    small_qp::Problem p;
    p.n = 4;
    double m[4][4];
    for (auto& row : m) {
      for (double& e : row) {
        e = u(rng);
      }
    }
    for (int i = 0; i < 4; ++i) {
      for (int j = 0; j < 4; ++j) {
        double s = i == j ? 0.1 : 0.0;
        for (int k = 0; k < 4; ++k) {
          s += m[i][k] * m[j][k];
        }
        p.h[size_t(i)][size_t(j)] = s;
      }
      p.g[size_t(i)] = 3 * u(rng);
      p.lb[size_t(i)] = -0.2 - std::abs(u(rng));
      p.ub[size_t(i)] = 0.2 + std::abs(u(rng));
    }
    p.rows = 3;
    for (int r = 0; r < 3; ++r) {
      for (int i = 0; i < 4; ++i) {
        p.a[size_t(r)][size_t(i)] = u(rng);
      }
      p.lo[size_t(r)] = r == 1 ? -small_qp::kInf : -std::abs(u(rng));
      p.hi[size_t(r)] = std::abs(u(rng));
    }
    const auto res = small_qp::solve(p, {});
    ASSERT_TRUE(res.optimal) << trial;
    const auto cost = [&](const std::array<double, small_qp::kMaxN>& x) {
      double c = 0;
      for (int i = 0; i < 4; ++i) {
        c += p.g[size_t(i)] * x[size_t(i)];
        for (int j = 0; j < 4; ++j) {
          c += 0.5 * x[size_t(i)] * p.h[size_t(i)][size_t(j)] * x[size_t(j)];
        }
      }
      return c;
    };
    const auto feasible = [&](const std::array<double, small_qp::kMaxN>& x) {
      for (int i = 0; i < 4; ++i) {
        if (x[size_t(i)] < p.lb[size_t(i)] - 1e-9 || x[size_t(i)] > p.ub[size_t(i)] + 1e-9) {
          return false;
        }
      }
      for (int r = 0; r < 3; ++r) {
        double ax = 0;
        for (int i = 0; i < 4; ++i) {
          ax += p.a[size_t(r)][size_t(i)] * x[size_t(i)];
        }
        if (ax < p.lo[size_t(r)] - 1e-9 || ax > p.hi[size_t(r)] + 1e-9) {
          return false;
        }
      }
      return true;
    };
    ASSERT_TRUE(feasible(res.x)) << trial;
    const double best = cost(res.x);
    for (int k = 0; k < 200; ++k) {
      auto y = res.x;
      for (int i = 0; i < 4; ++i) {
        y[size_t(i)] += 0.05 * u(rng);
      }
      if (feasible(y)) {
        ASSERT_GE(cost(y), best - 1e-9) << trial;
      }
    }
  }
}

TEST(SmallQp, AnInfeasibleStartIsSaid) {
  small_qp::Problem p;
  p.n = 1;
  p.h[0][0] = 1;
  p.lb[0] = 1;
  p.ub[0] = 2;
  const auto r = small_qp::solve(p, {});
  EXPECT_FALSE(r.feasible);
  EXPECT_FALSE(r.optimal);
}

// --- what goes to the VCU

class Limits : public testing::Test {
 protected:
  TorqueCar car = load_car("4wd_dti");
  double to_wheel() const { return car.hub_ratio * car.hub_gear_eff; }
  double wheel_total(const std::array<double, 4>& m) const {
    return (m[0] + m[1] + m[2] + m[3]) * to_wheel();
  }
  std::array<double, 4> rolling(double speed) const {
    const double w = speed / car.tire_radius;
    return {w, w, w, w};
  }
};

TEST_F(Limits, DriveOnly) {
  const auto out = limit_for_vcu(car, {-5, 10, std::nan(""), -0.0}, rolling(10), 1000);
  EXPECT_EQ(out[0], 0);
  EXPECT_EQ(out[1], 10);
  EXPECT_EQ(out[2], 0);
  EXPECT_EQ(out[3], 0);
}

TEST_F(Limits, EachMotorWithinItsLimitAtItsSpeed) {
  // Standing still, peak torque; at 25 m/s (14,000 rpm at the motor) constant power, 35 kW
  auto out = limit_for_vcu(car, {100, 100, 100, 100}, rolling(0), 1e6);
  for (double m : out) {
    EXPECT_DOUBLE_EQ(m, car.motor.peak_torque);
  }
  const auto fast = rolling(25);
  out = limit_for_vcu(car, {100, 100, 100, 100}, fast, 1e6);
  const double motor_w = fast[0] * car.hub_ratio;
  for (double m : out) {
    EXPECT_NEAR(m, car.motor.peak_power / motor_w, 1e-9);
    EXPECT_LT(m, car.motor.peak_torque);
  }
  // Past its top speed, nothing
  const double over = car.motor.max_rpm * 2 * kPi / 60 / car.hub_ratio * 1.01;
  out = limit_for_vcu(car, {10, 10, 10, 10}, {over, 0, 0, 0}, 1e6);
  EXPECT_EQ(out[0], 0);
  EXPECT_EQ(out[1], 10);
}

TEST_F(Limits, SumWithinTheDriversRequestTheSplitKept) {
  const std::array<double, 4> asked{10, 20, 5, 25};
  const double ask = 0.5 * wheel_total(asked);
  const auto out = limit_for_vcu(car, asked, rolling(10), ask);
  EXPECT_NEAR(wheel_total(out), ask, 1e-9);
  for (size_t w = 0; w < 4; ++w) {
    EXPECT_NEAR(out[w], asked[w] / 2, 1e-12);
  }
  // Under it: as asked
  EXPECT_EQ(limit_for_vcu(car, asked, rolling(10), 2 * ask), asked);
  // No request (or a bad one): nothing
  for (double none : {0.0, -10.0, std::nan("")}) {
    for (double m : limit_for_vcu(car, asked, rolling(10), none)) {
      EXPECT_EQ(m, 0);
    }
  }
}

TEST_F(Limits, ControllerOutputAlwaysWithinThem) {
  // Both modes over random states: after limit_for_vcu, what the VCU's command_motors would
  // pass through untouched (none negative, each within its cap, the sum within the request)
  std::mt19937 rng(3);
  std::uniform_real_distribution<double> u(0, 1);
  for (const auto mode : {TorqueVectoring::Mode::kYaw, TorqueVectoring::Mode::kQp}) {
    TorqueVectoring tv(car, mode, 0.01, HubTorqueController::vcu_tuning());
    for (int i = 0; i < 2000; ++i) {
      TorqueVectoring::Inputs in;
      in.vx = 30 * u(rng);
      for (double& w : in.omega) {
        w = in.vx * (0.9 + 0.4 * u(rng)) / car.tire_radius;
      }
      in.ask = 1500 * u(rng);
      in.steer = 0.4 * (u(rng) - 0.5);
      in.yaw_rate = 2 * (u(rng) - 0.5);
      in.ax = 20 * (u(rng) - 0.5);
      in.ay = 30 * (u(rng) - 0.5);
      const auto out = tv.step(in);
      const auto sent = limit_for_vcu(car, out.motor_nm, in.omega, in.ask);
      double total = 0;
      for (size_t w = 0; w < 4; ++w) {
        ASSERT_GE(sent[w], 0);
        ASSERT_LE(sent[w], car.wheel_cap(int(w), in.omega[w]) / to_wheel() + 1e-9);
        total += sent[w] * to_wheel();
      }
      ASSERT_LE(total, in.ask + 1e-6);
      if (mode == TorqueVectoring::Mode::kQp) {
        // The QP's own answer is already drive only, within the caps and the request, with the
        // VCU's tuning (no inside wheel braking)
        for (size_t w = 0; w < 4; ++w) {
          ASSERT_GE(out.motor_nm[w], -1e-9);
        }
        ASSERT_TRUE(out.qp_optimal);
      }
    }
  }
}

// --- the frame

TEST(MotorFrame, AsTheVcuMakesAndDecodesIt) {
  // firmware/vcu test/4wd_dti/test_pi_motors: "encode_motors makes the frame the spec describes"
  const auto d = pi_motor_torque_command({12.34, -5.5, 0, 40.94}, true, 9);
  EXPECT_EQ(pi_motor_torque_command_id(), 0x011u);
  ksu::can::pi_motor_torque_command m;
  ASSERT_TRUE(m.decode(d.data(), 8));
  EXPECT_NEAR(m.pi_motor_torque_fl, 12.34, 0.002 * 12.34);
  EXPECT_DOUBLE_EQ(m.pi_motor_torque_fr, -5.5);
  EXPECT_LT(std::abs(m.pi_motor_torque_rl), 1e-9);
  EXPECT_DOUBLE_EQ(m.pi_motor_torque_rr, 40.94);
  EXPECT_EQ(m.pi_motor_engage, 1);
  EXPECT_EQ(m.pi_motor_counter, 9);
  EXPECT_EQ(m.pi_motor_checksum, ksu::can::frame_crc<ksu::can::pi_motor_torque_command>(d.data()));
}

TEST(MotorFrame, TheLayoutTheSupervisorDescribes) {
  // firmware/vcu include/pi_supervisor.hpp: FL FR RL RR in bits 0-47, 12 bits signed at 0.02 N m;
  // bit 48 engage; 49-51 0; 52-55 the counter; byte 7 the CRC
  const auto d = pi_motor_torque_command({0.02, -0.02, 2047 * 0.02, -2048 * 0.02}, true, 0x1A);
  uint64_t raw = 0;
  for (int i = 0; i < 8; ++i) {
    raw |= uint64_t(d[size_t(i)]) << (8 * i);
  }
  EXPECT_EQ(raw & 0xFFF, 1u);
  EXPECT_EQ((raw >> 12) & 0xFFF, 0xFFFu);
  EXPECT_EQ((raw >> 24) & 0xFFF, 0x7FFu);
  EXPECT_EQ((raw >> 36) & 0xFFF, 0x800u);
  EXPECT_EQ((raw >> 48) & 0xF, 1u);
  EXPECT_EQ((raw >> 52) & 0xF, 0xAu);
  EXPECT_TRUE(ksu::can::crc_ok<ksu::can::pi_motor_torque_command>(d.data(), 8));
  // Out of range: held to the field. NaN: 0
  EXPECT_EQ(pi_motor_torque_command({100, -100, std::nan(""), 0}, true, 0),
            pi_motor_torque_command({2047 * 0.02, -2048 * 0.02, 0, 0}, true, 0));
}

TEST(MotorFrame, TheVcusReceiverTakesTheStream) {
  // The VCU's receiver (protocols/can's Rx, as PiSupervisor has it): a stream at 100 Hz, the
  // counter stepping by one a frame, is valid once a second frame follows in sequence
  ksu::can::Rx<ksu::can::pi_motor_torque_command> rx;
  uint8_t counter = 0;
  for (uint32_t t = 0; t < 100; t += 10) {
    const auto d = pi_motor_torque_command({1, 2, 3, 4}, true, counter++);
    ASSERT_EQ(rx.on_frame(d.data(), 8, t), rx.OK) << t;
  }
  EXPECT_TRUE(rx.valid(95));
  EXPECT_EQ(rx.take_fault(), rx.OK);
  EXPECT_NEAR(rx.msg.pi_motor_torque_rr, 4, 0.01);
  // A repeated counter is a fault
  const auto again = pi_motor_torque_command({1, 2, 3, 4}, true, uint8_t(counter - 1));
  EXPECT_EQ(rx.on_frame(again.data(), 8, 100), rx.BAD_COUNTER);
}

// --- the bus side

class Bus : public testing::Test {
 protected:
  void SetUp() override {
    car = load_car("4wd_dti");
    HubTorqueController::Options o;
    o.steering = HubTorqueController::Steering{2048, 0.001};
    controller = HubTorqueController::create(car, o);
    ASSERT_TRUE(controller);
  }

  template <typename M>
  void send(const M& m) {
    uint8_t data[8] = {};
    const uint8_t len = m.encode(data);
    EXPECT_TRUE(HubTorqueController::wants(M::kId));
    EXPECT_TRUE(controller->on_frame(M::kId, data, len, now_us + stamp_ahead_us));
  }

  // One 10 ms period at speed (m/s, heading east), yaw rate (+ left), driver's request
  HubTorqueController::Result tick(double speed, double yaw_rate, double ask, bool vectornav = true,
                                   bool wheels = true, bool status = true) {
    if (wheels) {
      const auto rpm = uint16_t(std::lround(speed / car.tire_radius * 60 / (2 * kPi)));
      ksu::can::an1_fl_wheelspeed fl;
      fl.wheel_rpm = rpm;
      send(fl);
      ksu::can::an1_fr_wheelspeed fr;
      fr.wheel_rpm = rpm;
      send(fr);
      ksu::can::an1_rl_wheelspeed rl;
      rl.wheel_rpm = rpm;
      send(rl);
      ksu::can::an1_rr_wheelspeed rr;
      rr.wheel_rpm = rpm;
      send(rr);
    }
    if (vectornav) {
      ksu::can::vectornav_velocity v;
      v.vn_v_e = speed;
      send(v);
      ksu::can::vectornav_attitude a;
      a.vn_yaw = 90;
      send(a);
      ksu::can::vectornav_gyro g;
      g.vn_W_z = -yaw_rate;
      send(g);
      ksu::can::vectornav_acceleration acc;
      acc.vn_accel_y = -speed * yaw_rate;
      send(acc);
    }
    if (status) {
      ksu::can::vcu_pi_status s;
      s.vcu_pi_driver_torque = ask;
      send(s);
    }
    now_us += 10'000;
    return controller->step(now_us);
  }

  void steering_pot(uint16_t raw) {
    ksu::can::an1_steeringpot m;
    m.an1_uint12 = raw;
    send(m);
  }

  void dv_steer(double deg) {
    ksu::can::dv_drive_command m;
    m.dv_steering_angle = deg;
    send(m);
  }

  TorqueCar car;
  std::unique_ptr<HubTorqueController> controller;
  uint32_t now_us = 1'000'000;
  uint32_t stamp_ahead_us = 0;  // frames stamped this long after now_us (over 10 ms: after the step reads its clock)
};

TEST_F(Bus, AsksForControlOnlyWithEveryInput) {
  EXPECT_FALSE(controller->step(now_us).engage);
  auto r = tick(15, 0, 400);
  EXPECT_TRUE(r.engage);
  EXPECT_EQ(r.reasons, 0);
  EXPECT_NEAR(r.speed, 15, 0.01);
  EXPECT_NEAR(r.ask, 400, 0.1);
  // Straight, no steer: the driver's torque, all of it, shared (once the QP's smoothing has
  // brought it up from none)
  for (int i = 0; i < 20; ++i) {
    r = tick(15, 0, 400);
  }
  double total = 0;
  for (double m : r.motor_nm) {
    EXPECT_GT(m, 0);
    total += m * car.hub_ratio * car.hub_gear_eff;
  }
  EXPECT_NEAR(total, 400, 1);

  // Each input gone for longer than it may be: not asking, nothing sent
  for (int i = 0; i < 25; ++i) {
    r = tick(15, 0, 400, false);
  }
  EXPECT_FALSE(r.engage);
  EXPECT_EQ(r.reasons, HubTorqueController::kNoVectornav);
  for (double m : r.motor_nm) {
    EXPECT_EQ(m, 0);
  }
  for (int i = 0; i < 25; ++i) {
    r = tick(15, 0, 400, true, false);
  }
  EXPECT_EQ(r.reasons, HubTorqueController::kNoWheelSpeed);
  for (int i = 0; i < 15; ++i) {
    r = tick(15, 0, 400, true, true, false);
  }
  EXPECT_EQ(r.reasons, HubTorqueController::kNoDriverRequest);
  EXPECT_TRUE(tick(15, 0, 400).engage);
}

TEST_F(Bus, TheSteerFromTheStackThenThePot) {
  // No steer: no target, no yaw moment
  auto r = tick(15, 0.3, 400);
  EXPECT_FALSE(r.has_steer);
  EXPECT_EQ(r.yaw_moment, 0);
  // The pot, calibrated: 50 counts at 0.001 rad, left
  steering_pot(2098);
  r = tick(15, 0, 400);
  EXPECT_TRUE(r.has_steer);
  EXPECT_NEAR(r.yaw_ref, 15 * 0.05 / car.wheelbase, 1e-6);
  EXPECT_GT(r.yaw_moment, 0);  // turning left, not yet yawing: a moment to the left
  EXPECT_GT(r.motor_nm[1] + r.motor_nm[3], r.motor_nm[0] + r.motor_nm[2]);
  // The stack's steer wins while it's fresh: 3 deg right
  dv_steer(-3);
  r = tick(15, 0, 400);
  EXPECT_NEAR(r.yaw_ref, 15 * (-3 * kPi / 180) / car.wheelbase, 1e-6);
  EXPECT_LT(r.yaw_moment, 0);
  // ...and the pot again once it's stale
  for (int i = 0; i < 6; ++i) {
    steering_pot(2098);
    r = tick(15, 0, 400);
  }
  EXPECT_NEAR(r.yaw_ref, 15 * 0.05 / car.wheelbase, 1e-6);
}

TEST_F(Bus, AYawRateRequest) {
  // The plan's yaw rate where the steer is the plan's; the steer's away from it on top
  steering_pot(2048 + 50);
  controller->set_yaw_request(0.05, 0.4, now_us);
  auto r = tick(15, 0.4, 400);
  EXPECT_TRUE(r.has_request);
  EXPECT_NEAR(r.yaw_ref, 0.4, 1e-9);
  steering_pot(2048 + 80);
  controller->set_yaw_request(0.05, 0.4, now_us);
  r = tick(15, 0.4, 400);
  EXPECT_NEAR(r.yaw_ref, 0.4 + 15 * 0.03 / car.wheelbase, 1e-6);
  // Stale after 100 ms: the steer's own target
  for (int i = 0; i < 11; ++i) {
    steering_pot(2048 + 80);
    r = tick(15, 0.4, 400);
  }
  EXPECT_FALSE(r.has_request);
  EXPECT_NEAR(r.yaw_ref, 15 * 0.08 / car.wheelbase, 1e-6);
}

TEST_F(Bus, AClearedRequest) {
  // The stack asks for nothing (YawRequest.active false): the steer's own target at once, not
  // 100 ms later; and a new request is taken again
  steering_pot(2048 + 80);
  controller->set_yaw_request(0.05, 0.4, now_us);
  auto r = tick(15, 0.4, 400);
  EXPECT_TRUE(r.has_request);
  controller->clear_yaw_request();
  steering_pot(2048 + 80);
  r = tick(15, 0.4, 400);
  EXPECT_FALSE(r.has_request);
  EXPECT_NEAR(r.yaw_ref, 15 * 0.08 / car.wheelbase, 1e-6);
  controller->set_yaw_request(0.05, 0.4, now_us);
  steering_pot(2048 + 80);
  r = tick(15, 0.4, 400);
  EXPECT_TRUE(r.has_request);
}

TEST_F(Bus, AFrameStampedAfterTheStepsClockIsFresh) {
  // The reader can stamp a frame after the control loop read its clock: the newest there is, not
  // 2^32 us old. A frame of that read stale would send engage = false, and the VCU would take
  // control back until the driver lifted. Also across the 32-bit wrap of the clock
  for (const uint32_t start : {1'000'000u, 0xFFFFFFFFu - 300'000u}) {
    SetUp();
    now_us = start;
    stamp_ahead_us = 15'000;  // 5 ms after the step that follows
    for (int i = 0; i < 100; ++i) {
      const auto r = tick(15, 0, 400);
      ASSERT_TRUE(r.engage) << start << " " << i;
      ASSERT_EQ(r.reasons, 0) << start << " " << i;
    }
    stamp_ahead_us = 0;
    for (int i = 0; i < 100; ++i) {
      ASSERT_TRUE(tick(15, 0, 400).engage) << start << " " << i;
    }
  }
}

TEST_F(Bus, NotANumberHandsBackAndStartsAfresh) {
  // A NaN in (here a yaw rate request's) would stay in the integrator: that step asks for no
  // control, and the next starts from a clean state
  steering_pot(2098);
  for (int i = 0; i < 20; ++i) {
    tick(15, 0.2, 400);
  }
  controller->set_yaw_request(std::nan(""), std::nan(""), now_us);
  auto r = tick(15, 0.2, 400);
  EXPECT_FALSE(r.engage);
  EXPECT_EQ(r.reasons, HubTorqueController::kNotFinite);
  for (double m : r.motor_nm) {
    EXPECT_EQ(m, 0);
  }
  // The request goes stale: back in control, every torque a number
  for (int i = 0; i < 12; ++i) {
    steering_pot(2098);
    r = tick(15, 0.2, 400);
  }
  EXPECT_TRUE(r.engage);
  EXPECT_FALSE(r.has_request);
  for (double m : r.motor_nm) {
    EXPECT_TRUE(std::isfinite(m));
  }
  EXPECT_TRUE(std::isfinite(r.yaw_moment));
}

TEST_F(Bus, OnlyTheFramesItUses) {
  EXPECT_FALSE(HubTorqueController::wants(pi_motor_torque_command_id()));
  const uint8_t data[8] = {};
  EXPECT_FALSE(controller->on_frame(pi_motor_torque_command_id(), data, 8, now_us));
}

}  // namespace
