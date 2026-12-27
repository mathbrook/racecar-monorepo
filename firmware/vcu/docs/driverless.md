# The Driverless System

The VCU's half of a driverless run, to the FSAE Driverless Supplement 2027: the
Driverless System Status, the Driverless System relay in the shutdown circuit, when the
autonomy stack may drive, and when the stack's Finished is accepted. The plan it belongs to is
[sim/AUTONOMY.md](../../../sim/AUTONOMY.md). The code is `include/driverless.hpp` (the
state machine, no hardware) and its use in `VCU::tick()`. Tests:
`test/test_driverless`, each citing the rule it checks.

**The stack decides, the VCU executes** (decided 2026-12-26, #543). The stack on the car
computer makes every driving decision; the VCU is a thin safety executor. The state
machine's transitions are the stack's requests (Go aside, which is the DSO's) and the VCU's
safety reactions, which act whatever the stack says. The only way the VCU stops the car is to
open the DV relay. That opens the shutdown circuit, and the EBS (hardware) brakes. So every
fault ends the same way: relay open, EBS activated, Emergency. That includes the stack ending
the run itself (`dv_abort`, #539): off its course, its perception gone for good, its own fault.

## Who decides what

| Decision | Whose | Why there |
|---|---|---|
| The mission: the line, the laps, where to stop, how long the inspection runs | the stack | driving; the VCU has no track. The inspection's 26 s drive moved to the stack's `InspectionDriver` (#543) |
| Torque, steering, braking while Driving, braking to the stop | the stack | driving. Until #543 the VCU took over the brakes (20 bar) when the stack said it was done; now the stack stops the car itself |
| Braking regen first: how much each hub motor regenerates, the hydraulics the rest | the stack asks (`dv_regen_command`, #557) | braking is driving; the VCU bounds it (speed fade, BMS limits, each motor, the rear no more than the hydraulic bias) and reports what it gives (`docs/regen.md`, "Driverless"). Never the safety brake: the EBS, remote stop and abort are hydraulic |
| When the run is done | the stack asks (`dv_mission_finished`) | it knows the mission; the VCU accepts only on DO.1.1.1's conditions (below) |
| Ending a run it can't go on with | the stack asks (`dv_abort`, #539) | it knows the track; the VCU takes it as a fault |
| Accepting Finished: in Driving past the 3 s hold, the relay closed, a standstill that lasts (0.2 s under 0.1 m/s) | the VCU | DO.1.1.1: Finished is the mission finished *and* the car at a standstill; the status is the Driverless System's to show (DO.1.1.3) |
| The watchdog on the stack: `dv_drive_command` stale or bad while Driving (with its Finished asked for, too) | the VCU | a silent stack can't stop the car; the EBS must (DT.3.2) |
| The DV relay, the EBS, the shutdown circuit, the actuators' enables | the VCU only | DT.4, DO.2.3; DT.2.2.2 steering only when ready to drive |
| Ready: DSMS on, a DV mission, EBS armed, DSB good, TS active, brakes held | the VCU | DO.1.1.1, DT.3.1.3, DT.4 |
| Go only after 5 s in Ready, and only from the remote stop | the VCU | DD.3.2.2 |
| The 3 s hold after Driving begins, and no Finished in it | the VCU | DD.3.2.3 |
| The inspection's backstop: still Driving 29.5 s after Go, Finished at a standstill, else Emergency | the VCU | DO.1.3.2's 25-30 s; the stack's 26 s is the normal end |
| The brake floor: at least 20 bar once the stack asks for Finished, until accepted | the VCU | a weak stack brake mustn't leave the car creeping short of Finished (DD.2.1.3 b's 30 s) |
| The remote stop, the DSMS off, the mission switch moved, the DSB's fault, the steering's fault, the TS lost, the EBS on its own | the VCU, whatever the stack says | the remote stop DT.3.3; the DSMS DT.1.1; the mission switch DO.1.2.1; the DSB DT.3.1.3; the EBS DT.3.2 and DO.1.1.1. The steering fault and the TS lost are ours: the stack can't steer or drive through either |
| Hard bounds: torque 0 .. the drivetrain's `max_request()`, steering ±30°, the brakes held 20 bar before Driving | the VCU | the Pi supervisor's limits (`pi-supervisor.md`); DT.4 |
| The lights and the alert sound | the VCU | DO.1.1.3, DT.1.4.2 |

## The status

DO.1.1.1's flowchart, as `DriverlessSystem::step()` answers it every pass:

```mermaid
flowchart TD
    start([each pass]) --> ebs{EBS activated?<br/>opened after the startup check}
    ebs -- yes --> fin{"mission finished (the stack asked,<br/>the VCU accepted it at a standstill:<br/>0.2 s under 0.1 m/s), or already Finished,<br/>not opened by the remote stop,<br/>no Emergency since"}
    fin -- yes --> F[Finished]
    fin -- no --> E[Emergency]
    ebs -- no --> rtd{"ready to drive?<br/>Go after 5 s in Ready,<br/>and the VCU is in READY_TO_DRIVE"}
    rtd -- yes --> D[Driving]
    rtd -- no --> rdy{"DV relay closed, a DV mission,<br/>DSMS on, EBS armed, DSB good,<br/>TS active, brakes engaged"}
    rdy -- yes --> R[Ready]
    rdy -- no --> O[Off]
```

The same, as the transitions a run goes through:

```mermaid
stateDiagram-v2
    [*] --> Off
    Off --> Ready: DSMS on, DV mission, EBS armed,<br/>DSB good, brakes held, TS active
    Ready --> Driving: Go, after 5 s in Ready, the stack alive (DD.3.2.2);<br/>the VCU runs the buzzer, then READY_TO_DRIVE
    Off --> Emergency: the relay closed, the stack's abort
    Ready --> Emergency: any fault opens the relay,<br/>or the stack's abort (dv_abort)
    Driving --> Driving: for the first 3 s the car stands, the stack isn't let drive (DD.3.2.3);<br/>faults and the stack's abort still end it
    Driving --> Driving: the stack asks Finished while rolling, or in the 3 s hold:<br/>not accepted; rolling, the stack drives on, brakes at least 20 bar
    Driving --> Finished: the stack asks Finished, past the hold, at a standstill (DO.1.1.1),<br/>or the inspection's backstop at a standstill (DO.1.3.2):<br/>the VCU opens the relay, EBS activates
    Driving --> Emergency: the inspection's backstop, the car moving
    Driving --> Emergency: any fault, the remote stop, the stack silent,<br/>or the stack's abort (its Finished asked for or not)
    Finished --> Emergency: the remote stop<br/>(the stack's abort changes nothing)
    Emergency --> Off: EBS released (deactivation points)
    Finished --> Off: EBS released
    Off --> [*]
```

Two things the flowchart leaves open, and how they're decided here:

- **Finished is only a Finished the VCU accepted.** The stack asks; the VCU accepts in
  Driving, with the relay closed and no fault that pass, at a standstill. If a fault opens the
  circuit while the car happens to be stopped, that's still Emergency.
- **Asked for while rolling, the stack still drives.** Its brakes stop the car, with a floor:
  the VCU sends the DSB at least `HOLD_BRAKE_BAR` (20 bar), the stack's pressure or that,
  whichever is more, so a weak brake can't leave the car creeping. The stack going silent is
  still a fault: a stack that exits right after asking is Emergency (stack silent), not
  Finished. Conservative, and left so. The stack may take its request back; it's read afresh
  every pass (and the floor goes with it).
- **Not in the 3 s hold (DD.3.2.3).** A Finished asked for while the car stands at the line is
  ignored until the hold has passed, so a spurious one can't end the run there.
- **Two thresholds.** The stack latches its Finished below 0.3 m/s on its own estimate; the VCU
  accepts below 0.1 m/s for 0.2 s. Between them the stack's brakes (50 bar) and the floor take
  the car to a stop in well under a second.
- **The VectorNav gone at the end.** The standstill is the VectorNav's speed while it's fresh;
  while it's quiet, every motor's speed (`VCU::motors_stopped`: each heard within 100 ms, each
  under 0.1 m/s at its wheel). Neither fresh: not at a standstill, so no Finished, and the run
  ends by the DSO's remote stop or the scorer's 30 s. A sliding car on locked wheels would read
  stopped on the motors; the EBS brakes it either way.
- **Emergency holds until the EBS is released.** Letting go of the remote stop doesn't
  turn it back into Finished.
- **A standstill is one that lasts, and Finished holds.** The VectorNav's speed is noisy: the
  car counts as stopped after 0.2 s under 0.1 m/s without a break, before the relay opens
  for Finished (DO.1.1.1's "at a standstill"). Once Finished, only the remote stop (or the EBS released) leaves it; the
  speed wandering over the line at a standstill doesn't turn it into Emergency.
- **The stack's abort ends a run, not a finished one.** Its abort with the relay closed (Off
  before Ready, Ready, Driving, its Finished asked for or not) is Emergency like any fault. After Finished the
  relay is already open and the flowchart's Finished conditions still hold (finished, at a
  standstill, not the remote stop), so it stays Finished. With its Finished asked for but not
  yet accepted (rolling), the abort is Emergency.

The DV relay closes once per DSMS cycle, and never while the stack is asking for an abort.
After an Emergency, the run starts over only once the DSMS is off and the EBS released.

## The stack's abort (#539)

The stack decides when a run can't go on: its supervisor (`software/autonomy`
`supervisor.hpp`) has lost the line (3 m off it or 60 deg from it: a spin, off the course),
has been without perception for 20 s unbroken while driving, or the driver has no pose while the VCU lets it drive.
The VCU can't see any of this (it has no track), so the stack asks for Emergency in the
frame it already sends:

```mermaid
sequenceDiagram
    participant Sup as Stack's supervisor
    participant VCU
    participant EBS as EBS / DSB

    Sup->>Sup: the line lost: stopped for good
    Sup->>VCU: dv_drive_command: dv_abort, dv_abort_reason off course,<br/>0 torque, 50 bar (every frame from now on)
    Note over VCU: the next pass: relay open,<br/>vcu_dv_reason stack abort, the stack's reason kept
    VCU->>EBS: shutdown circuit open
    EBS-->>VCU: activated: Emergency (blue flashing, the alert sound)
    VCU->>Sup: vcu_dv_status: emergency, stack abort, off course
    Note over Sup: brakes still asked for: belt and braces
```

- **The frame.** `dv_abort` (bit 41) and `dv_abort_reason` (bits 42-45: 1 off course, 2
  perception lost, 3 stack fault) in `dv_drive_command`, inside its CRC-8 and rolling
  counter. Not a frame of its own: the abort rides on the stream whose silence the VCU
  already treats as a fault, so there's no second timeout to keep, and it's in the same
  frame as the torque and brakes it goes with.
- **Never hidden.** The VCU reads it from any good frame still fresh (`fresh()`, not
  `valid()`), so it's never held back for a run of good frames. A corrupt frame isn't read
  at all, neither as an abort nor as "no abort", and while driving a corrupt frame is already
  a fault (stack silent). A reason without the bit is an abort too.
- **Latched, twice.** The stack keeps sending the abort for as long as it runs. The VCU's
  relay, once open, stays open until the DSMS is off and the EBS released; Emergency holds
  until the EBS is released; and the relay won't close for a new run while the stack is
  still aborting (the stack restarted is a new run).
- **Logged.** `vcu_dv_reason` is stack abort (10) and `vcu_dv_abort_reason` the stack's
  reason, kept with it until the next run's relay closes; the VCU's serial log says
  `Driverless: Emergency, reason 10, the stack's 1`.
- **Before the relay closes.** An abort while staging, before this run's relay has closed,
  keeps it open: the car never reaches Ready. `vcu_dv_abort_held` says so, with the stack's
  reason in `vcu_dv_abort_reason`, and the serial log says `Driverless: the stack's abort
  holds the DV relay open`. The stack only aborts for perception or a missing pose while the
  VCU lets it drive, so this is a stack that aborted in an earlier run and wasn't restarted.
- **Not in inspection.** The inspection mission (DO.1.3: on stands, the stack's sweep) runs no
  supervisor, so the stack never aborts it. It ends with the stack's Finished after its 26 s
  sweep (`InspectionDriver::kDriveS`: 26 s of Driving, which starts at Go plus at most the
  buzzer's 2.15 s, so 26-28.2 s after Go; 26.0 s in the big sim), inside DO.1.3.2's 25-30 s. If
  it hasn't by 29.5 s after Go (`INSPECTION_END_MS`), the VCU ends it: Finished at a
  standstill (on stands the car is still), otherwise Emergency (`inspection overrun`). And the
  VCU's safety reactions: the remote stop and the faults above.

## A run

```mermaid
sequenceDiagram
    participant DSO
    participant RES as Remote stop
    participant VCU
    participant Stack as Autonomy stack
    participant EBS as EBS / DSB

    DSO->>VCU: mission switch, DSMS on
    VCU->>EBS: hold brakes (hold_brakes)
    EBS-->>VCU: startup check passed (armed), pressure held
    VCU->>VCU: close the DV relay (mission locked)
    DSO->>VCU: TS activation button (the ACU precharges)
    Note over VCU: TRACTIVE_SYSTEM_ENERGIZED, Ready (yellow steady)
    Stack->>VCU: dv_drive_command, 100 Hz
    Note over VCU: at least 5 s
    RES->>VCU: Go
    Note over VCU: ENABLED: inverter on, buzzer 2.15 s
    Note over VCU: READY_TO_DRIVE: Driving (yellow flashing)
    Note over VCU: 3 s: the car stands, stack_drives off,<br/>the VCU holds the brakes (DD.3.2.3)
    VCU->>Stack: vcu_dv_status: stack_drives
    Stack->>VCU: torque, steering, brake requests
    Note over Stack: the mission done: it brakes the car to a stop
    Stack->>VCU: dv_mission_finished (every frame from now on)
    Note over VCU: at a standstill (0.2 s under 0.1 m/s, DO.1.1.1):<br/>accepted
    VCU->>VCU: open the DV relay
    EBS-->>VCU: activated
    Note over VCU: Finished (blue steady)
```

## The start sequence

In Driverless Mode (the DSMS on, a driverless mission) the VCU's own state machine has no
RTD button and no brake pedal to wait for:

```mermaid
stateDiagram-v2
    [*] --> TRACTIVE_SYSTEM_DISABLED
    TRACTIVE_SYSTEM_DISABLED --> TRACTIVE_SYSTEM_ENERGIZED: TS active (the TS activation button, DT.1.2.2),<br/>ts_safe(), as in Manual Mode
    TRACTIVE_SYSTEM_ENERGIZED --> TRACTIVE_SYSTEM_ENABLED: Go accepted (DD.3.2.2): the Driverless System<br/>says ready_to_drive. The RTD button is ignored
    TRACTIVE_SYSTEM_ENABLED --> READY_TO_DRIVE: the buzzer's 2.15 s, still safe
    TRACTIVE_SYSTEM_ENABLED --> TRACTIVE_SYSTEM_ENERGIZED: Driverless Mode and no Go held,<br/>or Go took it there and the DSMS went off / the mission left Driverless
    READY_TO_DRIVE --> TRACTIVE_SYSTEM_ENERGIZED: the same, and when the run ends (Emergency, Finished),<br/>e.g. the DSMS switched on after the RTD button
    READY_TO_DRIVE --> TRACTIVE_SYSTEM_DISABLED: the TS lost (drop_out); Driving ends with the TS lost reason,<br/>and a new Go is needed
    READY_TO_DRIVE --> [*]: the stack drives (Driving, DT.2.2.2)
```

- **TS active** is the TS activation button's, as in the driver's car: the ACU precharges,
  and the VCU follows (DT.1.2.2). The VCU never asks for precharge, so there's nothing for
  it to request in Driverless Mode. The button does nothing with the DSMS off (DT.1.2.3);
  that's the ACU's side.
- **Ready** (DD.3.1.5's 1 min is the DSO's to meet) needs the TS active, with the DSB
  holding the brakes. The VCU stays in `TRACTIVE_SYSTEM_ENERGIZED`: not ready to drive.
- **Go**, 5 s or more into Ready, is the only way to ready to drive (DD.3.2.2). It's what
  the RTD button does in the driver's car, and the brakes were already checked for Ready,
  so `MINIMUM_BRAKE_FOR_RTD` doesn't apply.
- **Driving**, and the steering, wait until the VCU is in `READY_TO_DRIVE`, buzzer done
  (DT.2.2.2). Go with the TS lost before that is forgotten: it has to be given again.
- **The first 3 s of Driving the car stands** (DD.3.2.3). The VCU enforces it: for
  `DRIVING_HOLD_MS` after Driving begins, `stack_drives` stays off, so the stack's torque,
  steering and brake request are not used, the VCU holds the DSB's pressure and the stack
  (which drives only on `stack_drives`) plans nothing to move. The relay stays closed and the
  stack-alive check runs as in the rest of Driving. The inspection is exempt: it turns the
  wheels on stands, the car doesn't move. DD.3.2.4 (a run not started within 30 s of Go is a
  DNF) is the scorer's (`dv_score`): the VCU doesn't end a run that is slow to start.
- **No manual step (DT.1.1.4).** With the DSMS on nobody is in the car, and the DSO only
  presses the TS activation button, and Go on the remote stop. Nothing in the VCU's start
  reads the brake pedal, the throttle or the RTD button (`try_ts_enabled`, above), and
  `[DT.1.1.4]` in `test/test_driverless/test_vcu.cpp` runs a start with those untouched. The
  big sim's plant used to send the VCU a held brake pedal until ready to drive, as a driver
  would; in a driverless run it now sends none.
- **Switching to Driverless Mode while in ready to drive** (the driver's RTD button first):
  the VCU goes back to `TRACTIVE_SYSTEM_ENERGIZED` the same pass, inverter off, no torque,
  and needs Go like any run. The supplement has no rule on this; it's our reading of
  DD.3.2.2 and DT.2.2.2.
- **Leaving Driverless Mode:** the DSMS off with the relay closed is an Emergency (above).
  Go is only held while Ready or Driving, so a Go given before is forgotten once the run
  is over or the TS is lost; the DSMS back on can't start a drive from it. In Manual Mode
  (the DSMS off), the brake and RTD button apply again.
- Manual Mode (the DSMS off, or the manual mission) is unchanged: the brake and the RTD
  button.

## Faults

Each fault opens the relay. The first cause is kept and sent as `vcu_dv_reason` until the
next run's relay closes.

| Reason | When |
|---|---|
| remote stop | the remote stop opened the circuit |
| stack silent | while driving, `dv_drive_command` stale (over its `stale_after`, 50 ms), or a bad frame (CRC, counter, reserved bits) |
| DSB fault | the DSB's monitoring fails (DT.3.1.3) |
| steering fault | the steering actuator reports a fault while driving |
| DSMS off | the DSMS switched off with the relay closed |
| mission changed | the mission switch moved with the relay closed |
| brake released | the brakes let go before driving |
| TS lost | while driving, the VCU left ready to drive (the TS dropped out); the Go that took it there is spent, and the stack's steering is off |
| EBS triggered | the EBS activated without the VCU opening the relay (power loss, the TS's own shutdown) |
| stack abort | the stack ended the run (`dv_abort`) with the relay closed; its reason in `vcu_dv_abort_reason` (above) |
| inspection overrun | the inspection still Driving 29.5 s after Go, the car not at a standstill (DO.1.3.2) |

In Emergency, the status lights flash blue at 2 Hz, and the alert sound plays at 2 Hz,
50% duty, for 9 s (DT.1.4.2: 1-5 Hz, 8-10 s).

The stack-alive check is the command frame and nothing else: the VCU doesn't know the stack's
transport. The frame comes over the Orin's on-board link first and the DAQ bus as its backup
(#582, [onboard-link.md](onboard-link.md)): one source at a time, a switch only once the one in
use has been quiet for 15 ms, inside the 50 ms timeout, so a failover is no gap in the stream.
Both paths dead is a silent stack, as it always was. The stack's own supervisor (`software/autonomy` `supervisor.hpp`, over Zenoh
liveliness: sim/AUTONOMY.md "Supervision") lowers what the driver asks for when its
perception goes away, and ends the run (`dv_abort`) when it can't go on. `dv_drive_command`
goes out at 100 Hz, counter and CRC intact, in every mode: the supervisor never stands in
for this check.

## The torque request

In Driving, the stack's torque takes the pedal's place, and everything after it is the
same: the brake rule, traction control, the Pi's ceiling, then the drivetrain's power and
torque limits. With the DSMS on, the pedal never makes torque, because there's no driver
in Driverless Mode.

```mermaid
flowchart TD
    rtd{VCU ready to drive?} -- no --> zero[0]
    rtd -- yes --> drives{"stack_drives?<br/>(Driving for 3 s, the relay closed)"}
    drives -- yes --> stack["dv_drive_command's torque,<br/>held to 0 .. max_request()"]
    drives -- no --> dsms{DSMS on?}
    dsms -- yes --> zero
    dsms -- no --> pedal[the pedal's request]
    stack --> req[the request]
    pedal --> req
    zero --> req
    req --> brake{"brake pressed?<br/>(regen travel)"}
    brake -- yes --> regen[no drive torque; regen]
    brake -- no --> tc[traction control] --> pi["the Pi's ceiling"] --> dt["the drivetrain's limits<br/>(power, torque, motors)"]
```

The Driverless System steps before the torque is worked out. A stack that's gone quiet, or
a Finished accepted, gives no torque from that same pass.

## On CAN, and the Orin's link

The stack's messages are CAN frames (`protocols/can/spec/messages.yaml`), carried over the Orin's
on-board UART first and mirrored on the DAQ bus, the backup; the VCU's replies the same way
([onboard-link.md](onboard-link.md), #582). The actuators' command is on the inverter bus:

```mermaid
flowchart LR
    stack[Autonomy stack] -- "dv_drive_command 0x12, 100 Hz<br/>torque, steer angle, brake pressure,<br/>Finished asked for, abort + its reason;<br/>counter + CRC<br/>(the Orin's UART first, DAQ CAN the backup)" --> vcu[VCU]
    vcu -- "vcu_dv_status 0xCF, 100 Hz<br/>status, mission, reason, the stack's abort reason,<br/>relay, stack_drives, EBS, DSMS, remote stop<br/>(+ vcu_command_links 0xD1: each stream's source)" --> stack
    vcu -- "vcu_dv_actuators 0xD0, 100 Hz, inverter bus<br/>steering enable + target, brake target;<br/>counter + CRC" --> act[Steering actuator, DSB]
    hw[DSMS, mission switch, EBS, DSB,<br/>remote stop, steering] -. "not on CAN yet:<br/>VCU::dv_hardware" .-> vcu
```

`vcu_dv_actuators` sends:
- **Steering:** enabled, and the stack's angle (held to ±30°), only while the stack
  drives.
- **Brakes:** the stack's pressure while it drives; once it has asked for Finished, at least
  20 bar (the floor) until accepted; 20 bar while the VCU holds the brakes (Ready, the 3 s
  hold); otherwise nothing.

Both numbers are stand-ins until the actuators are designed.

### In the big sim

The hardware isn't designed, so the big sim's stub actuators play it. They talk to the
VCU's SIL over two sim-only frames on `vcan_sim` (`lib/vcu_sim/sim_inputs.hpp`), next to
the pedals' frame:

```mermaid
flowchart LR
    plant["the plant's stubs<br/>(steering, DSB, EBS, remote stop,<br/>DSMS and mission switch)"] -- "SIM_DV_INPUTS 0x702<br/>vcan_sim" --> sil["vcu-sil<br/>→ VCU::dv_hardware"]
    sil -- "SIM_VCU_OUTPUTS 0x710<br/>the DV relay, the lights, the sound" --> plant
    sil -- "vcu_dv_actuators 0xD0<br/>vcan_inv" --> plant
    plant -- "VectorNav<br/>vcan_daq" --> stack["ksu_autonomy_driver<br/>(software/autonomy)"]
    stack -- "dv_drive_command 0x12<br/>vcan_daq" --> sil
    sil -- "vcu_dv_status 0xCF<br/>vcan_daq" --> stack
```

The stack's first driver, `ksu_autonomy_driver`, is autodrive's path follower on the
plan's line. It reads where the car is from the VectorNav, which the plant sends exactly:
perfect knowledge, as step 2 has it. It drives while `vcu_dv_status` says it may. After its
lap it brakes the car to a stop and sets `dv_mission_finished`, and the VCU, at a standstill,
opens the relay: Finished.

If `SIM_DV_INPUTS` goes unheard for 500 ms, everything reads off: the DSMS off and the EBS
unavailable. With the relay closed, that's an Emergency.

## Not done yet

- **Mode switches with the TS active.** The supplement has no rule on them (checked); the
  start sequence's handling is our reading of DD.3.2.2 and DT.2.2.2.
- **The hardware's own signals.** The DSMS, the mission switch, the EBS, the DSB, the
  remote stop and the steering arrive through `VCU::dv_hardware`. In the big sim, the
  plant's stubs set it over `SIM_DV_INPUTS`. On the car, it'll be the board's pins and
  the actuators' CAN, once they're designed.
