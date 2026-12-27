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

**The pedal: regen on top of the hydraulics.** No regen travel
(`regen_brake_travel` 0): the pedal works the hydraulics from the start, so
regen can't come before them (T.3.2.4 allows regen-only travel; it doesn't
require it). Regen adds to them at the rear, in proportion to the pedal
past the deadband, as kmslap's `RegenPolicy.brake_fraction` blending does,
at the most the rear-only balance allows. The old car's lift regen
isn't kept: a braking torque the driver didn't ask for with the brake.

```mermaid
flowchart LR
    P["brake pedal travel t (BSE)"] --> H["hydraulics H = t x 1500 N m<br/>bias b = 0.65 front"]
    P -->|"t past 0.03"| R["regen asked R = k x H<br/>k = (s - (1 - b)) / (1 - s) = 0.44"]
    R --> F["x EV.3.3.3 fade 5-8 km/h<br/>EMRAX curve, 240 N m"]
    F --> L["limit_regen: CCL x V at 0.90,<br/>585-595 V fade, rear slip"]
    L --> Bal["balance_regen: R at most k x H<br/>rear share of H + R at most s = 0.55"]
    Bal --> C["Cascadia 0x0C0: negative torque<br/>0x202: charge limit = CCL, at most 60 A"]
    H --> W[wheels]
    C --> W
```

- **The balance** (`Drivetrain::balance_regen`, rear-only branch): the
  hydraulics H put (1 - b) H on the rear; regen R adds to the rear alone.
  The rear's share of all the braking, ((1 - b) H + R) / (H + R), at most
  s = `vehicle::THIS.max_rear_brake_share` (0.55, kmslap's), so
  R <= (s - (1 - b)) / (1 - s) x H = 0.44 H. With no hydraulics there's no
  regen. H is the BSE's travel x `car_model::MAX_BRAKE_TORQUE_NM` (1500,
  kmslap's estimate) on the pedal; in Driverless Mode the stack's pressure.
  **Assumed:** pressure follows travel linearly; the pressure sensors would
  measure it.
- **The same limits as the hub cars'** (`limit_regen`): EV.3.3.3's 5-8 km/h
  fade on VectorNav's speed, the BMS's CCL (none if not heard for 1 s), the
  585-595 V fade (EV.3.3.2), and the rear wheels' slip (the EMRAX's speed
  through the chain against VectorNav's).
- **The brake overrides the throttle** past the deadband, as on the hub
  cars. EV.4.7.1 and RTD's EV.10.6.2 still read the whole travel (all of it
  is hydraulic).
- **Driverless:** the stack asks the EMRAX for k' = (s - (1 - b)) / b of
  the brake (0.31: with the hydraulics on the rest the rear's share is s),
  half in each of `dv_regen_command`'s rear slots (the VCU adds them;
  `vcu_motor_torque_commands` reports it halved the same way, now on every
  car). Each slot is 12 bits to 40.95 N m, so 81.9 N m at the EMRAX at
  most: a 1.4 g stop asks about 67. The VCU's balance uses the stack's
  dv_brake_pressure as H: with H = B - R that is R <= k' B, the stack's own
  ask, so it binds only when something's off.
- Tests: `test/test_regen_rwd` (the blend, the balance for every travel, the
  balance alone, the speed fade, the BMS, the CCL on 0x202, 590 and 596 V,
  slip, leaving RTD) and `test_driverless` ("rwd_emrax in Driving").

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
  that it honours 0x202's charge limit, and pressure against BSE travel.
