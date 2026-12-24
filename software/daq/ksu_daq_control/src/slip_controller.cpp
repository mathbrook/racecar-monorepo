#include "ksu_daq/control/slip_controller.hpp"

#include <vcu_control.h>

#include <cmath>
#include <cstddef>
#include <vector>

#include "ksu_can.hpp"  // the CAN codec (protocols/can)

namespace ksu_daq::control {

namespace {

// Older than this and an input is gone: the VCU's TC_INPUT_TIMEOUT_MS
constexpr uint32_t kInputTimeoutMs = 200;
// vcu_pi_status comes every 10 ms
constexpr uint32_t kStatusTimeoutMs = 100;
// Below this the controller isn't taking torque away
constexpr float kReducingBelow = 0.999f;
// The EMRAX 228's rotor, through the final drive (the VCU's: firmware/vcu/src/traction_control.cpp)
constexpr double kRotorInertia = 0.0421;

// The VCU's configuration in slip mode (firmware/vcu/src/traction_control.cpp, kmslap's
// FirmwareController.config() with the sweeps behind it), with the car's numbers from the
// vehicle's parameters instead of the VCU's headers. Keep the tuning in step with the VCU's
bool config(const models::VehicleParams& params, uint32_t period_us, vcu_config_t& c, std::string& error) {
  const auto car = [&](const char* name, double& out) {
    const auto* p = params.find(name);
    if (p == nullptr) {
      error = std::string("the vehicle parameters have no car.") + name;
      return false;
    }
    out = p->value;
    return true;
  };
  double mass, cg_height, wheelbase, front_weight, tire_radius, final_drive, driveline_eff, cla, cda, rho, crr,
      aero_front, wheel_inertia, driveline_inertia;
  if (!(car("mass", mass) && car("cg_height", cg_height) && car("wheelbase", wheelbase) &&
        car("front_weight", front_weight) && car("tire_radius", tire_radius) && car("final_drive", final_drive) &&
        car("driveline_eff", driveline_eff) && car("cla", cla) && car("cda", cda) && car("rho", rho) &&
        car("crr", crr) && car("aero_front", aero_front) && car("wheel_inertia", wheel_inertia) &&
        car("rear_driveline_inertia", driveline_inertia))) {
    return false;
  }

  c = vcu_config_t{};
  c.mode = VCU_MODE_SLIP_PI;

  c.mass = float(mass);
  c.cg_height = float(cg_height);
  c.wheelbase = float(wheelbase);
  c.cg_to_front = float((1 - front_weight) * wheelbase);
  c.tire_radius = float(tire_radius);
  c.final_drive = float(final_drive);
  c.driveline_eff = float(driveline_eff);
  // Two wheels and the driveline (0.21 of kmslap's), plus the rotor through the final drive
  c.rear_inertia = float(2 * wheel_inertia + driveline_inertia + kRotorInertia * final_drive * final_drive);
  c.cla = float(cla);
  c.cda = float(cda);
  c.rho = float(rho);
  c.crr = float(crr);
  c.aero_front = float(aero_front);
  c.torque_peak = float(SlipController::kMaxCeilingNm);

  c.ws_teeth = 0;  // the wheel speeds come decoded, over CAN
  c.ws_min_window_us = 10000;
  c.ws_timeout_us = kInputTimeoutMs * 1000;
  c.ws_valid_speed = 3.0f;
  c.vn_vel_gain = 0.2f;
  c.ws_vel_gain = 0.05f;
  c.accel_filter_tau = 0.02f;

  c.radius_cal_speed = 5.0f;
  c.radius_cal_rate = 1.0f;
  c.radius_tolerance = 0.05f;
  c.coast_torque = 2.0f;
  c.accel_bias_rate = 2.0f;

  c.control_period_us = period_us;
  c.slip_target = 0.10f;
  c.slip_speed_floor = 1.0f;
  c.kp = 0.05f;
  c.ki = 0.3f;
  c.recover_gain = 3.0f;
  c.scale_max = 1.5f;
  c.mu_init = 1.2f;
  c.mu_min = 0.6f;
  c.mu_max = 2.5f;
  c.mu_adapt_rate = 1.0f;
  c.mu_transfer_rate = 1.0f;
  c.torque_track_tol = 5.0f;

  c.ratio_check_revs = 2.0f;
  c.ratio_tolerance = 0.08f;
  c.ratio_fail_count = 2;
  return true;
}

}  // namespace

struct SlipController::Impl {
  vcu_config_t cfg{};
  // The controller's state, its size known only to vcu_control.cpp; max_align_t for alignment
  std::vector<std::max_align_t> state;
  vcu_inputs_t in{};
  vcu_outputs_t out{};
  bool started = false;  // the controller was set up at least once (out.learned is then what it learned)
  bool running = false;  // ...and has been stepping since its inputs last came back

  bool vn_heard = false, motor_heard = false, status_heard = false;
  uint32_t vn_at = 0, motor_at = 0, status_at = 0;

  static bool fresh(bool heard, uint32_t at, uint32_t now, uint32_t timeout) { return heard && now - at <= timeout; }

  // The controller's ground speed starts at 0 and takes the VectorNav's 20% a frame: started
  // while moving, its first control periods would see the wheels racing the "ground" and cut the
  // torque. So it hears the latest inputs 40 times in a few microseconds first (no control
  // period passes, so no PI ticks, and no time to integrate acceleration), then steps from there
  void start(uint32_t now_ms) {
    constexpr uint32_t kPrerollSteps = 40;
    const uint32_t now_us = now_ms * 1000u;
    const uint32_t t0 = now_us - cfg.control_period_us - 100;
    // What it learned (radii, accel bias) carries over a gap in its inputs
    vcu_init(state.data(), &cfg, started ? &out.learned : nullptr, t0);
    out.faults = 0;
    started = true;
    running = true;

    vcu_inputs_t heard = in;
    heard.driver_torque_nm = 0;
    heard.vn_new = 1;
    heard.motor_rpm_new = 1;
    heard.motor_torque_new = 1;
    for (auto& n : heard.ws_rpm_new) {
      n = 1;
    }
    for (uint32_t i = 1; i <= kPrerollSteps; ++i) {
      heard.now_us = t0 + i;
      vcu_step(state.data(), &heard, &out);
    }
    // The first of them ran a control period against a speed of 0, but the real step that follows is
    // a whole period on: it runs control again, with the speed the controller has by now
  }
};

SlipController::SlipController(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SlipController::~SlipController() = default;

std::unique_ptr<SlipController> SlipController::create(const models::VehicleParams& params, uint32_t period_us,
                                                       std::string& error) {
  auto impl = std::make_unique<Impl>();
  if (!config(params, period_us, impl->cfg, error)) {
    return nullptr;
  }
  impl->state.resize((vcu_state_size() + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
  return std::unique_ptr<SlipController>(new SlipController(std::move(impl)));
}

bool SlipController::on_frame(uint32_t id, const uint8_t* data, uint8_t len, uint32_t now_ms) {
  Impl& s = *impl_;
  const auto wheel = [&](auto message, int w) {
    if (message.decode(data, len)) {
      s.in.ws_rpm[w] = float(message.wheel_rpm);
      s.in.ws_rpm_new[w] = 1;
    }
    return true;
  };

  switch (id) {
    case ksu::can::an1_fl_wheelspeed::kId:
      return wheel(ksu::can::an1_fl_wheelspeed{}, VCU_FL);
    case ksu::can::an1_fr_wheelspeed::kId:
      return wheel(ksu::can::an1_fr_wheelspeed{}, VCU_FR);
    case ksu::can::an1_rl_wheelspeed::kId:
      return wheel(ksu::can::an1_rl_wheelspeed{}, VCU_RL);
    case ksu::can::an1_rr_wheelspeed::kId:
      return wheel(ksu::can::an1_rr_wheelspeed{}, VCU_RR);

    case ksu::can::vectornav_velocity::kId: {
      ksu::can::vectornav_velocity m;
      if (m.decode(data, len)) {
        // Ground speed: the car doesn't reverse, and in a corner it's the speed along the path
        // the rear tyres slip against, near enough (as the VCU takes it)
        s.in.vn_vel_x = float(std::hypot(m.vn_v_n, m.vn_v_e));
        s.in.vn_new = 1;
        s.vn_heard = true;
        s.vn_at = now_ms;
      }
      return true;
    }
    case ksu::can::vectornav_acceleration::kId: {
      ksu::can::vectornav_acceleration m;
      if (m.decode(data, len)) {
        s.in.vn_accel_x = float(m.vn_accel_x);
      }
      return true;
    }

#ifdef KSU_CAN_HAS_M165_Motor_Position_Info
    case ksu::can::M165_Motor_Position_Info::kId: {
      ksu::can::M165_Motor_Position_Info m;
      if (m.decode(data, len)) {
        s.in.motor_rpm = float(m.INV_Motor_Speed);
        s.in.motor_rpm_new = 1;
        s.motor_heard = true;
        s.motor_at = now_ms;
      }
      return true;
    }
    case ksu::can::M172_Torque_And_Timer_Info::kId: {
      ksu::can::M172_Torque_And_Timer_Info m;
      if (m.decode(data, len)) {
        s.in.motor_torque_fb = float(m.INV_Torque_Feedback);
        s.in.motor_torque_new = 1;
      }
      return true;
    }
#endif

    case ksu::can::vcu_pi_status::kId: {
      ksu::can::vcu_pi_status m;
      if (m.decode(data, len)) {
        s.in.driver_torque_nm = float(m.vcu_pi_driver_torque);
        s.status_heard = true;
        s.status_at = now_ms;
      }
      return true;
    }
    default:
      return false;
  }
}

SlipController::Result SlipController::step(uint32_t now_ms) {
  Impl& s = *impl_;
  Result r;

  if (!Impl::fresh(s.vn_heard, s.vn_at, now_ms, kInputTimeoutMs)) {
    r.reasons |= kNoVectornav;
  }
  if (!Impl::fresh(s.motor_heard, s.motor_at, now_ms, kInputTimeoutMs)) {
    r.reasons |= kNoMotorSpeed;
  }
  if (!Impl::fresh(s.status_heard, s.status_at, now_ms, kStatusTimeoutMs)) {
    r.reasons |= kNoDriverRequest;
  }
  if (r.reasons != 0) {
    // It can't control blind: no ceiling, and it starts again when its inputs are back
    s.running = false;
    return r;
  }
  if (!s.running) {
    s.start(now_ms);
  }

  s.in.now_us = now_ms * 1000u;
  vcu_step(s.state.data(), &s.in, &s.out);
  s.in.motor_rpm_new = s.in.motor_torque_new = s.in.vn_new = 0;
  for (auto& n : s.in.ws_rpm_new) {
    n = 0;
  }

  r.slip = s.out.slip;
  r.scale = s.out.scale;
  r.speed = s.out.v_est;
  if (s.out.faults & VCU_FAULT_GEAR_RATIO) {
    // Slip would be garbage: the controller has fallen back to passthrough itself
    r.reasons |= kGearRatio;
    return r;
  }
  const float cmd = s.out.torque_cmd_nm;
  if (std::isfinite(cmd) && s.out.scale < kReducingBelow && cmd < s.in.driver_torque_nm) {
    r.ceiling_nm = std::fmax(0.0, double(cmd));
    r.reducing = true;
  }
  return r;
}

}  // namespace ksu_daq::control
