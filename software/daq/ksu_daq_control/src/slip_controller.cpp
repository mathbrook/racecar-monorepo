#include "ksu_daq/control/slip_controller.hpp"

#include <vcu_control.h>

#include <algorithm>
#include <atomic>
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
// vehicle's parameters instead of the VCU's headers. The tuning is a copy of the VCU's: when one changes,
// change the other (firmware/vcu/src/traction_control.cpp has the same note)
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

namespace {

// One input as the CAN thread leaves it for the control loop: the latest value, when it came, and
// a count of frames so the loop can tell a new one. The reader writes (one thread), the control
// loop reads, neither waits for the other; signals are independent, so no one needs a consistent set
struct Signal {
  std::atomic<float> value{0};
  std::atomic<uint32_t> at_us{0};
  std::atomic<uint32_t> frames{0};

  void put(float v, uint32_t now_us) {
    value.store(v, std::memory_order_relaxed);
    at_us.store(now_us, std::memory_order_relaxed);
    frames.fetch_add(1, std::memory_order_release);
  }
  bool heard() const { return frames.load(std::memory_order_acquire) != 0; }
  // The age is signed: the reader can stamp a frame after the control loop read its clock, and
  // that frame (a little in the "future") is the freshest there is, not 71 minutes old
  bool fresh(uint32_t now_us, uint32_t timeout_ms) const {
    return heard() && int32_t(now_us - at_us.load(std::memory_order_relaxed)) <= int32_t(timeout_ms * 1000u);
  }
};

}  // namespace

struct SlipController::Impl {
  vcu_config_t cfg{};
  // The controller's state, its size known only to vcu_control.cpp; max_align_t for alignment
  std::vector<std::max_align_t> state;
  vcu_inputs_t in{};
  vcu_outputs_t out{};
  bool started = false;  // the controller was set up at least once (out.learned is then what it learned)
  bool running = false;  // ...and has been stepping since its inputs last came back

  // Written by the CAN thread
  Signal wheel[4], vn_velocity, vn_accel, motor_rpm, motor_torque, driver_torque;
  // Control loop only: the frame counts it has taken in, and its clock
  uint32_t wheel_seen[4] = {}, vn_seen = 0, motor_rpm_seen = 0, motor_torque_seen = 0;
  // The controller's own clock: one control period on each step, however the loop's timer jittered
  // (a step 9.6 ms after the last would otherwise miss vcu_control's gate, now >= next control)
  uint32_t clock_us = 0, last_real_us = 0;

  // The controller's ground speed starts at 0 and takes the VectorNav's 20% a frame: started
  // while moving, its first control periods would see the wheels racing the "ground" and cut the
  // torque. So it hears the latest inputs 40 times in a few microseconds first (no control
  // period passes, so no PI ticks, and no time to integrate acceleration), then steps from there
  void start(uint32_t now_us) {
    constexpr uint32_t kPrerollSteps = 40;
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
    clock_us = t0 + 100;  // the step that follows adds a period
    last_real_us = now_us;
  }

  // The latest inputs into in, flagged new where a frame came since the last step
  void take_inputs() {
    for (int w = 0; w < 4; ++w) {
      in.ws_rpm[w] = wheel[w].value.load(std::memory_order_relaxed);
      const uint32_t n = wheel[w].frames.load(std::memory_order_acquire);
      in.ws_rpm_new[w] = n != wheel_seen[w];
      wheel_seen[w] = n;
    }
    const auto take = [](const Signal& s, uint32_t& seen, float& value, uint8_t& is_new) {
      value = s.value.load(std::memory_order_relaxed);
      const uint32_t n = s.frames.load(std::memory_order_acquire);
      is_new = n != seen;
      seen = n;
    };
    take(vn_velocity, vn_seen, in.vn_vel_x, in.vn_new);
    take(motor_rpm, motor_rpm_seen, in.motor_rpm, in.motor_rpm_new);
    take(motor_torque, motor_torque_seen, in.motor_torque_fb, in.motor_torque_new);
    in.vn_accel_x = vn_accel.value.load(std::memory_order_relaxed);
    in.driver_torque_nm = driver_torque.value.load(std::memory_order_relaxed);
  }
};

SlipController::SlipController(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
SlipController::~SlipController() = default;

bool SlipController::sees_motor() {
#ifdef KSU_CAN_HAS_M165_Motor_Position_Info
  return true;
#else
  return false;
#endif
}

std::unique_ptr<SlipController> SlipController::create(const models::VehicleParams& params, uint32_t period_us,
                                                       std::string& error) {
  auto impl = std::make_unique<Impl>();
  if (!config(params, period_us, impl->cfg, error)) {
    return nullptr;
  }
  impl->state.resize((vcu_state_size() + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
  return std::unique_ptr<SlipController>(new SlipController(std::move(impl)));
}

bool SlipController::wants(uint32_t id) {
  switch (id) {
    case ksu::can::an1_fl_wheelspeed::kId:
    case ksu::can::an1_fr_wheelspeed::kId:
    case ksu::can::an1_rl_wheelspeed::kId:
    case ksu::can::an1_rr_wheelspeed::kId:
    case ksu::can::vectornav_velocity::kId:
    case ksu::can::vectornav_acceleration::kId:
#ifdef KSU_CAN_HAS_M165_Motor_Position_Info
    case ksu::can::M165_Motor_Position_Info::kId:
    case ksu::can::M172_Torque_And_Timer_Info::kId:
#endif
    case ksu::can::vcu_pi_status::kId:
      return true;
    default:
      return false;
  }
}

bool SlipController::on_frame(uint32_t id, const uint8_t* data, uint8_t len, uint32_t now_us) {
  Impl& s = *impl_;
  const auto wheel = [&](auto message, int w) {
    if (message.decode(data, len)) {
      s.wheel[w].put(float(message.wheel_rpm), now_us);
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
        s.vn_velocity.put(float(std::hypot(m.vn_v_n, m.vn_v_e)), now_us);
      }
      return true;
    }
    case ksu::can::vectornav_acceleration::kId: {
      ksu::can::vectornav_acceleration m;
      if (m.decode(data, len)) {
        s.vn_accel.put(float(m.vn_accel_x), now_us);
      }
      return true;
    }

#ifdef KSU_CAN_HAS_M165_Motor_Position_Info
    case ksu::can::M165_Motor_Position_Info::kId: {
      ksu::can::M165_Motor_Position_Info m;
      if (m.decode(data, len)) {
        s.motor_rpm.put(float(m.INV_Motor_Speed), now_us);
      }
      return true;
    }
    case ksu::can::M172_Torque_And_Timer_Info::kId: {
      ksu::can::M172_Torque_And_Timer_Info m;
      if (m.decode(data, len)) {
        s.motor_torque.put(float(m.INV_Torque_Feedback), now_us);
      }
      return true;
    }
#endif

    case ksu::can::vcu_pi_status::kId: {
      ksu::can::vcu_pi_status m;
      if (m.decode(data, len)) {
        s.driver_torque.put(float(m.vcu_pi_driver_torque), now_us);
      }
      return true;
    }
    default:
      return false;
  }
}

SlipController::Result SlipController::step(uint32_t now_us) {
  Impl& s = *impl_;
  Result r;

  if (!s.vn_velocity.fresh(now_us, kInputTimeoutMs)) {
    r.reasons |= kNoVectornav;
  }
  if (!s.motor_rpm.fresh(now_us, kInputTimeoutMs)) {
    r.reasons |= kNoMotorSpeed;
  }
  if (!s.driver_torque.fresh(now_us, kStatusTimeoutMs)) {
    r.reasons |= kNoDriverRequest;
  }
  if (r.reasons != 0) {
    // It can't control blind: no ceiling, and it starts again when its inputs are back. That is
    // also what clears a gear ratio fault, as the VCU's TC clears its own by being chosen again
    s.running = false;
    return r;
  }

  s.take_inputs();
  if (!s.running) {
    s.start(now_us);
  }

  // A control period per step; more if the loop was held up for whole periods
  const uint32_t period = s.cfg.control_period_us;
  const uint32_t periods = std::max<uint32_t>(1, (now_us - s.last_real_us + period / 2) / period);
  s.last_real_us = now_us;
  s.clock_us += periods * period;
  s.in.now_us = s.clock_us;
  vcu_step(s.state.data(), &s.in, &s.out);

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
