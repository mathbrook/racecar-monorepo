#include "pi_supervisor.hpp"
#include "parameters.hpp"
#include <ksu_can.hpp>

namespace pi_frame {

// The frames are protocols/can's (pi_torque_command, pi_motor_torque_command):
// their layout, counter and CRC come from its codec, so the VCU, the Pi
// (software/daq) and the tools can't disagree about them

void encode(uint8_t out[8], double ceiling_nm, bool engage, uint8_t counter) {
  using M = ksu::can::pi_torque_command;
  M m;
  m.pi_torque_ceiling = ceiling_nm;
  m.pi_engage = engage;
  m.encode(out);
  ksu::can::seal<M>(out, counter);
}

void encode_motors(uint8_t out[8], const double motor_nm[MOTORS], bool engage,
                   uint8_t counter) {
  using M = ksu::can::pi_motor_torque_command;
  M m;
  m.pi_motor_torque_fl = motor_nm[0];
  m.pi_motor_torque_fr = motor_nm[1];
  m.pi_motor_torque_rl = motor_nm[2];
  m.pi_motor_torque_rr = motor_nm[3];
  m.pi_motor_engage = engage;
  m.encode(out);
  ksu::can::seal<M>(out, counter);
}

} // namespace pi_frame

// The receivers' timing is the spec's; this file's rules assume it's the
// supervisor's timeout
static_assert(ksu::can::pi_torque_command::kStaleAfterMs == PI_COMMAND_TIMEOUT_MS &&
                  ksu::can::pi_motor_torque_command::kStaleAfterMs ==
                      PI_COMMAND_TIMEOUT_MS,
              "protocols/can's stale_after for the Pi's commands is PI_COMMAND_TIMEOUT_MS");

// Why a frame the receiver turned down was bad
template <class R> static PiSupervisor::reason reason_of(typename R::Status s) {
  switch (s) {
  case R::BAD_CRC:
    return PiSupervisor::PI_BAD_CHECKSUM;
  case R::BAD_COUNTER:
    return PiSupervisor::PI_BAD_COUNTER;
  default: // the wrong length, a reserved bit set
    return PiSupervisor::PI_BAD_VALUE;
  }
}

void PiSupervisor::reject(reason r, bool latch) {
  why = r;
  healthy_run = false; // restarts the clock
  // Drops control at the next step, even if a good frame comes before it.
  // A frame the receiver turned down is latched there (take_fault)
  if (latch)
    restarted = true;
  if (rejected < 255)
    rejected++;
}

void PiSupervisor::accept(command c, uint32_t now_ms, bool was_valid) {
  // A change of command (ceiling to per-motor, or back), or a stream that's
  // only now trusted again (after a silence or a bad frame: the receiver
  // settles it), is earned afresh
  if (c != source || !was_valid) {
    restarted |= healthy_run && c != source;
    healthy_run = false;
  }
  source = c;
  if (!healthy_run) {
    healthy_run = true;
    healthy_since_ms = now_ms;
  }
}

void PiSupervisor::on_frame(const uint8_t *d, uint8_t len, uint32_t now_ms) {
  using R = decltype(rx_ceiling);
  const bool was_valid = rx_ceiling.valid(now_ms);
  const R::Status s = rx_ceiling.on_frame(d, len, now_ms);
  if (s != R::OK)
    return reject(reason_of<R>(s), false);
  const auto &m = rx_ceiling.msg;
  if (!(m.pi_torque_ceiling <= full_scale))
    return reject(PI_BAD_VALUE, true);
  accept(CEILING, now_ms, was_valid);
  pi_ceiling = m.pi_torque_ceiling;
  engage = m.pi_engage;
}

void PiSupervisor::on_motor_frame(const uint8_t *d, uint8_t len,
                                  uint32_t now_ms, uint8_t positions) {
  using R = decltype(rx_motors);
  // Not a car with hub motors: nothing it could mean
  if (!positions)
    return reject(PI_BAD_VALUE, true);
  const bool was_valid = rx_motors.valid(now_ms);
  const R::Status s = rx_motors.on_frame(d, len, now_ms);
  if (s != R::OK)
    return reject(reason_of<R>(s), false);
  const auto &m = rx_motors.msg;
  const double nm[pi_frame::MOTORS] = {m.pi_motor_torque_fl, m.pi_motor_torque_fr,
                                       m.pi_motor_torque_rl, m.pi_motor_torque_rr};
  // A motor the car doesn't have gets nothing
  for (size_t p = 0; p < pi_frame::MOTORS; p++)
    if (!(positions & (1u << p)) && nm[p] != 0)
      return reject(PI_BAD_VALUE, true);
  accept(MOTORS, now_ms, was_valid);
  for (size_t p = 0; p < pi_frame::MOTORS; p++)
    motor[p] = nm[p];
  engage = m.pi_motor_engage;
}

bool PiSupervisor::silent(uint32_t now_ms) const {
  return !rx_ceiling.fresh(now_ms) && !rx_motors.fresh(now_ms);
}

bool PiSupervisor::source_valid(uint32_t now_ms) const {
  return source == CEILING ? rx_ceiling.valid(now_ms) : rx_motors.valid(now_ms);
}

bool PiSupervisor::healthy(uint32_t now_ms) const {
  return healthy_run && engage && source_valid(now_ms);
}

double PiSupervisor::step(uint32_t now_ms, double local_nm, bool off_throttle,
                          double full_nm) {
  const uint32_t dt_ms = now_ms - last_step_ms;
  last_step_ms = now_ms;
  if (!(local_nm > 0))
    local_nm = 0;

  // A frame either receiver turned down since the last step: control goes,
  // whatever good frames came in between (both read, so both clear)
  const bool faulted = (rx_ceiling.take_fault() != decltype(rx_ceiling)::OK) |
                       (rx_motors.take_fault() != decltype(rx_motors)::OK);
  if (current == PI_CONTROL && (!healthy(now_ms) || restarted || faulted)) {
    current = LOCAL_CONTROL;
    ramping = true;
    ramp_nm = pi_ceiling;
  }
  restarted = false;

  if (current == LOCAL_CONTROL) {
    if (silent(now_ms))
      why = PI_SILENT;
    else if (!healthy_run)
      ; // still the reason it was rejected
    else if (!engage)
      why = PI_NOT_REQUESTED;
    else if (!source_valid(now_ms) || now_ms - healthy_since_ms < PI_HEALTHY_MS)
      why = PI_SETTLING;
    else if (!off_throttle)
      why = PI_WAITING_FOR_LIFT;
    else {
      current = PI_CONTROL;
      why = PI_OK;
      ramping = false;
    }
  }

  if (current == PI_CONTROL)
    return local_nm < pi_ceiling ? local_nm : pi_ceiling;

  if (ramping) {
    ramp_nm += full_nm * dt_ms / PI_FALLBACK_RAMP_MS;
    // Done once it's caught up with anything the driver could ask for, or
    // the driver has lifted and there's no step left to soften
    if (off_throttle || ramp_nm >= full_nm)
      ramping = false;
    else if (local_nm > ramp_nm)
      return ramp_nm;
  }
  return local_nm;
}

double PiSupervisor::ceiling() const {
  if (current == PI_CONTROL)
    return pi_ceiling;
  return ramping ? ramp_nm : -1;
}
