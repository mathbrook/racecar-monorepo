#include "ksu_daq/control/hub_torque_controller.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

#include "ksu_can.hpp"  // the CAN codec (protocols/can)

namespace ksu_daq::control {

namespace {

constexpr double kPi = 3.141592653589793;
// Older than this and an input is gone: the VCU's TC_INPUT_TIMEOUT_MS, as the slip controller
constexpr uint32_t kInputTimeoutMs = 200;
constexpr uint32_t kStatusTimeoutMs = 100;      // vcu_pi_status comes every 10 ms
constexpr uint32_t kDvCommandTimeoutMs = 50;    // dv_drive_command's stale_after
constexpr uint32_t kSteeringTimeoutMs = 200;    // an1_steeringpot comes every 50 ms
constexpr uint32_t kYawRequestTimeoutMs = 100;

// The latest value of one input, when it came: written by the CAN thread, read by the control loop
struct Signal {
  std::atomic<double> value{0};
  std::atomic<uint32_t> at_us{0};
  std::atomic<uint32_t> frames{0};

  void put(double v, uint32_t now_us) {
    value.store(v, std::memory_order_relaxed);
    at_us.store(now_us, std::memory_order_relaxed);
    frames.fetch_add(1, std::memory_order_release);
  }
  double get() const { return value.load(std::memory_order_relaxed); }
  // The age is signed: the reader can stamp a frame after the control loop read its clock, and
  // that frame (a little in the "future") is the freshest there is, not 71 minutes old
  bool fresh(uint32_t now_us, uint32_t timeout_ms) const {
    return frames.load(std::memory_order_acquire) != 0 &&
           int32_t(now_us - at_us.load(std::memory_order_relaxed)) <= int32_t(timeout_ms * 1000u);
  }
};

}  // namespace

struct HubTorqueController::Impl {
  Impl(const TorqueCar& car, const Options& o)
      : options(o), tv(car, o.mode, o.period_us * 1e-6, o.tuning) {}

  Options options;
  TorqueVectoring tv;
  Signal wheel_rpm[4], v_north, v_east, heading_deg, yaw_rate, accel_x, accel_y, driver_torque, dv_steer_deg,
      steer_raw, request_steer, request_yaw_rate;
  std::atomic<bool> request_cleared{false};
  // The accelerations lagged as the load transfer is (the car's pitch_tau and roll_tau): the control loop's
  double ax = 0, ay = 0;
  bool running = false;
};

HubTorqueController::HubTorqueController(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
HubTorqueController::~HubTorqueController() = default;

std::unique_ptr<HubTorqueController> HubTorqueController::create(const TorqueCar& car, const Options& options) {
  if (options.period_us == 0) {
    return nullptr;
  }
  return std::unique_ptr<HubTorqueController>(new HubTorqueController(std::make_unique<Impl>(car, options)));
}

bool HubTorqueController::wants(uint32_t id) {
  switch (id) {
    case ksu::can::an1_fl_wheelspeed::kId:
    case ksu::can::an1_fr_wheelspeed::kId:
    case ksu::can::an1_rl_wheelspeed::kId:
    case ksu::can::an1_rr_wheelspeed::kId:
    case ksu::can::vectornav_velocity::kId:
    case ksu::can::vectornav_attitude::kId:
    case ksu::can::vectornav_gyro::kId:
    case ksu::can::vectornav_acceleration::kId:
    case ksu::can::vcu_pi_status::kId:
    case ksu::can::dv_drive_command::kId:
    case ksu::can::an1_steeringpot::kId:
      return true;
    default:
      return false;
  }
}

bool HubTorqueController::on_frame(uint32_t id, const uint8_t* data, uint8_t len, uint32_t now_us) {
  Impl& s = *impl_;
  const auto wheel = [&](auto message, int w) {
    if (message.decode(data, len)) {
      s.wheel_rpm[w].put(double(message.wheel_rpm), now_us);
    }
    return true;
  };
  switch (id) {
    case ksu::can::an1_fl_wheelspeed::kId:
      return wheel(ksu::can::an1_fl_wheelspeed{}, 0);
    case ksu::can::an1_fr_wheelspeed::kId:
      return wheel(ksu::can::an1_fr_wheelspeed{}, 1);
    case ksu::can::an1_rl_wheelspeed::kId:
      return wheel(ksu::can::an1_rl_wheelspeed{}, 2);
    case ksu::can::an1_rr_wheelspeed::kId:
      return wheel(ksu::can::an1_rr_wheelspeed{}, 3);
    case ksu::can::vectornav_velocity::kId: {
      ksu::can::vectornav_velocity m;
      if (m.decode(data, len)) {
        s.v_north.put(m.vn_v_n, now_us);
        s.v_east.put(m.vn_v_e, now_us);
      }
      return true;
    }
    case ksu::can::vectornav_attitude::kId: {
      ksu::can::vectornav_attitude m;
      if (m.decode(data, len)) {
        s.heading_deg.put(m.vn_yaw, now_us);
      }
      return true;
    }
    case ksu::can::vectornav_gyro::kId: {
      ksu::can::vectornav_gyro m;
      if (m.decode(data, len)) {
        s.yaw_rate.put(-m.vn_W_z, now_us);  // the VectorNav's z is down: + left is -z
      }
      return true;
    }
    case ksu::can::vectornav_acceleration::kId: {
      ksu::can::vectornav_acceleration m;
      if (m.decode(data, len)) {
        s.accel_x.put(m.vn_accel_x, now_us);
        s.accel_y.put(-m.vn_accel_y, now_us);  // its y is right
      }
      return true;
    }
    case ksu::can::vcu_pi_status::kId: {
      ksu::can::vcu_pi_status m;
      if (m.decode(data, len)) {
        s.driver_torque.put(m.vcu_pi_driver_torque, now_us);
      }
      return true;
    }
    case ksu::can::dv_drive_command::kId: {
      ksu::can::dv_drive_command m;
      if (m.decode(data, len)) {
        s.dv_steer_deg.put(m.dv_steering_angle, now_us);
      }
      return true;
    }
    case ksu::can::an1_steeringpot::kId: {
      ksu::can::an1_steeringpot m;
      if (m.decode(data, len)) {
        s.steer_raw.put(double(m.an1_uint12), now_us);
      }
      return true;
    }
    default:
      return false;
  }
}

void HubTorqueController::set_yaw_request(double steer_rad, double yaw_rate, uint32_t now_us) {
  impl_->request_steer.put(steer_rad, now_us);
  impl_->request_yaw_rate.put(yaw_rate, now_us);
  impl_->request_cleared.store(false, std::memory_order_release);
}

void HubTorqueController::clear_yaw_request() { impl_->request_cleared.store(true, std::memory_order_release); }

HubTorqueController::Result HubTorqueController::step(uint32_t now_us) {
  Impl& s = *impl_;
  const TorqueCar& car = s.tv.car();
  Result r;
  for (const Signal& w : s.wheel_rpm) {
    if (!w.fresh(now_us, kInputTimeoutMs)) {
      r.reasons |= kNoWheelSpeed;
    }
  }
  if (!s.v_north.fresh(now_us, kInputTimeoutMs) || !s.yaw_rate.fresh(now_us, kInputTimeoutMs) ||
      !s.accel_x.fresh(now_us, kInputTimeoutMs)) {
    r.reasons |= kNoVectornav;
  }
  if (!s.driver_torque.fresh(now_us, kStatusTimeoutMs)) {
    r.reasons |= kNoDriverRequest;
  }
  if (r.reasons != 0) {
    // Blind: no control asked for (the VCU's own split), and it starts afresh when its inputs are back
    s.running = false;
    return r;
  }

  TorqueVectoring::Inputs in;
  for (size_t w = 0; w < 4; ++w) {
    in.omega[w] = s.wheel_rpm[w].get() * 2 * kPi / 60;
  }
  // The body's forward speed: the velocity onto the heading (clockwise from north), else its size
  const double vn = s.v_north.get(), ve = s.v_east.get();
  if (s.heading_deg.fresh(now_us, kInputTimeoutMs)) {
    const double h = s.heading_deg.get() * kPi / 180;
    in.vx = vn * std::cos(h) + ve * std::sin(h);
  } else {
    in.vx = std::hypot(vn, ve);
  }
  in.yaw_rate = s.yaw_rate.get();
  const double dt = s.options.period_us * 1e-6;
  const auto lag = [dt](double tau) { return tau > 0 ? std::min(1.0, dt / tau) : 1.0; };
  if (!s.running) {
    s.tv.reset();
    s.ax = s.accel_x.get();
    s.ay = s.accel_y.get();
  } else {
    s.ax += lag(car.pitch_tau) * (s.accel_x.get() - s.ax);
    s.ay += lag(car.roll_tau) * (s.accel_y.get() - s.ay);
  }
  s.running = true;
  in.ax = s.ax;
  in.ay = s.ay;
  in.ask = s.driver_torque.get();

  in.steer = std::nan("");
  if (s.dv_steer_deg.fresh(now_us, kDvCommandTimeoutMs)) {
    in.steer = s.dv_steer_deg.get() * kPi / 180;
  } else if (s.options.steering && s.steer_raw.fresh(now_us, kSteeringTimeoutMs)) {
    in.steer = (s.steer_raw.get() - s.options.steering->center_counts) * s.options.steering->rad_per_count;
  }
  r.has_steer = std::isfinite(in.steer);
  if (!s.request_cleared.load(std::memory_order_acquire) && s.request_yaw_rate.fresh(now_us, kYawRequestTimeoutMs)) {
    in.plan = TorqueVectoring::Plan{s.request_steer.get(), s.request_yaw_rate.get()};
    r.has_request = true;
  }

  const TorqueVectoring::Outputs out = s.tv.step(in);
  bool finite = std::isfinite(out.yaw_moment);
  for (const double m : out.motor_nm) {
    finite = finite && std::isfinite(m);
  }
  if (!finite) {
    // Something it was given made it nonsense (a NaN carries in its integrator and filters): hand
    // control back for this frame, and start afresh from the next
    r.reasons |= kNotFinite;
    s.running = false;
    return r;
  }
  r.motor_nm = limit_for_vcu(car, out.motor_nm, in.omega, in.ask);
  r.engage = true;
  r.ask = in.ask;
  r.speed = in.vx;
  r.yaw_rate = in.yaw_rate;
  r.yaw_ref = out.yaw_ref;
  r.yaw_moment = out.yaw_moment;
  r.slip = out.slip;
  r.qp_optimal = out.qp_optimal;
  r.qp_iterations = out.qp_iterations;
  return r;
}

}  // namespace ksu_daq::control
