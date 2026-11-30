#include "pi_supervisor.hpp"
#include "parameters.hpp"
#include <ksu_can.hpp>

namespace pi_frame {

// The frames are protocols/can's (pi_torque_command, pi_motor_torque_command):
// their layout, counter and CRC come from its codec, so the VCU, the Pi
// (software/daq) and the tools can't disagree about them

uint8_t crc8(uint32_t id, const uint8_t *data, size_t len) {
  uint8_t crc = 0xFF;
  crc = ksu::can::crc8_j1850_update(crc, uint8_t(id));
  crc = ksu::can::crc8_j1850_update(crc, uint8_t(id >> 8));
  for (size_t i = 0; i < len; i++)
    crc = ksu::can::crc8_j1850_update(crc, data[i]);
  return uint8_t(crc ^ 0xFF);
}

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

void PiSupervisor::reject(reason r) {
  why = r;
  healthy_run = false; // restarts the clock
  // Drops control at the next step, even if a good frame comes before it
  restarted = true;
  if (rejected < 255)
    rejected++;
}

bool PiSupervisor::accept(command c, bool values_ok, uint8_t counter,
                          uint32_t now_ms) {
  // The first frame after a silence (or ever) starts afresh: the counter
  // has nothing to follow on from (a restarted controller starts its own
  // wherever), and control has to be earned again from here
  const bool after_silence =
      !heard || now_ms - last_valid_ms > PI_COMMAND_TIMEOUT_MS;

  // Up to two frames lost is fine; the same counter again (stuck, or a
  // repeat) or a jump isn't. Either way the next one is judged from here
  const uint8_t ahead = uint8_t((counter - last_counter[c]) & 0x0F);
  const bool counter_ok =
      !have_counter[c] || after_silence || (ahead >= 1 && ahead <= 3);
  have_counter[c] = true;
  last_counter[c] = counter;

  if (!values_ok) {
    reject(PI_BAD_VALUE);
    return false;
  }
  if (!counter_ok) {
    reject(PI_BAD_COUNTER);
    return false;
  }

  // A change of command (ceiling to per-motor, or back) is earned afresh too
  if (after_silence || c != source) {
    restarted |= healthy_run;
    healthy_run = false;
  }
  source = c;
  heard = true;
  last_valid_ms = now_ms;
  if (!healthy_run) {
    healthy_run = true;
    healthy_since_ms = now_ms;
  }
  return true;
}

void PiSupervisor::on_frame(const uint8_t *d, uint8_t len, uint32_t now_ms) {
  using M = ksu::can::pi_torque_command;
  if (len != M::kLength)
    return reject(PI_BAD_VALUE);
  if (!ksu::can::crc_ok<M>(d, len))
    return reject(PI_BAD_CHECKSUM);

  M m;
  m.decode(d, len);
  const bool values_ok =
      ksu::can::unused_bits_clear<M>(d, len) && m.pi_torque_ceiling <= full_scale;
  if (!accept(CEILING, values_ok, m.pi_counter, now_ms))
    return;
  pi_ceiling = m.pi_torque_ceiling;
  engage = m.pi_engage;
}

void PiSupervisor::on_motor_frame(const uint8_t *d, uint8_t len,
                                  uint32_t now_ms, uint8_t positions) {
  using M = ksu::can::pi_motor_torque_command;
  // Not a car with hub motors: nothing it could mean
  if (len != M::kLength || !positions)
    return reject(PI_BAD_VALUE);
  if (!ksu::can::crc_ok<M>(d, len))
    return reject(PI_BAD_CHECKSUM);

  M m;
  m.decode(d, len);
  bool values_ok = ksu::can::unused_bits_clear<M>(d, len);
  const double nm[pi_frame::MOTORS] = {m.pi_motor_torque_fl, m.pi_motor_torque_fr,
                                       m.pi_motor_torque_rl, m.pi_motor_torque_rr};
  // A motor the car doesn't have gets nothing
  for (size_t p = 0; p < pi_frame::MOTORS; p++)
    if (!(positions & (1u << p)) && nm[p] != 0)
      values_ok = false;
  if (!accept(MOTORS, values_ok, m.pi_motor_counter, now_ms))
    return;
  for (size_t p = 0; p < pi_frame::MOTORS; p++)
    motor[p] = nm[p];
  engage = m.pi_motor_engage;
}

bool PiSupervisor::healthy(uint32_t now_ms) const {
  return heard && healthy_run && engage &&
         now_ms - last_valid_ms <= PI_COMMAND_TIMEOUT_MS;
}

double PiSupervisor::step(uint32_t now_ms, double local_nm, bool off_throttle,
                          double full_nm) {
  const uint32_t dt_ms = now_ms - last_step_ms;
  last_step_ms = now_ms;
  if (!(local_nm > 0))
    local_nm = 0;

  if (current == PI_CONTROL && (!healthy(now_ms) || restarted)) {
    current = LOCAL_CONTROL;
    ramping = true;
    ramp_nm = pi_ceiling;
  }
  restarted = false;

  if (current == LOCAL_CONTROL) {
    if (!heard || now_ms - last_valid_ms > PI_COMMAND_TIMEOUT_MS)
      why = PI_SILENT;
    else if (!healthy_run)
      ; // still the reason it was rejected
    else if (!engage)
      why = PI_NOT_REQUESTED;
    else if (now_ms - healthy_since_ms < PI_HEALTHY_MS)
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
