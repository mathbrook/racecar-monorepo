# Regen

The hub motor cars regenerate under the brake pedal, as kmslap's
`RegenPolicy` and hub torque controller do (python-data-analysis
`kmslap/driving/policies.py`, `kmslap/vcu/torque_control.py`). rwd_emrax
regenerates too, at the rear only and on top of its hydraulics, which its
pedal box works from the start of the travel ("rwd_emrax", below).

- `vehicle::THIS.regen_brake_travel` (`include/vehicle.hpp`): which cars
  regenerate, and over how much brake travel.
- `Pedals::regen_fraction`, `Pedals::hydraulic_travel`
  (`include/pedal_handeler.hpp`): the brake pedal's two parts.
- `VCU::tick` (`src/vcu_tick.cpp`): the request, and the speed rule.
- `Drivetrain::command`, `Drivetrain::limit_regen` (`src/drivetrain.cpp`):
  the split and the pack's limits.
- `test/4wd_dti/test_regen/`: a test for each of the rules and limits.

## The brake pedal

T.3.2.4: the first 90% of the brake pedal's travel may regenerate
without the hydraulics, and the rest must work the hydraulics (with regen
staying on). On the hub cars `regen_brake_travel` is 0.9, kmslap's:
- **0.03 to 0.9 of the travel:** regen, rising from none to the most. The
  first 0.03 is a deadband for sensor noise.
- **0.9 to 1:** the hydraulics, regen staying at the most.

The rules that mean "the mechanical brakes" use the hydraulic part only
(`hydraulic_travel`, 0..1 over the last 10%):
- EV.4.7.1's brake + throttle cut, which latches until the throttle's under
  5%. Braking in the regen travel with the throttle on doesn't latch it;
- EV.10.6.2: ready to drive needs the hydraulics engaged.

**The brake overrides the throttle:** with the pedal anywhere past the
deadband, there's no drive torque.

The BSE is a rotary pot on the brake pedal, like the APPS: it measures
travel, as kmslap's logs' `vcu_bse_travel` does. **Assumed:** the hub
car's pedal box has that free travel before the master cylinders.

## How much, and where

- **The request:** the regen fraction of every regen-capable motor's most
  at its speed (its torque curve), as wheel torque, negative.
- **EV.3.3.3:** none at 5 km/h or less, fading in to full at 8 km/h
  (kmslap's `regen_min_speed`, `regen_fade_speed`). The speed is
  VectorNav's: without it, no regen.
- **The split:** the same load split as driving. Braking moves load to the
  front, so the front axle takes more.
- **Traction control and the Pi's ceiling** only ever limit drive torque;
  regen bypasses them.

## The pack's limits

On the total, every motor alike:
- **The BMS's charge current limit** (`Pack_CCL`, in its charger message
  0x1806E5F4): the power into the pack (motor power × 0.90) at most CCL ×
  pack voltage. Not heard for 1 s: no regen at all.
- **EV.3.3.2, 600 V:** regen fades out as the highest inverter DC voltage
  goes from 585 to 595 V, or stops at the BMS's maximum pack voltage if
  that's lower.
- **Each DTI's own limit:** its DC brake current (0x0B) is its share of the
  CCL, as its DC current limit is of the discharge limit
  (docs/vehicles.md), and its AC brake current (0x09) is its motor's peak.

## Each wheel's slip

kmslap's `RegenPolicy.slip_scale`, per wheel: a wheel turning slower than
the car (its motor speed against VectorNav's) keeps all its regen up to 8%
slip, none from 14%, and is filtered at 20 ms. It's the "regen only behind
slip control" kmslap asks of rear-only regen, for all four. It brings a
locking wheel back, not an ABS: the hydraulics have none.

## rwd_emrax (#580)

The EMRAX regenerates through the Cascadia: a negative torque command
(0x0C0) with the direction bit as for driving, the inverter enabled, and the
Cascadia's own charge current limit (0x202's `BMS_Max_Charge_Current`) the
BMS's CCL, at most the old `INVERTER_CHARGE_LIMIT` (60 A).

**What the car did before.** This doc used to say the Cascadia had never
been set up for regen. The record says otherwise, if not as a feature:
- `analysis/cardata/dyno/ks6e_2023-04-26_inverter.csv` (the KS6e on the
  dyno, Cascadia and EMRAX): at t = 168.5-173.8 s the command drops from
  161 N m to 0 at 5925 rpm, and for 5 s the torque feedback reads -58 to
  -60 N m falling to -7, Iq -117 A, the BMS's Pack_Current -101.8 A then
  -78, -58, -28, -12, while the pack voltage rises from 235 to 285 V (over
  its ~269 V at rest): the pack charging, the EMRAX braking, at a zero
  command. The same at 22-31 s (4000-4400 rpm, -9 to -20 N m, DC bus down
  to -9.7 A). Regen on lift, from the inverter, not from the VCU.
- The legacy VCU (`firmware/vcu/legacy_KS8`, `src/inverter.cpp`
  `set_current_limits`, `include/parameters.hpp`) sent the Cascadia 0x202
  with a 60 A charge limit (`INVERTER_CHARGE_LIMIT`), only meaningful for
  regen, and never clamped its torque command at 0. Its pedal map itself
  only asked for 0 or more.
- Not seen on track: the 2024 logs (`analysis/cardata/aero/`, KS7)
  and KS5e's (`analysis/cardata/ks5e/`) never command or feed back under
  -3 N m, nor the DC bus under -5 A while turning.
- kmslap has modelled the EMRAX's rear-only regen since 09e9de4 (the
  efficiency map, `RegenPolicy.brake_fraction` capped by
  `max_rear_brake_share`). No commit in the firmware's history (all
  branches, `git log --all -i -G regen -- firmware`) ever commanded it.

So the hardware does it; nothing has asked for it deliberately until now.
Its EEPROM's regen torque limit and the 0x202 handling are still to check
on the bench (below).

**Only rwd_emrax.** `vehicle::THIS.rear_axle_regen`: the awd_emrax_* cars'
EMRAX still never regenerates (their hubs do). Giving it regen there is an
option: the same rear-only rule, against the front hubs' regen too.

**The balance: the rear never past its ideal share.** Regen at the rear
alone, on top of the hydraulics' 35 % rear bias, moves the braking
rearward; a rear that brakes more than its share of the load locks first
and spins the car. Both axles reach their grip together when the rear's
share of the braking is the ideal at that deceleration, the rear's load:

    ideal_rear(a) = (1 - w_f) - (h / L) a / g

(`car_model::ideal_rear_share`, no aero: its downforce is gone at low speed,
the worst case). On rwd_emrax w_f = 0.5 (`FRONT_WEIGHT`, from
`CG_TO_FRONT_M` / `WHEELBASE_M`), h / L = 0.2751 / 1.615 = 0.170. The rear's
share of all the braking, hydraulics F (front) and R (rear) and regen X,
is held at least `REGEN_REAR_SHARE_MARGIN` (0.05) under it:

    (R + X) / (F + R + X) <= s = ideal_rear(a) - 0.05
    X <= (s (F + R) - R) / (1 - s)        (Drivetrain::rear_regen_room)

with a the deceleration VectorNav measures (`vn_accel`). The hydraulics
alone put 1 - b = 0.35 on the rear, so regen fades as braking gets harder
and is none from **0.587 g** ((0.5 - 0.05 - 0.35) / 0.170), the point
where the hydraulic bias alone is at the margin; past it regen never adds
rear braking at all. With F and R at the bias:

| deceleration | s | regen's most, of the hydraulics |
|---|--:|--:|
| 0 | 0.450 | 18 % |
| 0.2 g | 0.416 | 11 % |
| 0.45 g | 0.373 | 4 % |
| 0.587 g and over | 0.350 | 0 |

The rule doesn't depend on grip: in the wet the car decelerates less for
the same pedal, so the measured a is lower and the margin to the rear's
grip the same 0.05 of the braking. The hub cars' rule (the rear's regen no
more than the bias's share of the front's) is consistent with it: it never
moves the share past the hydraulics' own at any a, so regen there never
makes the balance worse than the hydraulics alone; where those are past
the ideal (hard stops), that's the hydraulic bias's to fix, not regen's.

**The pedal: regen on top of the hydraulics.** No regen travel
(`regen_brake_travel` 0): the pedal works the hydraulics from the start, so
regen can't come before them (T.3.2.4 allows regen-only travel; it doesn't
require it). Regen adds to them at the rear, the balance's whole room,
sized on the measured line pressures. The old car's lift regen isn't kept:
a braking torque the driver didn't ask for with the brake.

```mermaid
flowchart LR
    P["brake pedal"] --> PS["AN1 line pressures<br/>0x384 front, 0x385 rear (kPa)"]
    P --> BSE["BSE travel"]
    PS --> H["hydraulics F = 0.65 x p_f, R = 0.35 x p_r<br/>x 1500 N m / 10000 kPa"]
    VN["VectorNav a_x, speed"] --> S["s = ideal_rear(a) - 0.05"]
    H --> X["regen X = (s (F + R) - R) / (1 - s)"]
    S --> X
    G["gates: p_f over 300 kPa, BSE past 0.03,<br/>both APPS under 5 %, no APPS/BSE fault,<br/>EV.4.7.1 not latched"] --> X
    X --> F2["x EV.3.3.3 fade 5-8 km/h, forward only,<br/>EMRAX curve, 240 N m"]
    F2 --> L["limit_regen: min(CCL, 60 A) x V at 0.90,<br/>585-595 V fade, rear slip"]
    L --> Bal["balance_regen: X at most the room again"]
    Bal --> C["Cascadia 0x0C0: negative torque<br/>0x202: charge limit min(CCL, 60 A)"]
```

- **Sized on the measured pressures.** rwd_emrax has the AN1's front and
  rear line pressure sensors (0x384, 0x385, kPa, on the DAQ bus); the VCU
  reads them, and each axle's hydraulic torque is its pressure over
  `FULL_BRAKE_KPA` (10 MPa, the stack's 100 bar) times its share of
  `MAX_BRAKE_TORQUE_NM` (1500, kmslap's estimate) at the bias. Both
  constants live in `car_model.hpp` only. Both frames heard within 100 ms,
  the front over 300 kPa (`REGEN_MIN_BRAKE_KPA`) and the BSE past its 0.03
  deadband: the two sensors have to agree it's a real press, so neither a
  drifting BSE nor a stuck pressure reading regenerates alone.
- **The throttle as it always was.** No brake override on rwd_emrax (the
  hub cars' is unchanged): regen only with both APPS under 5 %
  (`Pedals::PEDAL_RELEASED_TRAVEL`), none with an APPS, BSE or EV.4.7.1
  fault latched (EV.4.7.2: no power to the motor either way).
- **Forward only, every car.** Regen only on a motor turning forward over
  50 rpm (`REGEN_MIN_FORWARD_RPM`), in `limit_regen` and again in
  `Inverter::command_torque`: on a car rolling or sliding backwards a
  negative torque would drive it. VectorNav's speed is a magnitude and the
  VCU has no heading, so the motors' sign is the check (forward is
  positive: the KS5e and KS6e logs, and the plant).
- **The same limits as the hub cars'** (`limit_regen`): EV.3.3.3's 5-8 km/h
  fade on VectorNav's speed, the BMS's CCL (none if not heard for 1 s) and
  no more than the Cascadia's own 60 A (so `vcu_motor_torque_commands`
  says what it can deliver), the 585-595 V fade (EV.3.3.2), and the rear
  wheels' slip.
- **Driverless:** the stack asks the EMRAX for (s - (1 - b)) / b of the
  brake B, s at the deceleration B gives (B / (m r)), so with the
  hydraulics on the rest the rear's share is s; half in each of
  `dv_regen_command`'s rear slots (the VCU adds them;
  `vcu_motor_torque_commands` reports it halved, on every car). Each slot
  is 12 bits to 40.95 N m, 81.9 N m at the EMRAX: more than the rule ever
  allows. The VCU bounds it the same way, on the stack's pressure as the
  hydraulics and VectorNav's deceleration.
- Tests: `test/test_regen_rwd` (where regen reaches 0; light, medium and
  hard braking, the share each time; the AN1 quiet, under 300 kPa, the BSE
  in its deadband; the throttle at 10 %, EV.4.7.1 latched; backwards; the
  speed fade; the CCL, 60 A, 590 and 596 V; slip; leaving RTD) and
  `test_driverless` ("rwd_emrax in Driving": the cut, 0.7 g, backwards).


## Driverless (#557)

In Driverless Mode there's no pedal: the stack brakes. Its braking is regen first, the
hydraulics the rest. In line with #543 ("the stack decides, the VCU executes") the stack
asks each hub motor for its regen; the VCU only bounds it.

```mermaid
sequenceDiagram
    participant S as the stack (ksu_autonomy_driver, regen_blend.hpp)
    participant V as VCU (command_regen)
    participant M as DTIs, hub motors
    participant B as BMS
    B->>V: 0x1806E5F4 CCL, max pack V (every 800 ms)
    loop every 10 ms while the stack drives
        S->>S: brake asked for B = bar / 100 x max_brake_torque<br/>each axle its hydraulic bias's share, each wheel half
        S->>V: dv_regen_command (0x13): each motor's regen, N m at its shaft
        V->>V: x speed fade (5-8 km/h), each motor's curve and regen limit,<br/>CCL x pack V at 0.90, fade to 595 V,<br/>each wheel's slip, rear <= bias's share of the front
        V->>M: negative AC current
        V->>S: vcu_motor_torque_commands (0xCE): what each motor got
        S->>V: dv_drive_command: brake pressure for B less that regen
    end
    Note over S,V: stack silent, abort, remote stop, Emergency, Finished:<br/>no regen; the EBS and DSB are hydraulic
```

- **Why the stack splits, not the VCU:** the braking is the stack's decision, as its
  torque, steering and brakes are (#543). The split is the brakes' own: each axle the
  hydraulics' share (`brake_bias_front`, 0.728 on the next-gen car), so the total stays where
  the hydraulics would have put it, whatever regen gives. The stack also knows what it
  asked the hydraulics for, so it alone can make up what regen doesn't give. Per motor, as
  `pi_motor_torque_command` (0x011) already carries the Pi's per-motor torques, so torque
  vectoring could later shape regen too.
- **Why its own message, not 0x011 or dv_drive_command:** 0x011 is the Pi controller's,
  gated by its engage bit and held to the driver's request; the stack and the controller
  are different programs (on the car, different computers), and two senders on one ID
  would fight. dv_drive_command has 6 free bits, not 48. `dv_regen_command` (0x13, the
  stack's, 100 Hz, counter and CRC, 50 ms stale) is the same frame layout as 0x011's four
  12-bit torques, unsigned: regen only. A new message, so gen_tool numbers its fields 1-6;
  no old field moves.
- **The VCU's bounds** (`Drivetrain::command_regen`), in order:
  - only in Driving while the stack drives and the frame is valid (counter, CRC, fresh);
    stale or bad, no regen and not a fault: the stack's brakes go all hydraulic;
  - EV.3.3.3's speed fade, as the pedal's;
  - each motor its regen limit and torque curve at its speed (`regen_wheel_cap`; rwd_emrax's
    EMRAX too since #580, its two rear slots added);
  - the BMS's charge current limit and maximum pack voltage, and EV.3.3.2's fade from 585
    to 595 V (`limit_regen`, the pedal's); and each wheel's slip;
  - **the balance:** the rear's regen at most `(1 - b) / b` of the front's, `b` the
    hydraulic bias (`vehicle::THIS.brake_bias_front`). Rear-heavy braking spins the car
    (DT.3.2.5 d wants it stable even in the EBS's stop); front-heavier only understeers. If
    a front wheel slips and loses its regen, the rear's comes down with it. A car with no front
    regen (rwd_emrax) is held against its hydraulics instead ("rwd_emrax", above).
  - Its braking overrides its torque, as the pedal's: any regen asked for, no drive.
- **What the stack does with it** (`software/autonomy` `regen_blend.hpp`): the hydraulics get
  the brake pressure for what the VCU's last `vcu_motor_torque_commands` didn't give (one
  10 ms frame late). A report older than 30 ms: no regen asked for either (0 on 0x13), so
  the hydraulics and a VCU still giving the last ask never both brake in full. The report's
  lag at a brake's onset: the ask rises from what the VCU last gave by a quarter of its
  target a frame (`kRegenRamp`, full in 40 ms) and the hydraulics leave out only what it
  gave, so the two overlap by one step at most. Leaving READY_TO_DRIVE the VCU forgets its
  last command (`Drivetrain::clear_commands`): the report says none. Regen is asked for only
  while the stack drives, never once it aborts or holds the car for Finished.
- **Never the safety brake:** DT.3.1: "the Tractive System is not a Brake System". The EBS
  (DT.3.2, passive, mechanical), the remote stop, the stack's abort and a silent stack all
  open the relay: the stack no longer drives that pass, so the VCU commands no regen, and the
  hydraulics stop the car. Tests: `test/4wd_dti/test_dv_regen` (the split taken as asked,
  each motor's limit, the balance, the speed fade, the BMS's limit, high SOC, the frame
  quiet, Emergency while regenerating, the hold) and `test_driverless` (rwd_emrax's rear axle).

## What the replay shows

`tools/replay/replay.py` reports regen against kmslap's
(`docs/vehicles.md`, "Checked against kmslap").
- **At 100% charge,** kmslap's pack is 604.8 V (144 cells at 4.2 V). That's
  over EV.3.3.2 before any regen, and kmslap's regen takes it to 616 V. The
  VCU gives none there, correctly: the car can't be charged that full and
  regenerate legally.
- **At 80% charge** (569 V at rest, 587 V at most regenerating) the VCU
  regenerates where kmslap does: −24.7 N·m of total motor torque on
  average to kmslap's −18.8, with more on the front (57 % to 54 %). The
  VCU takes back more, since kmslap's QP holds wheels back near their
  grip limit. Details in docs/vehicles.md.

## To settle before the car

- The pedal box's free travel (above).
- Decided: the BMS sends its charger message (0x1806E5F4) all the time,
  driving too. Without it there's no regen, so it's worth seeing on the
  bus at the first power-up.
- Decided: the DTI's 0x0B is in A (its manual's table says %, its example
  A).
- Decided: the pack is charged lower than 4.2 V a cell, to leave room
  under 600 V to regenerate.
- Calibrating the deadband, and the 0.90 regen efficiency.
- The regen torque's sign at the DTI (negative AC current while moving
  forward), on the bench at low speed.
- rwd_emrax: the Cascadia's EEPROM regen torque limit and regen fade
  speed (read them; the KS6e dyno run shows it generating at a zero
  command, so lift regen may be configured there and would add to ours),
  that it honours 0x202's charge limit, the AN1 pressure sensors' kPa scale, and 1500 N m at 10 MPa (the torque each axle's pressure gives).
