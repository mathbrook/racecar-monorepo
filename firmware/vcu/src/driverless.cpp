#include "driverless.hpp"

namespace dv {

bool driverless(Mission m) {
  switch (m) {
  case Mission::INSPECTION:
  case Mission::EBS_TEST:
  case Mission::ACCELERATION:
  case Mission::SKIDPAD:
  case Mission::AUTOCROSS:
  case Mission::TRACKDRIVE:
    return true;
  case Mission::NONE:
  case Mission::MANUAL:
    break;
  }
  return false;
}

void DriverlessSystem::open_relay(Reason r) {
  if (!relay)
    return;
  relay = false;
  relay_opened = true;
  if (r != Reason::NONE && why == Reason::NONE)
    why = r;
}

void DriverlessSystem::start_over() {
  relay = false;
  relay_opened = false;
  ready_to_drive = false;
  finished = false;
  locked = Mission::NONE;
}

Status DriverlessSystem::decide(const Inputs &in) const {
  if (in.ebs == Ebs::ACTIVATED) {
    if (!emergency && finished && !in.remote_stop &&
        (stopped || current == Status::FINISHED))
      return Status::FINISHED;
    return Status::EMERGENCY;
  }
  // Ready to drive holds until the run ends: once the relay opens, the
  // armed EBS activates within its delay and that answers the flowchart
  // The VCU gets there after Go (inverter, buzzer): the stack drives only
  // once it has (DT.2.2.2)
  if (ready_to_drive && (in.vehicle_ready || current == Status::DRIVING) &&
      (relay || in.ebs == Ebs::ARMED))
    return Status::DRIVING;
  if (relay && driverless(in.mission) && in.dsms_on && in.ebs == Ebs::ARMED &&
      in.dsb_ok && in.ts_active && in.brakes_engaged)
    return Status::READY;
  return Status::OFF;
}

Outputs DriverlessSystem::step(const Inputs &in, uint32_t now_ms) {
  const bool go = in.go && !last_go;
  last_go = in.go;
  if (!in.standstill)
    moving_at_ms = now_ms;
  stopped = in.standstill && now_ms - moving_at_ms >= STANDSTILL_HOLD_MS;

  // The relay closed: anything wrong opens it, the first cause kept. The
  // remote stop has already opened the circuit; the relay follows. The EBS
  // activating comes last: it activates the moment it has a reason, so it
  // often arrives with that reason (the DSB's fault), which says more
  if (relay) {
    const bool driving = current == Status::DRIVING;
    if (in.remote_stop)
      open_relay(Reason::REMOTE_STOP);
    else if (!in.dsms_on)
      open_relay(Reason::DSMS_OFF);
    else if (in.mission != locked)
      open_relay(Reason::MISSION_CHANGED);
    else if (!in.dsb_ok)
      open_relay(Reason::DSB_FAULT);
    else if (!driving && !in.brakes_engaged)
      open_relay(Reason::BRAKE_RELEASED);
    else if (driving && !in.steering_ok)
      open_relay(Reason::STEERING_FAULT);
    // The stack ends the run (#539), whatever the state with the relay
    // closed: Off before Ready, Ready, Driving (its Finished asked for or
    // not). The same as any fault: the relay opens, the EBS brakes,
    // Emergency until it's released
    else if (in.stack_abort) {
      open_relay(Reason::STACK_ABORT);
      if (why == Reason::STACK_ABORT)
        abort_why = in.stack_abort_reason;
    } else if (driving && !in.stack_alive)
      open_relay(Reason::STACK_SILENT);
    else if (driving && !in.vehicle_ready)
      open_relay(Reason::TS_LOST);
    else if (in.ebs == Ebs::ACTIVATED)
      open_relay(Reason::EBS_TRIGGERED);
  }
  // The VCU left ready to drive while driving: the Go that took it there is
  // spent, whatever the relay did (DD.3.2.2)
  if (current == Status::DRIVING && !in.vehicle_ready)
    ready_to_drive = false;

  // The DSMS off and the EBS released: the next run starts from scratch
  if (!in.dsms_on && in.ebs == Ebs::UNAVAILABLE)
    start_over();

  // The DV relay closes in Driverless Mode once the brakes hold pressure
  // (DT.4), and only once a run. Never while the stack says the run's over:
  // a stack that aborted stays aborted until it's restarted. Said in
  // vcu_dv_status while it holds the relay open, so the DSO knows why the car
  // never reaches Ready
  abort_held = !relay && !relay_opened && in.stack_abort;
  held_why = abort_held ? in.stack_abort_reason : AbortReason::NONE;
  if (!relay && !relay_opened && in.dsms_on && driverless(in.mission) &&
      in.ebs == Ebs::ARMED && in.dsb_ok && in.brakes_engaged &&
      !in.stack_abort) {
    relay = true;
    locked = in.mission;
    why = Reason::NONE;
    abort_why = AbortReason::NONE;
  }

  // Go, after at least 5 s in Ready (DD.3.2.2), with a stack to drive
  if (current == Status::READY && relay && go && in.stack_alive &&
      now_ms - ready_since_ms >= READY_BEFORE_GO_MS) {
    ready_to_drive = true;
    go_at_ms = now_ms;
  }

  // DD.3.2.3: not moving for the first DRIVING_HOLD_MS of Driving. The stack
  // isn't let drive, so the VCU holds the brakes (hold_brakes, below), and
  // its Finished isn't taken: a spurious one at the line mustn't end the run
  // there. The inspection is exempt: the car's on stands
  const bool held = current == Status::DRIVING &&
                    locked != Mission::INSPECTION &&
                    now_ms - driving_since_ms < DRIVING_HOLD_MS;

  // Finished is the stack's to ask for (#543): its mission done, the car
  // brought to a stop by its own brakes. The VCU accepts it only on the
  // flowchart's conditions (DO.1.1.1): Driving, the relay closed (no fault
  // this pass), at a standstill that lasts. Then it opens the relay, and the
  // EBS activated with the mission finished is Finished. Asked for while
  // rolling, nothing changes: the stack still drives (with the VCU's brake
  // floor, brake_floor), every check stands. Not in the 3 s hold
  if (current == Status::DRIVING && relay && in.stack_finished && !held &&
      stopped) {
    finished = true;
    open_relay(Reason::NONE);
  }
  // The inspection's backstop (DO.1.3.2): the stack hasn't ended it by
  // INSPECTION_END_MS after Go. Finished at a standstill (on stands, the
  // car's still), otherwise Emergency
  if (current == Status::DRIVING && relay && locked == Mission::INSPECTION &&
      now_ms - go_at_ms >= INSPECTION_END_MS) {
    if (stopped) {
      finished = true;
      open_relay(Reason::NONE);
    } else {
      open_relay(Reason::INSPECTION_OVERRUN);
    }
  }

  const Status next = decide(in);
  // Go counts only for the run it was given in: Ready (the car getting
  // there) or Driving. Lost TS, DSMS off, a fault: Go has to be given again
  if (next != Status::READY && next != Status::DRIVING)
    ready_to_drive = false;
  if (next == Status::READY && current != Status::READY)
    ready_since_ms = now_ms;
  // Driving starts when the VCU's ready to drive, after the buzzer, not at Go
  if (next == Status::DRIVING && current != Status::DRIVING)
    driving_since_ms = now_ms;
  if (next == Status::EMERGENCY && !emergency) {
    emergency = true;
    emergency_since_ms = now_ms;
    if (why == Reason::NONE)
      why = in.remote_stop ? Reason::REMOTE_STOP : Reason::EBS_TRIGGERED;
  }
  // The run ends at Emergency or Finished: no more ready to drive
  if (next == Status::EMERGENCY || next == Status::FINISHED)
    ready_to_drive = false;
  if (in.ebs != Ebs::ACTIVATED)
    emergency = false;
  current = next;

  Outputs out;
  out.status = current;
  out.close_relay = relay;
  out.ready_to_drive = ready_to_drive;
  // The hold (DD.3.2.3) as of this pass's status: Driving may have begun
  // just now
  const bool hold = locked != Mission::INSPECTION &&
                    now_ms - driving_since_ms < DRIVING_HOLD_MS;
  out.stack_drives =
      current == Status::DRIVING && relay && in.vehicle_ready && !hold;
  out.brake_floor = out.stack_drives && in.stack_finished;
  out.hold_brakes =
      in.dsms_on && driverless(in.mission) && !relay_opened && !out.stack_drives;

  // DO.1.1.3: the status lights. DT.1.4: the alert sound in Emergency
  const bool flash_on = (now_ms / FLASH_HALF_PERIOD_MS) % 2 == 0;
  switch (current) {
  case Status::OFF:
    break;
  case Status::READY:
    out.light = Light::YELLOW;
    out.light_lit = true;
    break;
  case Status::DRIVING:
    out.light = Light::YELLOW;
    out.light_lit = flash_on;
    break;
  case Status::FINISHED:
    out.light = Light::BLUE;
    out.light_lit = true;
    break;
  case Status::EMERGENCY: {
    out.light = Light::BLUE;
    out.light_lit = flash_on;
    const uint32_t in_emergency = now_ms - emergency_since_ms;
    out.alert_sound = in_emergency < ALERT_MS &&
                      (in_emergency / FLASH_HALF_PERIOD_MS) % 2 == 0;
    break;
  }
  }
  return out;
}

} // namespace dv
