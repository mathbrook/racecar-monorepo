# Connector FMEA: every pin that leaves the board

Started 2026-12-27 (user: "think of failure modes for all the inputs to the board, do an FMEA,
then provision protections for likely ones; assume someone will overvolt the whole board with
60 V, the max of a bench PSU").

Scope: every pin in DESIGN.md [Interfaces](../DESIGN.md#interfaces) plus the step-4 additions
(J1218 debug USB-C with PD bench power, the PoE telemetry port, J1213). On-board nets are out of
scope.

## Threats (what we design for)

| ID | Threat | Where it comes from | Likelihood |
|---|---|---|---|
| T1 | **60 V sustained on `LV_IN`**, bench supply, current limit anywhere from 0.1 A to 10 A+ | bench supply set wrong (user requirement) | likely (bench) |
| T2 | **Reverse polarity on `LV_IN` / `ACT_IN`, down to -60 V** | swapped bench leads, mis-crimped harness | likely (bench, first harness) |
| T3 | **Any connector pin shorted to GLV (32 V), or to 60 V on the bench** | chafed harness, mis-pinned contact, slipped probe, swapped connectors (T10) | likely for harness-facing pins |
| T4 | Any pin shorted to GND | chafed harness, crushed wire | likely |
| T5 | Open wire; open ground (`LV_GND` lost while signal returns still connect) | broken crimp, unplugged connector | likely |
| T6 | ESD, IEC 61000-4-2 ±8 kV contact on any pin | handling, plugging | certain |
| T7 | Inductive kickback from harness loads (solenoids, relay coils, buzzers) | normal switching, wire break under load | certain |
| T8 | Water at the connector (FSAE rain test) | rain test, washing | likely |
| T9 | Hot-plugging: a signal pin mates before ground | connecting with GLV on | likely |
| T10 | Two connectors swapped (same housing, same keying) | assembly | likely unless keyed |

Severity classes: **S** safety (torque without command, the SDC or BSPD not opening when it
must, the brake light not lighting); **D** board damage (needs rework); **F** function lost until
the fault is removed, board undamaged. Goal: no S at all; no D from T1-T6 and T9; F is acceptable
for every threat, as long as the MCU reports it.

## Design target, proposed

- **60 V (T1) and -60 V (T2) only on the two power inputs**, `LV_IN` and `ACT_IN`: no damage, the
  board stays off, comes back when the voltage is right.
- **Every other pin: GLV (up to 34.2 V, the clamped `LV_PROT`) and GND (T3/T4) indefinitely, no
  damage.** 60 V on a signal or output pin needs a bench lead on the wrong pin; designing every
  pin for it costs a blocking diode or a 100 V part per pin. Proposed: accept damage there (row
  "60 V on an output" below) and say so in the bring-up procedure. **Decision for the user.**

## Ratings used (absolute maximum, from the datasheets)

| Part | Pin facing the connector | Abs max | Source |
|---|---|---|---|
| LM74930-Q1 (U101) | A / VS / C | A -65..70 V; VS, C -1..70 V | SNOSDF6 6.1 p.5 |
| NVMFS6H836NL (Q101, Q102) | VDS | 80 V | onsemi p.1 |
| SMBJ40A / 33A / 36A / 28A | — | VBR min 44.4 / 36.7 / 40.0 / 31.1 V | Bourns p.2 |
| SMBJ60A / 64A | — | VBR min 66.7 / 71.1 V; Vc 96.8 V / 103 V at Ipp (10/1000) | Bourns p.2 |
| TPS7B4253-Q1 (sensor supplies, `DAQ_VSUP`) | IN, OUT | IN -40..45 V; OUT -1..45 V | SLVSCP3D 5.1 p.4 |
| TPS7B8150-Q1 (U201, BSPD) | IN | 45 V (200 ms) | SBVS370F 5.1 p.4 |
| LM61460-Q1 | VIN | 42 V | SNVSB70F 8.1 p.5 |
| LMR36015-Q1 | VIN | 66 V | SNVSAY8D 8.1 p.6 |
| LM5176-Q1 (U902, PoE) | VIN | 60 V | SNVSB46B 6.1 p.5 |
| TCAN1044AV-Q1, TCAN4550-Q1 | CANH/CANL | ±58 V | SLLSFJ3D / SLLSEZ5D 6.1 |
| ESD2CANFD36-Q1 | CAN lines | VRWM ±36 V, VBR 37.8 V min | SLVSH16B 5.1 |
| TPS4H160B-Q1 (high sides) | VS, OUT | VS 48 V (400 ms), reverse -36 V; OUT above VS back-feeds VS through the body diode, 2.5 A for 60 s | SLVSCV8E 6.1, 6.5, 7.3.6.3 |
| TPS1H200A-Q1 (eFuses) | VS, OUT | VS / OUT 42 V; same back-feed, 2 A | SLVSEE0E 5.1, 5.5, 6.3.6.5 |
| NCV8406B (low sides) | drain | clamps at 60-70 V; load dump 75 V 400 ms | NCV8406/D p.2-3 |
| LM5060-Q1 (`LIDAR_PWR`, LV_HU, LV_ORIN) | VIN, OUT, SENSE | 75 V (VIN only while disabled; 65 V operating) | SNVS628H 6.1 |
| MAX3232E-Q1 (RS-232) | RIN, TOUT | RIN ±25 V; TOUT ±13.2 V | SLLS676B 5.1 |
| SN74LVC2G17-Q1 | input | -0.5..6.5 V, Ioff (VCC = 0) | SCES618C 5.1 |
| BAT54S | — | VR 30 V, IF 200 mA | onsemi p.1 |
| LM2901B-Q1 (BSPD) | inputs, VCC | 38 V | SLCS142H 5.1 |
| ADS7038-Q1 | AVDD, AINx | AVDD 5.5 V; AINx AVDD + 0.3 V, 10 mA a pin; separate DVDD (pin 10) | 7.1 p.5, p.4 |

## Results: power inputs

| Pin | Threat | What happens today | Sev | Fix (proposed) |
|---|---|---|---|---|
| `LV_IN` | T1 60 V | D101 SMBJ40A conducts from 44.4 V and takes the supply's whole current until it fails short. If the supply is current-limited below that, U101 (70 V) survives, but **Q101 clamps `LV_PROT` at 34.2 V linearly for as long as the 60 V lasts** (the latch-off resistor R120 disables the OV timer, Q27): (60 - 34.2) x load current, 26 W at 1 A, and Q101 burns | D | 100 V front end: a controller rated 100 V that **cuts off** above about 35 V (not a linear clamp), 100 V FETs, TVS with VBR > 66 V (SMBJ60A class, Vc 96.8 V < 100 V). Candidates: LTC4367 (user's pick, -40..100 V), LT4356-1 (rev3's), LTC4368. TI's (LM749xx, LM7480) all stop at 70 V |
| `LV_IN` | T2 -60 V | U101 A is rated -65 V: survives. D102 SMBJ28A conducts reversed from -31 V through D101 forward | D | the new front end's reverse block (LTC4367: -40 V, so a -60 V reversal needs the TVS to hold the input at -40 V or a series 100 V reverse FET) |
| `LV_BSPD` tap | T1 | taken upstream of U101: R119 10 Ω into D106 SMBJ33A, 2.3 A, 93 W in D106 until F101 (1 A) opens | D | tap after the new front end's reverse/OV cut (still upstream of the breaker, so a breaker trip still doesn't reset the BSPD latch) |
| `ACT_IN` | T1 60 V | D SMBJ36A conducts from 40 V; `ACT_PWR` feeds TPS4H160B (48 V) and TPS1H200A (42 V) | D | same 100 V cut-off on `ACT_IN`. **Check DT.3.2.1b**: the EBS is supplied "directly" through the master switches and relays; an over-voltage cut-off in series may need the rules' blessing |
| `ACT_IN` | T2 | NRVBS3100 (100 V) blocks; TVS forward | F | ok |
| `USB-C VBUS` (J1218) | 20 V PD, cable-unplug ringing to ~40 V; CC shorted to VBUS | TPS25730 abs max not yet read | ? | read SLVSGP9 6.1; TVS on VBUS sized to it |

## Results: signal and output pins (GLV = up to 34.2 V)

| Pins | Threat | What happens today | Sev | Fix (proposed) |
|---|---|---|---|---|
| High-side outputs (IF-28..39, `FRONT_PWR`, `VN_PWR`, `GSS_PWR`, `POC_CAMx`, `LIDAR_PWR`) | T3 GLV | output at or under VS; body diode not forward | F | ok |
| same | T4 GND | current limit, thermal cycling, fault flag | F | ok |
| same | 60 V on an output | body diode back-feeds `LV_PROT` to ~59 V: LM61460 (42 V), TPS7B (45 V), every rail dies | D | accepted (design target above), or a TVS on `LV_PROT` that a current-limited supply can feed (SMBJ33A class) |
| same | T7 inductive | TPS4H160B VDS clamp 50-70 V; energy check per load (solenoids) | ? | sim (S6) |
| Low sides (IF-40/41) | T3, T4 | NCV8406B self-protected, clamp 60-70 V | F | ok |
| Analog inputs (ADS7038 path, 05) | T3 GLV | planned 10 kΩ series into the clamp: 2.9 mA, 85 mW in the resistor (0603 is 100 mW); clamp current goes into the ADC's AVDD | D? | 22 kΩ 0805 (1.4 mA, 45 mW), and a 5.6 V zener or a 1 mA load on the ADC supply so injected current can't lift it (several pins shorted together) |
| Sensor supplies `SENS_5V_A/B`, `BSPD_SENS_5V` (outputs) | T3 GLV | TPS7B4253 OUT rated 45 V: survives; the ADC fed from it sees GLV | D | the OV cut-off switch between `SENS_5V_x` and the ADC's AVDD (agreed 2026-12-27) |
| Digital inputs (IF-23..27) | T3, T1 | 33k/22k + BAT54S: 0.9 mA at 34 V, 1.7 mA at 60 V | F | check 33k's package power at 60 V (0.1 W) |
| CAN (IF-42..45) | T3 GLV | transceivers ±58 V; ESD2CANFD36 VBR 37.8 V min > 34.2 V | F | ok |
| RS-232 (IF-52, IF-70) | T3 GLV | **RIN ±25 V, TOUT ±13.2 V: GLV on the VN-300 or radar line kills U1205**; the same connectors carry `VN_PWR`/`GSS_PWR` | D | series resistor + bidirectional TVS (15-18 V) on each RS-232 line |
| BSPD inputs (IF-15, IF-62) | T3 GLV | LM2901B inputs 38 V: survive if the series R limits to 50 mA | ? | check 03_1's series resistors |
| SDC senses (IF-13/14) | T3 | GLV level by design | F | ok |
| Ethernet (IF-46, IF-49, PoE port) | T3, T6 | 1500 V magnetics isolate | F | PoE port: check the eFuse against `POE_OUT` shorted to GLV |
| GMSL coax (IF-50/51) | T3 GLV on the centre pin | `POC_CAMx` TPS1H200A OUT ≤ 42 V: survives; the deserializer side is behind the PoC network and C1118/C1120 | ? | check C1118/C1120 voltage rating (≥ 50 V) |
| 3.3 V UART / SWD / USB data (debug) | T3 GLV | no protection: kills the MCU/CM5/Orin/hub pins | D | debug connector only, bench only: accept, or series R + TVS; **decision** |
| all GND pins | T5 lost `LV_GND` | board current returns through CAN/USB/sensor grounds | D | every connector GND to the plane; fuse-free; note in harness spec |
| connectors | T10 swap | depends on housings and keying | D | every harness connector a different keying or size (check the connector table) |
| all | T6 ESD | TVS/ESD per interface already chosen (CAN, USB, Ethernet) | F | audit that every pin has one |

## Lessons from rev3 (KS6e VCU rev3, POWER-2, read 2026-12-27)

Rev3's input: `+GLV` → T1 CMC → R63 3 mΩ → Q9 IXTA24P085T (P-FET, reverse) → Q10 IRF1310NS
(100 V) → `+12VP`, U12 LT4356HDE-1 (surge stopper, latch-off), FB R69 59k / R68 4.99k (clamp
1.25 x 64/4.99 = 16.0 V), TMR C41, D18 15 V zener on Q9's gate, R67 10k gate to GND.

- D22 5.0SMDJ14A (14 V standoff) on `+GLV`: shorts a 60 V or a 24 V supply. Keep TVS standoff above the highest DC input.
- R67 0402 10k: at 60 V it takes (60 - 15)² / 10k = 0.2 W, three times an 0402's rating.
- C41: value 0.1 µF but its description is a 10 pF 0402 part, so the BOM may have built the wrong timer cap.
- U12 SHDN, EN, FLT, IN+, AOUT unconnected: check the datasheet's handling of each (pending).
- A surge stopper limits linearly until its timer runs out: FET SOA for the timer length is the design check (sim S1).


## Input front end for 60 V (from the datasheets, 2026-12-27)

| | LTC4367 (user's pick) | LT4356-1 (rev3) | LM74930-Q1 (today) |
|---|---|---|---|
| Abs max on the input | VIN -40..100 V; VOUT, UV, SHDN 80 V; OV 5 V (Rev. D p.2) | VCC, SHDN -60..100 V; OUT 80 V (p.2) | A -65..70 V (SNOSDF6 6.1) |
| Over-voltage | **cuts off** in ~1 µs at OV = 0.5 V rising, 25 mV hysteresis; back on after 32 ms (-1: 500 µs) | **linear clamp** at FB = 1.25 V until the timer (TMR) runs out, then off, retries when TMR falls to 0.5 V | clamp (OVCLAMP) or cut-off (OV) |
| Current limit / breaker | **none** | yes: 50 mV (42.5-55 mV H grade) across the sense resistor, on the same timer | yes: breaker + short-circuit trip |
| Reverse | -40 V (chip); back-to-back FETs block | -60 V (chip); needs its own reverse FET/diode | -65 V |
| AEC-Q100 | **yes** (LTC4367HDD#W, -40..125 °C, DFN-8) | not stated | yes |
| 60 V sustained | off, no dissipation | clamps, FET burns (VIN - VOUT) x I for the timer, then retries | TVS conducts; 70 V part has no TVS margin |

**Proposed:** `LV_IN` → bidirectional TVS (SMBJ60CA class, VBR > 66 V, Vc < 100 V) → LTC4367HDD#W
with back-to-back 100 V N-FETs (M1 forward block, M2 reverse block; Rev. D Fig. 7), UV about 8 V
and OV about 35 V from one divider on the raw input. The VIN pin goes through 1k + a bidirectional
~34 V clamp (Rev. D Fig. 20, "12 V application with 150 V transient protection"), so the chip sees
at most about ±37 V while the FETs take ±60 V. Overcurrent: either keep the LM74930 behind it as
the breaker (a third FET in the path, ~1.9 W more at 17.6 A worst case) or a board fuse.
**Decision for the user.**

### Rev3 checked against LT4356 Rev. D

- **IN+ is floating**: the datasheet says "Connect to ground if unused" (pin functions).
- **C41 (TMR)**: the datasheet needs at least 10 nF to compensate the loop and recommends a 10 V X7R.
  The BOM line describes a 10 pF 0402 part (value field 0.1 µF). If 10 pF was fitted, the gate loop
  had no compensation.
- SHDN floating is allowed (internal 4 µA pull-up) unless board leakage exceeds 1 µA.
- FB 59k/4.99k: clamp at 1.25 x 64/4.99 = 16.0 V, right for 12 V only.
- D22 5.0SMDJ14A (14 V standoff) on `+GLV`: conducts on any input above about 15.6 V.
- R67 0402: 0.2 W at 60 V.

## Simulations to run

LTspice XVII is installed (`C:\Program Files\LTC\LTspiceXVII`, batch `XVIIx64.exe -b`) with models
for LT4356-1/-2/-3, LT4363, LTC4365, LTC4367, LTC4368 and the LTC3350. TI parts need TI's PSpice
models (some import into LTspice, encrypted ones need PSpice for TI).

| # | What | Why | Tool |
|---|---|---|---|
| S1 | Input front end: 60 V step and slow ramp, -60 V reversal, hot-plug at 9/24/32/60 V into the board's input capacitance, short on `LV_PROT`, ISO 7637-2 pulses 1, 2a, 3a/3b, FET SOA during start-up and any clamp | T1, T2, the FET choice | LTspice (ADI controller) |
| S2 | LV loss: `VIN_MCU` OR-ing + CM5 hold-up (LTC3350), MCU and CM5 timing to a clean shutdown | Q13 hold-up, the new OR-ing controller | LTspice |
| S3 | Bucks: LM61460 (5V_MCU, 5V_CM5), LMR36015 (3V3_NET, 1V2_NET, 12V_AUX), LM5176 (VIN_ORIN, 24 V PoE): load steps, line steps 9-34 V, start-up, phase margin | regulator compensation | PSpice for TI / WEBENCH |
| S4 | BSPD persistence timer and thresholds, Monte Carlo over tolerance and -40..85 °C | 0.31 / 0.455 s claim, 6.3/7.7 A | LTspice (LM2901 behavioural) |
| S5 | Analog front end: GLV on a pin (clamp current, ADC supply lift), anti-alias response, ADS7038 sampling kickback and settling | T3, accuracy | LTspice |
| S6 | High-side turn-off into each inductive load (EBS solenoid, DV relay, buzzer): clamp energy vs TPS4H160B rating | T7 | PSpice for TI or LTspice with measured L/R |
| S7 | Sensor supply tracking (TPS7B4253 to `5V_MCU`) and short to GND / GLV on `SENS_5V` | ratiometric error, T3 | PSpice for TI |
| S8 | 24 V PoE: LM5176 + TPS1H200A start-up into the Bullet's input capacitance, short at the M12 | PoE port | PSpice for TI |
| S9 | USB-C VBUS hot-plug ringing (20 V PD into the board's VBUS capacitance and cable inductance) | TPS25730 abs max | LTspice |
| S10 | GMSL2 PoC network S-parameters against the channel limits | 11_GMSL2 note | RF tool, or bench |


### S1 results (2026-12-27, `sim/s1_input/`)

Circuit simulated: SMBJ60CA at the connector, LTC4367 with 1 k (2512) + SMAJ30CA on VIN, two
BSC079N10NS back to back (100 V, 7.9 mΩ), RGATE 5.1 k + CGATE 10 nF + 10 Ω per gate, then an
ideal latched breaker (25.8 A, 1.5 ms) for the LM74930; 484 µF bulk, 300 nH wire with 200 Ω.
Divider 1.62 M / 80.6 k / 28.0 k (E96): UV 7.96 V falling, OV 30.87 V rising (29.8-32.0 V with
1 % parts and the 0.5 V ±1.5 % threshold).

| Run | Result | Verdict |
|---|---|---|
| Hot plug 9/12/24 V at 17.6 A | inrush 1.4-1.8 A, on after 34 ms, Vgs ≤ 10.6 V | pass |
| 24 → 60 V, 1 ms edge; 0 → 60 V in 1 s | cut-off at 31 V, `LV_PROT` ≤ 30.9 V, Vds 59.8 V | pass |
| 24 → 60 V, 100 µs / 10 µs edge | the bulk charges through the on FETs before OV trips: 130 / 386 A, Vds up to 218 V | **fail** |
| Reverse -24 / -36 V, slow | output 0 V | pass |
| Reverse -45 / -60 V | the VIN clamp holds VIN and GATE at -35 V, so the second FET turns on: output follows | **fail** (LTC4367 VIN is rated ±40 V; the stage cannot block beyond about -39 V) |
| Reverse -24 V, 1 µs edge | brief turn-on through R6 × gate capacitance (8 µs); did not converge without 100 nF on VIN | open |
| ISO 7637-2 pulse 2a / pulse 1 | 2a absorbed by the bulk; pulse 1 drops the output 45 ms, never below -0.3 V | pass |
| Brown-out 24 → 7 → 24 V | output back 43 ms (LTC4367) or 11 ms (LTC4367-1) after recovery | ok |
| Short on `LV_PROT` at 24 V | 555 A peak, 3.8 J in the FET before the 1.5 ms trip, 456 A²s | check FET pulse SOA; the fuse clears first |

**Consequences for the 01_1 redraw** (each a recommendation):
1. Reverse blocking to -60 V comes from the LM74930 stage behind it (its anode is rated to -65 V),
   not the LTC4367; keep the LM74930 and check its stage at -60 V in S1b.
2. A bench supply switched on at 60 V is not the failing case (the LTC4367 waits 34 ms before it
   turns the FETs on, and the SMBJ60CA does not conduct at 60 V). The failing case is a fast
   24 → 60 V edge with the FETs already on. Accept it (a bench supply cannot slew 36 V in 100 µs
   into 484 µF), or add a series inductor ahead of the bulk.
3. Use **LTC4367-1** (500 µs recovery): every OV/UV event otherwise costs 43 ms of output.
4. R6 1 k 2512 and the SMAJ30CA run at 0.7/0.9 W at a continuous 60 V: fine for minutes, not hours;
   size R6 2 W (2 x 2512) or accept.
