# The Driverless System

The VCU's half of a driverless run, to the FSAE Driverless Supplement 2026: the
Driverless System Status, the Driverless System relay in the shutdown circuit, when the
autonomy stack may drive, and how a mission finishes. The plan it belongs to is
[sim/AUTONOMY.md](../../../sim/AUTONOMY.md). The code is `include/driverless.hpp` (the
state machine, no hardware) and its use in `VCU::tick()`. Tests:
`test/test_driverless`, each citing the rule it checks.

The VCU stays in charge: the stack asks, the VCU decides. The only way the VCU stops the
car is to open the DV relay. That opens the shutdown circuit, and the EBS (hardware)
brakes. So every fault ends the same way: relay open, EBS activated, Emergency.

## The status

DO.1.1.1's flowchart, as `DriverlessSystem::step()` answers it every pass:

```mermaid
flowchart TD
    start([each pass]) --> ebs{EBS activated?<br/>opened after the startup check}
    ebs -- yes --> fin{"mission finished (the VCU ended it),<br/>at a standstill,<br/>not opened by the remote stop,<br/>no Emergency since"}
    fin -- yes --> F[Finished]
    fin -- no --> E[Emergency]
    ebs -- no --> rtd{ready to drive?<br/>Go after 5 s in Ready}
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
    Ready --> Driving: Go, after 5 s in Ready,<br/>the stack alive (DD.3.2.2)
    Ready --> Emergency: any fault opens the relay
    Driving --> Finished: the mission done at a standstill,<br/>the VCU opens the relay, EBS activates
    Driving --> Emergency: any fault, or the remote stop
    Finished --> Emergency: the remote stop
    Emergency --> Off: EBS released (deactivation points)
    Finished --> Off: EBS released
    Off --> [*]
```

Two things the flowchart leaves open, and how they're decided here:

- **Finished is only a mission the VCU ended.** If a fault opens the circuit while the car
  happens to be stopped, that's still Emergency.
- **Emergency holds until the EBS is released.** Letting go of the remote stop doesn't
  turn it back into Finished.

The DV relay closes once per DSMS cycle. After an Emergency, the run starts over only once
the DSMS is off and the EBS released.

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
    DSO->>VCU: TS on
    Note over VCU: Ready (yellow steady)
    Stack->>VCU: dv_drive_command, 100 Hz
    Note over VCU: at least 5 s
    RES->>VCU: Go
    Note over VCU: Driving (yellow flashing)
    VCU->>Stack: vcu_dv_status: stack_drives
    Stack->>VCU: torque, steering, brake requests
    Stack->>VCU: mission finished
    VCU->>EBS: hold brakes
    Note over VCU: at a standstill
    VCU->>VCU: open the DV relay
    EBS-->>VCU: activated
    Note over VCU: Finished (blue steady)
```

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
| EBS triggered | the EBS activated without the VCU opening the relay (power loss, the TS's own shutdown) |

In Emergency, the status lights flash blue at 2 Hz, and the alert sound plays at 2 Hz,
50% duty, for 9 s (DT.1.4.2: 1-5 Hz, 8-10 s).

## On CAN

Both messages are on the DAQ bus (`protocols/can/spec/messages.yaml`):

```mermaid
flowchart LR
    stack[Autonomy stack] -- "dv_drive_command 0x12, 100 Hz<br/>torque, steer angle, brake pressure,<br/>mission finished; counter + CRC" --> vcu[VCU]
    vcu -- "vcu_dv_status 0xCF, 100 Hz<br/>status, mission, reason, relay,<br/>stack_drives, EBS, DSMS, remote stop" --> stack
    hw[DSMS, mission switch, EBS, DSB,<br/>remote stop, steering] -. "not on CAN yet:<br/>VCU::dv_hardware" .-> vcu
```

## Not done yet

- **Using the stack's requests.** In Driving, `dv_drive_command`'s torque, steering and brake
  requests aren't used yet. The torque should replace the pedal within the VCU's limits;
  steering and the DSB come with their actuators.
- **The DV start sequence.** For now the TS goes active the manual way, with the RTD button.
- **The hardware's own signals.** The DSMS, the mission switch, the EBS, the DSB, the
  remote stop and the steering arrive through `VCU::dv_hardware`. The sim's stub
  actuators (sim/AUTONOMY.md) will set them first, then the board's pins and CAN.
