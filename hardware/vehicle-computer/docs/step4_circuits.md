# Step 4 circuits: spec (tq #574, #584, #576, #581, #583, #573, #577, #578)

Spec only, nothing drawn. Designators are placeholders (next free number on each page). Written 2026-12-27 against `DESIGN.md` and the pre-re-flow netlist
(`tools/reflow/plans/baseline_netlist.csv`, which holds the MCU pin map below). Rails are power
ports; cross-sheet signals are ports and harnesses (STATUS "Conventions adopted"). "Not
verified" means the datasheet was not read for that fact.

Datasheets read for this spec (local copies in the session scratchpad, not in the repo):

| Doc | Part |
|---|---|
| TI SLVSGP9 (Oct 2023) | TPS25730 PD sink |
| TI SNOSD95C | LM7480-Q1 (LM74800-Q1) ideal diode + load switch |
| TI SNOSD17G | LM74700-Q1 (the tq's candidate, rejected below) |
| FTDI FT_001497 v1.1 | FT4232HA (automotive, AEC grade 2) |
| TI SLLSEK4D | TUSB4041I-Q1 USB 2.0 hub |
| Microchip DS20001952D | MCP23S17 |
| TI SLYS024A (10-page summary only) | INA229-Q1 |
| ST DS13313 Rev 5, Table 8 (pp. 72-84), Table 53 | STM32H723 alternate functions, PC13-PC15 limits |
| Panasonic product page AQY4C2PX | PhotoMOS 1 Form B |

## 0. MCU pin budget (all eight tasks together)

Today (netlist): 110 of 114 GPIO used, **4 spare: PB0, PC4, PC14, PC15** (DESIGN's "15 spare"
text is stale).

**Freed by #576** (moved to the SPI expanders, 13 pins): PC8 `PG_NET`, PC9 `PG_CM5`, PC12
`PG_ORIN`, PD0 `PG_FRONT`, PF10 `PG_LIDAR`, PE11 `EN_VN`, PG5 `HS_DIAG_EN`, PG6 `HS_SEH`, PG7
`HS_SEL`, PG8 `HS_FAULT`, PG9 `NET_INT`, PG10 `NET_RESET`, plus PD2 by moving `ORIN_HEARTBEAT`.
Kept on MCU pins on purpose: every safety path (SDC, BSPD lines, EBS, `SAFE_EN_RB`, `WDT_*`),
`LV_FAULT` PG2 (starts the hold-up shutdown), the module power/reset lines (P-3, P-8),
`EN_LIDAR` PC13 (P-3's "one driver, an MCU pin" for a domain switch), `CAN_STB`.

**Proposed allocation** (AF from DS13313 Table 8; AF5 = SPI4, AF7 = USART6, AF8 = UART4/5):

| Pin | Was | Becomes | Task | Check |
|---|---|---|---|---|
| PE2 | `RTD_BUZZER` | `EXP_SPI_SCK` (SPI4_SCK) | #576 | Table 8 p.80 |
| PE5 | `DV_ALERT_SOUND` | `EXP_SPI_MISO` (SPI4_MISO) | #576 | p.80 |
| PE6 | `LOWSIDE_1` | `EXP_SPI_MOSI` (SPI4_MOSI) | #576 | p.80 |
| PG5 | `HS_DIAG_EN` | `EXP_CS_N` (all three expanders, hardware addresses) | #576 | GPIO |
| PE11 | `EN_VN` | `EXP_INT_N` (EXTI11; no other line-11 input) | #576 | GPIO |
| PG6 | `HS_SEH` | `INA_CM5_CS_N` | #577 | GPIO |
| PG7 | `HS_SEL` | `INA_ORIN_CS_N` | #577 | GPIO |
| PD0 | `PG_FRONT` | `CM5_CON_TAP` (UART4_RX, RX only; PD1 stays `CM5_HEARTBEAT`) | #577 | p.78 |
| PG9 | `NET_INT` | `ORIN_CON_TAP` (USART6_RX, RX only) | #577 | p.84 |
| **PC12** | `PG_ORIN` | **`ORIN_LINK_TX` (UART5_TX)** | **#581/#582** | p.77 |
| **PD2** | `ORIN_HEARTBEAT` | **`ORIN_LINK_RX` (UART5_RX)** | **#581/#582** | p.78 |
| **PC14** | spare | **`ORIN_ATTN` (input, EXTI14)** | **#581/#582** | Table 53: PC14 sinks 3 mA, 2 MHz max; fine as an input; gives up the optional LSE |
| PC8 | `PG_NET` | `ORIN_HEARTBEAT` (moved from PD2; TIM3_CH3 for capture) | #581 | p.76 |
| PC9 | `PG_CM5` | `LOWSIDE_1` (moved; TIM3_CH4 for fan PWM) | #576 | p.77 |
| PG10 | `NET_RESET` | `RTD_BUZZER` (moved) | #576 | GPIO |
| PF10 | `PG_LIDAR` | `DV_ALERT_SOUND` (moved) | #576 | GPIO |
| PG8 | `HS_FAULT` | spare | | |

After: **4 spare (PB0, PC4, PC15, PG8)**, the same count as today. Verify in STM32CubeMX
before drawing (DESIGN already asks this for the whole map). EXTI conflicts assume the inputs
that firmware puts on EXTI today (BSPD lines, DSMS, RES, IMU, DAQ INT); check with firmware.

**For #582** (firmware link to the Orin): UART5, TX **PC12**, RX **PD2**, AF8; attention
input **PC14** (Orin -> MCU, active low, EXTI14). `ORIN_HEARTBEAT` moves PD2 -> PC8.

## 1. #574 USB hub, quad UART and SWD on one debug USB-C

**Purpose.** R-36 (flash and debug every computer on the bench); IF-57, -58, -59, -60, -61,
-65 move behind one USB-C. Removes J4 (FTSH-105 SWD), J1215, J1216 (two USB-C) and J1217
(console header).

**Parts.**

| Ref (new) | Part | Why / rejected |
|---|---|---|
| J1218 | TE 2340901-1 USB-C 2.0 receptacle (the tq's pick) | VBUS rating unresolved: distributors give 1.5 A a contact, -30 to 85 °C; TE's family sheet 5 A on VBUS. Must be ≥ 5 A for #584 at 100 W (open Q1). GCT USB4105-GF-A (already in the library) is the fallback, rating not verified |
| U1206 | **TUSB4041I-Q1** (AEC-Q100 grade 3, -40 to 85 °C, HTQFP-64 PAP 12 x 12) | USB2514B rejected: no AEC part exists (STATUS, and distributors list -AEZC/-AEZG as non-automotive); the tq's "USB2514B AEC-Q100" is wrong. Cost of TUSB4041I-Q1: a 1.1 V rail and a bigger package (open Q2) |
| U1207 | **FT4232HAQ-TRAY** (FT4232HA, AEC temperature grade 2, -40 to 105 °C, QFN-64) | FT_001497 §1, §1.2. Channels A and B have MPSSE (§3.1.4.3); A does SWD |
| U1208 | 93LC46BT-I/OT EEPROM (16-bit, FT_001497 §7) | unique serial number so udev tells boards apart; no AEC grade checked |
| U1209 | TLV767-Q1 fixed 3.3 V (as `3V3_MCU`'s part) from `5V_MCU` -> `3V3_DBG` | hub 3.3 V, FT4232HA, EEPROM. Not `3V3_MCU`: U for `3V3_MCU` already dissipates 0.85 W (Tj 129 °C, DESIGN Rails) |
| U1210 | TLV767-Q1 adjustable from `3V3_DBG` -> `1V1_DBG` | hub VDD, 0.99-1.26 V (SLLSEK4D rec. op. cond.) |
| Y1201 | 24 MHz crystal, CL 18 pF, ESR ≤ 50 Ω, ±100 ppm (SLLSEK4D §6.3.5); Abracon ABM8 family, exact code not chosen | |
| Y1202 | 12 MHz crystal, ±30 ppm, CL 10 pF (FT_001497 §6.3, Table 6-1) | |
| D1207 | TPD4E05U06-Q1 on `USB_DBG_DP/DM` at J1218 | the board's USB ESD part (Q22/Q24) |
| Q1203-Q1205 | 2V7002L open-drain | NRST, CM5 rpiboot, Orin recovery from FT GPIOs |
| U1211 | SN74LVC2G17-Q1 on `3V3_MCU` | Ioff buffer CM5 TX / Orin TX 3V3 -> FT and MCU taps (P-10) |
| U1212 | SN74LVC1G17-Q1 on `3V3_CM5` | Ioff buffer FT -> CM5 RX (P-10) |
| J4 (replaced) | Tag-Connect TC2050-IDC-NL footprint, pads only (legs-free) | on 04_1 in J4's place; ARM 10-pin mapping (not verified against Tag-Connect's table; their PDF gives pad geometry only, STATUS) |

**Values.**

| Item | Value | From |
|---|---|---|
| `1V1_DBG` feedback | 3.74k top / 10.0k bottom: 0.8 x (1 + 0.374) = 1.099 V | TLV767 VFB 0.8 V (DESIGN's 2V5_NET 21.5k/10k and 1V8_GMSL 12.4k/10k give 2.52 V, 1.79 V) |
| Hub USB_R1 | 9.53k 1 % to GND | SLLSEK4D Table 4-1 |
| Hub USB_VBUS | 47.5k / 10.0k from the PD controller's `LDO_3V3` (3.0-3.6 V exists only while VBUS is present, VIN_3V3 = 0): 0.52-0.63 V | Table 4-1 asks 90.9k/10k from a 5 V VBUS (0.47-0.52 V); VBUS here reaches 20 V and the pin's abs max is 1.4 V, rec. max 1.155 V |
| Hub GRSTz | 10k to `3V3_DBG`, 1 µF to GND (τ 10 ms) | td2 ≥ 3 ms after supplies (SLLSEK4D timing table) |
| Hub straps | FULLPWRMGMTz 10k to `3V3_DBG` (no port power switching); SMBUSz, BATENx, AUTOENz, GANGED, PWRCTL_POL, OVERCURx, SCL/SDA left open (internal pulls) | Table 4-1 ("TI recommends ... resistor" for SMBUSz/FULLPWRMGMTz) |
| Hub crystal | 1 MΩ XI-XO; 2 x 27 pF (27/2 + ~4.5 pF stray = 18 pF) | Table 4-1, §6.3.5 |
| FT REF | 12.0k 1 % to GND | FT_001497 Table 3-3 |
| FT VREGOUT -> VCORE | 3.3 µF + 100 nF per VCORE pin | Table 3-2 |
| FT VPHY, VPLL | `3V3_DBG` through BLM18KG601 each, 4.7 µF + 100 nF | Table 3-2 ("LC filter recommended") |
| FT crystal | 2 x 12 pF C0G (12/2 + ~4 = 10 pF) | §6.3 |
| FT RESET# | 10k to `3V3_DBG` | §4.2 ("tie to VCCIO if not used") |
| FT EEPROM | EEDATA to DI direct, DO via 2.2k, DO 10k to `3V3_DBG` | Table 3-4 |
| SWD | ADBUS0 -> 470R -> `SWCLK`; ADBUS1 (DO) -> 470R -> `SWDIO`; ADBUS2 (DI) <- `SWDIO` direct | OpenOCD `ftdi` SWD wiring (not verified from a datasheet). 470R also limits contention when a probe on the TC2050 drives the same lines while channel A sits in UART mode (TXD drives high) |
| FET gate pull-downs | 4.7k each: FT inputs pull up with 40-190 kΩ (FT_001497 DC table), 3.3 x 4.7/(40+4.7) = 0.35 V, FETs stay off at power-up | |
| Console series R | 100R on every UART line (as today) | |

**Default USB IDs:** VID 0403, PID **6048** (FT_001497 Table 7-1), not the FT4232H's 6011:
OpenOCD and udev rules need `ftdi vid_pid 0x0403 0x6048`.

**Net list (new parts).**

| Pin | Net |
|---|---|
| J1218 A6/B6, A7/B7 | `USB_DBG_DP`, `USB_DBG_DM` |
| J1218 A5, B5 | `PD_CC1`, `PD_CC2` (to #584's U1213) |
| J1218 A4/B4/A9/B9 | `VBUS_DBG` (to #584) |
| J1218 A1/B1/A12/B12, shell | GND |
| U1206.21/22 USB_DP_UP/DM_UP | `USB_DBG_DP/DM` |
| U1206.33/34 DN1 | `USB_FT_DP/DM` -> U1207.8 DP / .7 DM |
| U1206.41/42 DN2 | `USB_CM5_BOOT_P/N` (existing CM5 nets, was J1215) |
| U1206.49/50 DN3 | `USB_ORIN_HUB_P/N` -> Orin path (below) |
| U1206.56/57 DN4 | test points `USB_SPARE_P/N` (spare port) |
| U1206.32 USB_R1 | 9.53k to GND |
| U1206.16 USB_VBUS | `HUB_VBUS_DET` (divider from `PD_LDO_3V3`) |
| U1206.18 GRSTz | `HUB_RST_N` (RC) |
| U1206.29/30 XO/XI | Y1201 |
| U1206.8 FULLPWRMGMTz | 10k to `3V3_DBG` |
| U1206.2,20,31,48 VDD33 | `3V3_DBG` |
| U1206.19,25,37,45,53,60,63 VDD | `1V1_DBG` |
| U1206.17 TEST | GND (reserved; datasheet: internal pull-down) |
| U1206 RSVD (23,24,26,27,35,36,38,39,43,44,46,47,51,52,54,55,58,59,61,62), NC 28, 40 | open, No ERC |
| U1206 pad | GND |
| U1207.16 ADBUS0 | -> 470R -> `SWCLK` |
| U1207.17 ADBUS1 | -> 470R -> `SWDIO` |
| U1207.18 ADBUS2 | `SWDIO` |
| U1207.21 ADBUS4 (GPIOL0) | Q1203 gate -> drain `NRST` |
| U1207.22 ADBUS5 (GPIOL1) | -> 1k -> `BOOT0` (R1 10k to GND stays: 3.3 V x 10/11 = 3.0 V when driven; FT's pull-up alone gives ≤ 0.66 V, low) |
| U1207.23 ADBUS6 (GPIOL2) | Q1204 gate -> drain `CM5_NRPIBOOT` |
| U1207.24 ADBUS7 (GPIOL3) | Q1205 gate -> drain `ORIN_FORCE_RECOVERY_N` |
| U1207.26 BDBUS0 TXD | -> 100R -> `MCU_CONSOLE_RX` (PB11) |
| U1207.27 BDBUS1 RXD | <- 100R <- `MCU_CONSOLE_TX` (PB10) |
| U1207.38 CDBUS0 TXD | -> U1212 (on `3V3_CM5`) -> 100R -> `UART_CM5_CONSOLE_RX` |
| U1207.39 CDBUS1 RXD | `CM5_CON_TX_BUF` (U1211 ch1 out; also MCU PD0, #577) |
| U1207.48 DDBUS0 TXD | -> 100R -> `ORIN_CON_RX_3V3` (U1204 B side; AXC1T45 has Ioff) |
| U1207.52 DDBUS1 RXD | `ORIN_CON_TX_BUF` (U1211 ch2 out; also MCU PG9, #577) |
| U1207.2,20,31,42,56 VCCIO; .50 VREGIN | `3V3_DBG` |
| U1207.5 VPHY, .6 VPLL | filtered `3V3_DBG` |
| U1207.49 VREGOUT; .12,37,64 VCORE | `FT_VCORE` |
| U1207.3/4 OSCI/OSCO | Y1202 |
| U1207.10 REF | 12.0k to GND |
| U1207.13 STEST_RSTN | GND |
| U1207.14 RESET# | 10k to `3V3_DBG` |
| U1207.61/62/63 EEDATA/EECLK/EECS | U1208 |
| U1207.9 AGND, 1,11,15,25,35,47,51,65 GND | GND |
| U1207.60 PWREN#, .36 SUSPEND#, unused channel pins (19,28-34,40-46,53-59) | open, No ERC |
| U1211 1A/1Y | `UART_CM5_CONSOLE_TX` -> `CM5_CON_TX_BUF` |
| U1211 2A/2Y | `ORIN_CON_TX_3V3` -> `ORIN_CON_TX_BUF` |
| TC2050 (J4) 1 VTref, 2, 3, 4, 5, 6, 9, 10 | `3V3_MCU`, `SWDIO`, GND, `SWCLK`, GND, `SWO`, GND, `NRST`; 7, 8 open |

**Orin USB0 path:** DN3 -> R1220/R1221 0R (fitted) -> `USB_ORIN_RECOVERY_P/N`; bypass
R1222/R1223 0R (DNP) from `USB_DBG_DP/DM` straight to `USB_ORIN_RECOVERY_P/N` with the
hub-upstream 0R pair R1224/R1225 then removed (the tq's "bypass the hub"). 0201 0R pads in
line on the pair, so each choice leaves no stub longer than a pad. #577's CM5-host mux would
sit here instead (section 7).

**Rails:** `5V_MCU` (adds ~0.4 A: FT ≤ 60 mA PHY + I/O, hub estimate 0.2-0.3 A; hub supply
currents not verified), new `3V3_DBG`, `1V1_DBG`, `3V3_CM5` (U1212), `3V3_MCU` (U1211).
`5V_MCU` goes to ~1.2 A of its 1.5 A (DESIGN: ~0.8 A used): open Q3.

**Pages:** new **12_6_USB_Debug** (J1218, ESD, U1206, Y1201, U1209, U1210, Orin 0R
options); new **12_7_Debug_Bridge** (U1207, U1208, Y1202, Q1203-Q1205, U1211, U1212). The
TC2050 replaces J4 on **04_1_MCU_Core**. J1215, J1216, J1217 leave 12_5.

**MCU pins:** none (SWD, NRST, BOOT0, USART3 are already there).

**Why the domain split:** FT and hub on `3V3_DBG` (MCU domain, always on while the board is),
so the COM ports survive CM5/Orin power cycles. Every line into a module domain goes through
an Ioff part powered by that module or an open-drain FET (P-10); the FT's input pull-ups
would otherwise back-power an off CM5 through its TX pin.

## 2. #584 USB-C PD bench power on the same USB-C

**Purpose.** Run the board on a bench from a PD charger, no car (user 2026-12-27). Request
15-20 V; nothing back-feeds the PD source or the car's GLV; cannot defeat the GLVMS.

**Where it joins (deviates from the tq, see "Conflicts").** Into **`LV_PROT`, downstream of
U101**, through an **LM74800-Q1** (ideal diode + load switch), and into **`LV_BSPD`** through a
Schottky from `LV_PROT`:

```
J1218 VBUS -> U1213 TPS25730D (PD sink, 5 A switch) -> VBUS_PD_SW -> Q1207 (DGATE, ideal diode)
  -> PD_MID -> Q1208 (HGATE, dV/dt-limited switch) -> LV_PROT
LV_PROT -> D1208 NRVBS3100T3G -> D105 cathode node (LV_BSPD path, ahead of R119/D106)
```

- **No back-feed into the PD source:** Q1207 is an ideal diode (reverse detection -4.5 mV,
  0.5 µs, SNOSD95C §7.5); with U1214 off, Q1207's body diode blocks `LV_PROT` (≤ 34.2 V)
  from `VBUS_PD_SW`. TPS25730D adds its own reverse-current protection (SLVSGP9 §8.3.3).
- **No back-feed into the car's `LV_IN`:** U101's back-to-back Q101/Q102 already block
  `LV_PROT` -> `LV_IN` (Q102 is its ideal diode; both body diodes face each other). To
  verify on SNOSDF6 (U101's data sheet, not on this machine): that LM74930-Q1 keeps DGATE off
  with A < C when VS is powered from the output side.
- **BSPD:** D105 still blocks `LV_BSPD` -> `LV_IN`; with car power, `LV_IN` still feeds the
  island through D105, so a U101 retry or trip still cannot power-cycle the latch (Q17). On the
  bench, unplugging the PD source is the power cycle.
- **GLVMS:** with a charger plugged in on the car and the GLVMS open, the board would power
  its `LV_PROT` outputs (DV relay coil, inverter enables, DSSI, FRONT/VN/LIDAR/GSS power) into
  the car's harness. So the EN/UVLO divider goes through **J1219, a 2-pin bench jumper**, and
  J1219 is DNP (unfitted) on the car's assembly variant. Q4.
- **5 V sources (laptops):** U1214 enables only above 11.8-12.5 V (below), so a 5 V port never
  powers the board, even though TPS25730's dead-battery mode always enables its sink path
  (SLVSGP9 Table 8-3, "AlwaysEnableSink").

**Parts.**

| Ref | Part | Why / rejected |
|---|---|---|
| U1213 | **TPS25730DREFR** (TPS25730D, QFN-38 REF, integrated 5 A sink switch, 24 mΩ typ) | Strap-configured, no firmware (SLVSGP9 §1, Table 8-3). **No AEC part**: bench-only grade, -40 to 125 °C Tj; IPP_HV 7 A only to 45 °C ambient, 6 A to 65 °C (§6.3.1); 5 A here. Rejected: TPS25730S (needs two more FETs), CYPD3177 (no AEC, PFET), STUSB4500 (NVM programming), AP33772S (I2C-configured), TPS25763-Q1 (AEC but DRP, firmware). The `REFR` orderable suffix is not verified |
| U1214 | **LM74800-Q1** (LM7480-Q1 family, AEC-Q100 grade 1, WSON-12 DRR) | Precise EN/UVLO (1.195-1.267 V rising) and HGATE dV/dt control (55 µA, Eq. 2), 65 V (SNOSD95C). **LM74700-Q1 rejected:** its EN threshold spans 1.06-2.6 V high / 0.5-1.22 V low (SNOSD17G §7.5), too wide to tell 5 V from 15 V with a divider, and it has no inrush control, so `LV_PROT`'s bulk would be hit at full PD current |
| Q1207, Q1208 | NVMFS6H836NL (80 V, 6.2 mΩ, AEC-Q101; already in the BOM) | 5 A x 6.2 mΩ = 0.16 W each |
| D1209 | TVS on `VBUS_DBG`, breakdown between 22 V and 28 V (SLVSGP9 §6.1 note 4 suggests TI TVS2200) | AEC grade of TVS2200 not checked |
| D1208 | NRVBS3100T3G (as D105) | `LV_PROT` -> `LV_BSPD` |
| J1219 | 2-pin 2.54 mm header + shunt (bench); DNP in the car variant | Q4 |

**Values.**

| Item | Value | Calculation / source |
|---|---|---|
| ADCIN1 (min voltage) | decoded 3 = **15 V**: 100k to `PD_LDO_3V3`, 23.2k to GND, 0.188 | Table 8-1 band 0.1425-0.2372, target 0.1899; Table 8-4 |
| ADCIN2 (max voltage) | decoded 7 = **20 V**: tie to `PD_LDO_3V3` | Tables 8-1, 8-5; (3, 7) is a Table 8-3 row (I2C 0x21) |
| ADCIN3 / ADCIN4 | both decoded 3 (100k/23.2k each): **3 A operating, 5 A maximum** | Table 8-6 row (3, 3). 45 W minimum (15 V x 3 A, §8.3.14); 100 W on a 5 A e-marked cable |
| VIN_3V3 | GND; I2C SCL/SDA to GND | always self-powered from VBUS ("dead battery", §8.3.2); "may be grounded if unused" (Table 5-1). Grounding VIN_3V3 permanently: **not verified** as allowed; else tie it to `PD_LDO_3V3` |
| Capacitors | VBUS 10 µF 50 V (4.5-12 µF, §6.4); PPHV 47 µF 35 V (nom 47, max 100); LDO_3V3 10 µF; LDO_1V5 per §6.4 (value not extracted); CC1/CC2 330 pF each (200-480 pF incl. connector) | SLVSGP9 §6.4 |
| U1214 EN/UVLO | 88.7k from `VBUS_PD_SW` (through J1219) to EN, 10.0k to GND: rising 1.231 x 9.87 = **12.15 V** (11.79-12.51 V), falling 1.132 x 9.87 = **11.17 V** | SNOSD95C §7.5 V(UVLOR), V(UVLOF) |
| U1214 OV | SW -> 182k -> OV -> 10.0k -> GND: **23.6 V** (22.9-24.3 V) cut-off | V(OVR) 1.195-1.267 V; PD never exceeds 21 V |
| U1214 dV/dt | CdVdT 22 nF + R 1k in series, HGATE to GND: I_inrush = 55 µA x C_out / 22 nF = **1.0 A at 400 µF** on `LV_PROT` | SNOSD95C §9.3.2 Eq. 2. `LV_PROT`'s total capacitance must be summed from the netlist; resize CdVdT so inrush stays ≤ 1.5 A |
| U1214 CAP, VS | 100 nF CAP-VS; 100 nF VS-GND | Table 6-1 |
| Power | bench (no LiDAR 16 W, camera 1.5 W, VN 1.5 W, front node 2 W, sensors 0.3 W) ≈ 69 - 21 = **48 W typical**; peaks: Orin MAXN 40 W + hold-up charge 9 W | DESIGN Power budget. 60 W (3 A) runs with the Orin in its 15 W mode; 100 W (5 A cable) for 25 W mode |

**Net list.**

| Pin | Net |
|---|---|
| U1213 VBUS_IN (23-25), VBUS (32, 33) | `VBUS_DBG` |
| U1213 PPHV (20-22) | `VBUS_PD_SW` |
| U1213 CC1 (28) / CC2 (29) | `PD_CC1` / `PD_CC2` |
| U1213 LDO_3V3 (1) | `PD_LDO_3V3` (ADCIN dividers, hub `USB_VBUS` divider) |
| U1213 ADCIN1-4 (2, 3, 5, 7) | dividers above |
| U1213 SINK_EN (19, open drain, 0 = sink on) | `PD_SINK_EN_N`, 100k to `3V3_MCU`, to expander U403 (section 3) |
| U1213 FAULT_IN (18) | `PD_LDO_3V3` (no fault) |
| U1213 PLUG_EVENT, PLUG_FLIP, CAP_MIS, DBG_ACC | open, No ERC (CAP_MIS optional to the spare expander pin) |
| U1213 VIN_3V3 (38), I2Ct_SCL/SDA (9/8) | GND |
| U1213 GND (11, 12, 14, 16, 17, 31, 34, 35, GND pad) | GND |
| U1213 DRAIN (15, 30, DRAIN pad) | copper only, not GND (internal FET drain, Table 5-1) |
| U1213 RESERVED (26, 27, 36) | GND or `PD_LDO_3V3` ("tie to ground or LDO_3V3", Table 5-1) |
| U1214.2 A | `VBUS_PD_SW` (Q1207 source) |
| U1214.1 DGATE | Q1207 gate |
| U1214.12 C, .10 VS | `PD_MID` (Q1207, Q1208 drains) |
| U1214.8 HGATE | Q1208 gate, CdVdT |
| U1214.9 OUT | `LV_PROT` (Q1208 source) |
| U1214.3 VSNS | `VBUS_PD_SW` |
| U1214.4 SW / .5 OV | OV ladder |
| U1214.6 EN/UVLO | divider via J1219 |
| U1214.11 CAP | 100 nF to VS |
| U1214.7 GND | GND; thermal pad floating (Table 6-1: "do not connect to GND") |

The TPS25730D pin numbers above for VBUS/PPHV/LDO were read from a garbled text extraction:
check them against SLVSGP9 Figure 5-1 when the symbol is built.

**Rails:** `VBUS_DBG`, `VBUS_PD_SW`, `PD_MID` (new, local to the page), `LV_PROT`,
`LV_BSPD` path. **Page:** new **01_4_Power_USB_PD** (U1213, U1214, Q1207, Q1208, D1208,
D1209, J1219); J1218 stays on 12_6. **MCU pins:** none (`PD_SINK_EN_N` on the expander).

**Firmware rule:** on PD power `LV_FAULT` (U101 UV) is low with `LV_SENSE` healthy. Firmware
must read `PD_SINK_EN_N` and not start the hold-up shutdown in that state.

## 3. #576 SPI GPIO expanders

**Purpose.** Free MCU pins (user: low on pins, SPI not I2C); collect every No-ERC'd status
flag. Safety paths stay on MCU pins (tq #576).

**Parts:** U401-U403 **MCP23S17-E/SSVAO** (AEC-Q100, -40 to 125 °C, SSOP-28; DS20001952D
Product Identification "VAO"). On the S part GPA7/GPB7 are bidirectional (output-only applies
to the MCP23017 only, Table 2-1). Rejected: I2C expanders (TCA6416A-Q1, PCAL6524), user
asked for SPI; TXE8116-Q1 (SPI, AEC) not evaluated (open Q5). One shared chip select;
hardware addresses A2:A0 = 000, 001, 010 with IOCON.HAEN = 1; IOCON.MIRROR = 1 and ODR = 1
so all six INT pins wire-OR onto `EXP_INT_N`.

**Values:** VDD `3V3_MCU`, 100 nF each; `EXP_INT_N` 10k to `3V3_MCU`; A0-A2 strapped
directly (TTL inputs, "must be externally biased", Table 2-1); RESET to `NRST` (MCU reset
returns every output to an input, so the defaults below are set by resistors; NRST stays in
the MCU domain, P-7); 100k pull on every output to its safe default; 10k pull-ups to
`3V3_MCU` on open-drain flags that had none. SPI 10 MHz max (DS20001952D), mode 0,0.
VIH 0.8 VDD = 2.64 V on Schmitt inputs (Table 1-1).

| Pin (SSOP-28) | U401 (000) inputs | U402 (001) inputs | U403 (010) outputs (default by pull) |
|---|---|---|---|
| 21 GPA0 | `PG_NET` | `POC0_FAULT_N` (U1101 FAULT) | `HS_DIAG_EN` (100k down) |
| 22 GPA1 | `PG_CM5` | `POC1_FAULT_N` (U1102 FAULT) | `HS_SEH` (100k down) |
| 23 GPA2 | `PG_ORIN` | `PG_1V2_GMSL` (U1104 PG) | `HS_SEL` (100k down) |
| 24 GPA3 | `PG_FRONT` | `PG_3V3_NVME_CM5` (U802 PGOOD) | `NET_RESET` (100k down: switch runs) |
| 25 GPA4 | `PG_LIDAR` | `PG_3V3_ORIN` (U903 PGOOD) | `EN_VN` (pull-up kept: VN on by default) |
| 26 GPA5 | `HS_FAULT` | `IMU_INT2` (U2.9) | `BRAKE_LIGHT_CMD_N` (100k up: no command) |
| 27 GPA6 | `NET_INT` | `INA_CM5_ALERT_N` | `WL_OFF` (100k down: radio on) |
| 28 GPA7 | `PD_SINK_EN_N` | `INA_ORIN_ALERT_N` | `BT_OFF` (100k down) |
| 1 GPB0 | `VN_FAULT_N` (U103 FAULT) | `BRAKE_HW_N` | `TERM_OFF_ACC` (100k down: terminated) |
| 2 GPB1 | `GSS_FAULT_N` (U104 FAULT) | `BRAKE_LIGHT_ON` | `TERM_OFF_INV` (100k down) |
| 3 GPB2 | `PG_12V_AUX` (U105 PG) | `BRAKE_LIGHT_FAULT_N` | `TERM_OFF_FRONT` (100k down) |
| 4 GPB3 | `HU_PGD_N` (U106 nPGD) | spare | `TERM_OFF_DAQ` (100k down) |
| 5 GPB4 | `ORIN_IN_PGD_N` (U107 nPGD) | spare | `CM5_RPIBOOT_ASSERT` (100k down) |
| 6 GPB5 | `HOLDUP_LEG_FAULT_N` (U208 FAULT) | spare | `ORIN_RECOVERY_ASSERT` (100k down) |
| 7 GPB6 | `LV_NET_FAULT_N` (U209 FAULT) | spare | `ORIN_USB_SEL` (100k down: hub; only if #577's mux is fitted) |
| 8 GPB7 | `U202_PG` (U202 PG) | spare | spare |
| 9 VDD / 10 VSS | `3V3_MCU` / GND | same | same |
| 11 CS / 12 SCK / 13 SI / 14 SO | `EXP_CS_N` / `EXP_SPI_SCK` / `EXP_SPI_MOSI` / `EXP_SPI_MISO` | same | same |
| 15-17 A0-A2 | GND, GND, GND | `3V3_MCU`, GND, GND | GND, `3V3_MCU`, GND |
| 18 RESET | `NRST` | same | same |
| 19 INTB / 20 INTA | `EXP_INT_N` | same | same |

Left out on purpose: U1201 FAULT (diagnostics disabled, DESIGN), J801/J902 ALERT# (NVMe, read by
their hosts), U101 RTN (not a status flag as far as checked; confirm in SNOSDF6), LED pins.
Flags from module domains (U1101, U1102, U1104, U802, U903) are open drain; pulled up to
`3V3_MCU` they may back-power their parts' pins when those domains are off: use 100k
pull-ups there and check each part's pin rating unpowered (not verified; P-10, open Q6).

**MCU pins:** consumes PE2, PE5, PE6 (SPI4), PG5 (`EXP_CS_N`), PE11 (`EXP_INT_N`); frees the
13 listed in section 0. Moves `RTD_BUZZER` -> PG10, `DV_ALERT_SOUND` -> PF10, `LOWSIDE_1` -> PC9.
**Rails:** `3V3_MCU`. **Page:** new **04_3_MCU_Expanders**; SPI4 as harness `MCU_EXP_SPI`
(SCK, MOSI, MISO, `EXP_CS_N`, `INA_*_CS_N`, `EXP_INT_N`) to 02_3 and 09_1 for the INA229s.
Each moved flag becomes a sheet port on its own page into the `MCU_STATUS` harness.

## 4. #581 Orin <-> MCU UART and attention line

**Purpose.** "Extra access to the Orin" (tq #581); #582's firmware already carries the Orin
stack's commands on a COBS UART with a CAN mirror. P-7: a request link with counter/CRC/
timeout, never a reset, boot or debug pin.

**Parts:** U913 **SN74AXC4T774-Q1** (4-bit, per-bit direction, Ioff; the tq's candidate;
pin numbers and DIR polarity not verified, SCES data sheet not read). Rejected: SPI (the tq
title's SPI0 to SPI4/5): SPI4 now serves the expanders and #582's firmware is UART;
SN74AXC1T45-Q1 x 3 (as U1203/U1204) works too, costs three packages.

| Bit | A side (`1V8_GMSL`, Orin) | B side (`3V3_MCU`) | Direction |
|---|---|---|---|
| 1 | U901.101 UART0_RXD `ORIN_UART0_RX` | `ORIN_LINK_TX` (PC12, UART5_TX) | B -> A |
| 2 | U901.99 UART0_TXD `ORIN_UART0_TX` | `ORIN_LINK_RX` (PD2, UART5_RX) | A -> B |
| 3 | Orin GPIO09 (U901.211) `ORIN_ATTN_1V8` | `ORIN_ATTN` (PC14) | A -> B |
| 4 | spare (tie per data sheet) | spare | |

VCCA `1V8_GMSL` (the 1.8 V reference U1203/U1204 already use), VCCB `3V3_MCU`, 100 nF each;
OE to GND (enabled; Ioff covers either supply off); 100k pull-ups: `ORIN_LINK_RX` to
`3V3_MCU` and `ORIN_ATTN` to `3V3_MCU` (idle high while the Orin is off, so no break storm and
no false attention), `ORIN_UART0_RX` to `1V8_GMSL`. ATTN is active low. Check in DS-10712
that UART0 (pins 99/101) and GPIO09 (211) carry no boot strap and which `/dev` node UART0 is;
the pins are unused today (netlist). **MCU pins:** PC12, PD2, PC14 (`ORIN_HEARTBEAT` moves
to PC8). **Rails:** `1V8_GMSL`, `3V3_MCU`. **Page:** **09_5_Orin_IO_Cameras**, into the
`ORIN_LINK` harness.

## 5. #583 brake light

**Purpose.** A brake light lit by driver braking and by DSB/EBS braking in driverless, also
with the MCU dead or in reset (tq #583). Rules: FSAE 2027 T.3.3 (brake light) and the DV
supplement's illumination conditions were **not checked**: `FSAE_Rules_2027_V1.pdf` is not in
this checkout. Do that before drawing.

**Circuit:** hardware comparator on the rear brake pressure, NAND-ed with an MCU command,
into a high side on `LV_PROT`:

| Ref | Part | Note |
|---|---|---|
| U610 | LM2903B-Q1 (dual comparator, AEC-Q100; the BSPD's LM2901B family) | one half used, second half inputs to GND/`5V_MCU` per data sheet (not read) |
| U611 | SN74LVC1G00-Q1 (NAND) on `3V3_MCU` | `BRAKE_LIGHT_ON` = NOT(`BRAKE_HW_N` AND `BRAKE_LIGHT_CMD_N`) |
| U612 | TPS1H200A-Q1 on `LV_PROT` | the board's small high side (U104, U208 ...) |

**Values (comparator on `ADC_BRAKE_R`, the 0.4475 divider's node, 05):**

- IN- = `ADC_BRAKE_R`; IN+ = threshold: 150k from `5V_MCU`, 10.0k to GND, 1.0M from the
  output (positive feedback). Output open drain, 10k to `3V3_MCU` = `BRAKE_HW_N` (low = braking).
- Rising threshold (output high, 3.3 V): (5/150k + 3.3/1.01M) / (1/150k + 1/10k + 1/1.01M) =
  **0.340 V** at the node = 0.760 V at the sensor. Falling (output low): **0.310 V** = 0.692 V.
- For a 0.5-4.5 V, 0-100 bar sensor (the BSPD's MLH100 type; the `BRAKE_PRESS_R` sensor is
  not chosen): **on at 6.5 bar, off at 4.8 bar**. Retune the 150k for the real sensor.
- Ratiometric: the threshold divides `5V_MCU`, and `SENS_5V_B` tracks `5V_MCU` (DESIGN Rails).
  Open sensor reads 0: light off; shorted to supply: light on.
- The comparator loads the ADC node only by its bias current (nA into 8.95 kΩ, negligible);
  feedback goes to IN+, not into the ADC.
- U612: ILIM 2.0k = 1.0 A (DESIGN's table for this part: 2.0k = 1.0 A, 4.02k = 0.5 A);
  an LED brake light is about 0.25 A at 12 V. DIAG_EN to `3V3_MCU` (fault reporting on);
  FAULT 10k to `3V3_MCU` -> `BRAKE_LIGHT_FAULT_N`; DELAY as U104.

**Net list:** U610 IN-A `ADC_BRAKE_R`, IN+A `BL_THR`, OUTA `BRAKE_HW_N`, VCC `5V_MCU`;
U611 A `BRAKE_HW_N`, B `BRAKE_LIGHT_CMD_N` (U403 GPA5, 100k to `3V3_MCU`), Y
`BRAKE_LIGHT_ON` (also U402 GPB1); U612 IN `BRAKE_LIGHT_ON`, VS `LV_PROT`, OUT
`BRAKE_LIGHT_EXT` -> **J1207-11** (spare AT contact, 13 A), return J1207-8..10 GND; FAULT
`BRAKE_LIGHT_FAULT_N` (U402 GPB2); `BRAKE_HW_N` also U402 GPB0.

**MCU pins:** none (expander). **Rails:** `5V_MCU`, `3V3_MCU`, `LV_PROT`. **Page:** new
**06_7_Brake_Light**. Not gated by `SAFE_EN`: this output must come on, never be removed.
New interface IF-71 `BRAKE_LIGHT_EXT`, ACT group.

## 6. #573 CAN termination under MCU control

**Purpose.** Replace SW701-SW704 with a Form B (normally closed) PhotoMOS in each leg of each
split terminator: terminated with the MCU off or in reset (tq #573).

**Parts:** K701-K708 **Panasonic AQY4C2PX** (1 Form B, 60 V, 0.15 A continuous / 0.4 A peak,
Ron 4 Ω typ / 8 Ω max, input 0.09-0.2 mA, operate 1.6-2.5 V, -40 to 105 °C, TSON;
Panasonic product page). **No AEC-Q101 PhotoMOS found**; Panasonic handles automotive use per
enquiry. Output (off-state) capacitance **not published** on the page: it loads each line
while the terminator is off; ask Panasonic (open Q7). Rejected: Littelfuse CPC1705Y (Coff
1000 pF), LCB716 (280 pF), an N-FET switch (needs a gate supply above the bus, default off).

**Values:** per bus, CANH -> K(2n-1) -> R 56.2 Ω -> `<bus>_SPLIT` -> R 56.2 Ω -> K(2n) -> CANL;
4.7 nF from SPLIT to GND as now. Leg = 56.2 + 4 = 60.2 Ω typ (60.2-64.2 Ω), terminator
120.4-128.4 Ω (was 2 x 60.4 Ω, which with 8 Ω Ron would reach 136.8 Ω). Both inputs of a bus in
parallel from one expander pin (`TERM_OFF_<bus>`, U403 GPB0-3), 0.4 mA total, 100k
pull-down = terminated. Bus 60 V rating against the transceivers' ±58 V. A CANH short to 32 V
with the terminator on drives (32 - 2.5)/(120 + 16) ≈ 0.22 A, over the 0.15 A rating (the
DIP switch was rated 100 mA, so no worse than today).

**Readback:** the expander reads back its own output latch only; there is no electrical
readback of the terminator (open Q7).

**MCU pins:** none. **Page:** in place of SW701-SW704 on **07_1** (ACC), **07_2** (INV),
**07_3** (FRONT), **07_4** (DAQ); `TERM_OFF_*` into a `CAN_TERM` harness from 04_3.

## 7. #577 boot monitoring and remote recovery

**Purpose.** Boot stage and timestamps to CAN without a laptop; remote power-cycle and
recovery; boot current profiles (tq #577).

| Function | Circuit | MCU pins / expander |
|---|---|---|
| CM5 console tap | `UART_CM5_CONSOLE_TX` -> U1211 ch1 (Ioff, `3V3_MCU`) -> `CM5_CON_TX_BUF` -> 100R -> PD0 UART4_RX (and the FT, section 1) | PD0 |
| Orin console tap | `ORIN_CON_TX_3V3` (U1203 B out) -> U1211 ch2 -> `ORIN_CON_TX_BUF` -> 100R -> PG9 USART6_RX | PG9 |
| CM5 rpiboot | U403 GPB4 `CM5_RPIBOOT_ASSERT` -> Q808 2V7002L -> drain `CM5_NRPIBOOT` (wired-OR with the FT's Q1204) | expander |
| Orin recovery | U403 GPB5 `ORIN_RECOVERY_ASSERT` -> Q920 2V7002L -> `ORIN_FORCE_RECOVERY_N` | expander |
| Power, reset | existing `EN_CM5`, `CM5_RUN`, `CM5_SHUTDOWN_REQ`, `EN_ORIN`, `ORIN_SYS_RESET`, `ORIN_SHUTDOWN_REQ` | unchanged |
| Power monitors | U205 INA229-Q1 on `5V_CM5`, U906 INA229-Q1 on `VIN_ORIN`, each with R 5 mΩ WSL2512R0050FEA (AEC-Q200) | `INA_CM5_CS_N` PG6, `INA_ORIN_CS_N` PG7; ALERT -> U402 GPA6/GPA7 |
| Orin USB0 mux (option, DNP) | U1215 TS3USB221A-Q1 (AEC part not verified): common `USB_ORIN_RECOVERY_P/N`, port 1 hub DN3, port 2 the CM5's USB3-1 USB 2.0 pair; S = `ORIN_USB_SEL` | expander |

**INA229-Q1 values** (SLYS024A Table 5-1: 1 CS, 2 MOSI, 3 ALERT, 4 MISO, 5 SCLK, 6 VS, 7 GND,
8 VBUS, 9 IN-, 10 IN+; common mode and VBUS to 85 V, VS 2.7-5.5 V): VS `3V3_MCU` 100 nF;
IN+ on the regulator side of the shunt, IN- on the load side, Kelvin to the shunt; VBUS to the
load side. Shunt range ±40.96 mV (ADCRANGE = 1) on 5 mΩ is 8.2 A full scale: `VIN_ORIN` 6 A
(0.18 W in the shunt, 30 mV drop), `5V_CM5` 3.4 A peak (58 mW, 17 mV). The ±40.96 mV range,
SHUNT_CAL equation and SPI mode 1 are from the full data sheet, not read here (only the
10-page summary): **not verified**. Firmware switches CPHA between the INA229s and the
expanders (mode 0,0). Shunts sit after each regulator's feedback point, so the regulator
still sets the module's voltage less the shunt drop.

**Pages:** taps on **12_7_Debug_Bridge**; Q808 on **08_1_CM5_Module**; Q920 on
**09_5_Orin_IO_Cameras**; U205 + shunt on **02_3_Rails_CM5**; U906 + shunt on
**09_1_Orin_BuckBoost**; U1215 on **12_6_USB_Debug**. **MCU pins:** PD0, PG9, PG6, PG7.

## 8. #578 CM5 wireless

**Purpose.** Wi-Fi/BT from the CM5's own radio; no LTE (user 2026-12-27). DV DO.2.2.1/
DO.2.2.2 (no wireless to the car between start and finish; tq #578; rule text not
re-checked here).

- **Module:** the wireless CM5 variant (ordering code CM5**1**xxxxx, e.g. CM5104032 = wireless,
  4 GB, 32 GB eMMC; code format from Raspberry Pi's product brief, **not verified**). Same
  footprint and pins: no schematic change for the radio itself.
- **Antenna:** the module's U.FL to an enclosure bulkhead by a pigtail, 2.4/5 GHz; Raspberry
  Pi's Antenna Kit is the antenna its modular approval lists (connector gender SMA vs RP-SMA
  not verified). Not on the PCB: a BOM line and an enclosure hole. Select the external
  antenna in `config.txt` (software).
- **Hardware interlock (proposed addition):** U801.89 `WL_nDisable` and U801.91
  `BT_nDisable` (open today, netlist) each driven by a 2V7002L open drain (Q806, Q807) from
  U403 GPA6 `WL_OFF` / GPA7 `BT_OFF`, 100k gate pull-downs: the MCU can hold both radios off
  from Go to Finished/Emergency, independent of the CM5's `rfkill`. Low disables the radio
  (CM4/CM5 datasheet behaviour, **not verified** against RP-008180-DS Table 4).
- **Page:** **08_1_CM5_Module**. **MCU pins:** none.

## 9. Status LEDs (user, 2026-12-27: "LEDs for basically as much as possible")

**Purpose.** Read the board's state by eye on the bench and in the pits. Information only:
no LED is a rules-required indicator, and none drives a safety net (P-4) or touches the
BSPD's comparators, latch or sensor supply (P-13). Every LED is fed from the domain it
reports, so an off domain stays unloaded and nothing back-powers it (P-10).
Part numbers marked * are not yet verified against their data sheets.

### 9a. Rails: one LED per rail (~33)

| Rail kind | Circuit | Rails |
|---|---|---|
| Regulator or eFuse with a PG/FAULT flag | 2V7002L-class N-FET*, gate on the flag (high = good), LED + R from the rail itself to the drain: on = in regulation, not merely present | `5V_MCU` (U202 PG), `3V3_NET`/`1V2_NET` (`PG_NET`, RESET_N), `5V_CM5` (`PG_CM5`), `3V3_NVME_CM5`, `VIN_ORIN` (`ORIN_PG`), `3V3_ORIN`, `1V2_GMSL`, `12V_AUX`, `LV_HU`/`LV_ORIN` (nPGD), `HOLDUP_MCU`, `LV_NET`, `GSS_PWR`, `VN_PWR`, `FRONT_PWR`, `LIDAR_PWR`, `POC_CAM0/1` (FAULT) |
| Low-voltage rail, no flag | LED + R from the rail, 1 mA | `3V3_MCU`, `5V_BSPD`, `SENS_5V_A/B`, `2V5_NET`, `3V3_CM5`, `5V_ORIN`, `1V8_GMSL`, `DAQ_VSUP`, `CM5_DAQ_VSUP` |
| 9-34 V rail | LED + 22k (0.3 mA at 9 V, 1.4 mA / 48 mW at 34 V), high-efficiency LED | `LV_PROT`, `LV_BSPD`, `ACT_PWR`, `VIN_MCU`, `HOLDUP_CM5` |
| No LED, on purpose | | `VREF_ADC`, `VDDA` (accuracy), `VCMP`, `BSPD_SENS_5V` (BSPD island, P-13) |

### 9b. Outputs (~12)
One LED per high-side output channel (U606-U609 TPS4H160B-Q1, TPS1H200A-Q1 loads), output to
GND through R: shows the channel is driven. Check against each part's off-state open-load
detection first: an LED to GND can look like a connected load*. Where it does, the LED goes on a
buffered copy of the channel's input instead.

### 9c. TX/RX activity (~14)
Each line through a Schmitt buffer (SN74LVC2G17-Q1, already on the BOM; high-impedance on the
signal, Ioff) into a retriggerable one-shot (74LVC1G123-Q100*, ~30 ms) so a single frame is a
visible blink. Lines: FDCAN1-3 TXD/RXD (6), MCU console TX/RX (2), Orin link TX/RX (2), CM5 and
Orin console taps (2), DAQ (TCAN4550 SPI CS as "DAQ activity", 1), expander/INA SPI CS (1).
Ethernet: the KSZ9477's per-port LED pins for link/activity (ports 1-4, and 6 to the CM5),
using Microchip's LED-on-strap-pin circuit so the straps still read correctly*.

### 9d. MCU and computers (~24)

| Group | LEDs | Driven by |
|---|---|---|
| MCU, firmware-independent | ALIVE: `WDT_KICK` into a one-shot (lit while kicks arrive); RESET (red): `NRST` low; `SAFE_EN` (watchdog permit) | hardware |
| MCU, firmware | heartbeat; mode: Manual / DV / Ready to drive / Emergency; fault; hold-up active; LV fault | LED driver (below) |
| Safety state as the MCU reads it | SDC closed, BSPD tripped, DSMS, TS active | LED driver |
| CM5 | power (`LED_nPWR`), activity (`LED_nACT`), NVMe activity (J801 `LED1#`): from the module; heartbeat (`CM5_HEARTBEAT` via buffer); boot state booting / up / failed (2-colour) from #577 | module, buffer, LED driver |
| Orin | NVMe activity (J902 `LED1#`); heartbeat (`ORIN_HEARTBEAT` via buffer); `ORIN_ATTN`; boot state booting / up / failed (2-colour) | module, buffer, LED driver |
| Network, cameras | GMSL link lock (MAX9296A LOCK), USB-C PD contract (TPS25730), bench-power active | part pins via buffer / LED driver |

**LED driver.** 3 x TLC6C598-Q1* (8-bit shift register, open-drain 40 V outputs, AEC-Q100) daisy-
chained on the expander SPI with a latch from U403's spare GPB7: 24 outputs, anodes on `5V_MCU`
(now 6 A, section 1/decision), not `3V3_MCU`, whose TLV767 is already at Tj 129 °C. Outputs
clear when the MCU resets (SRCLR on `NRST`), so firmware LEDs go dark and the hardware ones
(ALIVE off, RESET on) say why.

**Load and parts.** ~80 LEDs; about 60 mA typical spread over their domains, ~30 mA of it on
`5V_MCU`. Every LED 0603 with 1 mA-2 mA (high-efficiency parts, one green/red/amber/blue part
number each). **Placement:** rail and output LEDs next to their circuits, labelled (debug with
the lid off); MCU/computer/safety LEDs in one labelled row on the enclosure-facing edge with
light pipes, decided with the enclosure. **Pages:** new **02_5_Status_LEDs** (driver, MCU,
computer and safety LEDs), the rest on each circuit's own page. **MCU pins:** none.

## 10. MCU Ethernet: RMII to the switch's port 6 (user, 2026-12-27)

**Purpose.** The H723's 10/100 MAC on the vehicle network: PTP (IEEE 1588) time shared with
the switch, Orin, CM5 and LIDAR, so MCU events (pedals, SDC, faults, the fault log) carry the
same time base; MCU telemetry to the CM5 logger; firmware update path. P-7 still holds:
Ethernet is a request channel with counter/CRC/timeout, never a reset/boot/debug path; P-14:
losing the network domain never affects manual driving.

**Link.** RMII, 50 MHz reference from the switch (KSZ9477 port 6 in RMII mode, REFCLKO6*), MCU
MAC to switch port 6 MAC-to-MAC (no PHY, no magnetics). No MDIO: the switch stays managed on SPI.
Crossing (P-10): TX_EN/TXD0/TXD1 through an SN74LVC125A-Q1* on `3V3_NET` (switch side), REF_CLK/
CRS_DV/RXD0/RXD1 through an SN74LVC125A-Q1* on `3V3_MCU` (MCU side), OE tied on, Ioff both;
22R series at each driver. Layout: 50 Ω single-ended, matched ±5 mm, MCU and switch close.
`ETH_PPS_OUT` to a test point and an LED (PTP check).

**Pins** (DS13313 Table 8, AF11, read 2026-12-27; on top of section 0's allocation):

| Pin | Was (after section 0) | Becomes |
|---|---|---|
| PA1 | `ADC_APPS2` | `ETH_REF_CLK` |
| PA6 | `HS_CS_1` | `ADC_APPS2` (ADC12_INP3, still on ADC1 and ADC2) |
| PA7 | `HS_CS_2` | `ETH_CRS_DV` |
| PC4 | spare | `ETH_RXD0` |
| PC5 | `HS_CS_4` | `ETH_RXD1` |
| PB11 | `MCU_CONSOLE_RX` | `ETH_TX_EN` |
| PD9 | `EBS_VALVE_1` | `MCU_CONSOLE_RX` (USART3_RX, AF7) |
| PB1 | `HS_CS_3` | `EBS_VALVE_1` (plain GPIO, safety output stays on an MCU pin, P-4) |
| PG13 | `NET_SPI_SCK` | `ETH_TXD0` |
| PG12 | `NET_SPI_MISO` | `ETH_TXD1` |
| PG14 | `NET_SPI_MOSI` | `ADC_EXT_CS_N` (external ADC, below) |
| PG15 | `NET_SPI_CS` | unchanged: the switch moves onto SPI4 (the expander bus) with its own CS |
| PB0 | spare | `ORIN_ATTN` (EXTI0), moved off PC14 |
| PC14/PC15 | `ORIN_ATTN` / spare | LSE 32.768 kHz crystal + RTC (VBAT backup, extras item 2) |
| PG8 | spare | `ETH_PPS_OUT` (to TP/LED; drop if a spare pin is needed) |

**Consequences.**
- `HS_CS_1-4` (the TPS4H160 current-sense outputs) move to an external AEC SPI ADC* on SPI4
  (CS PG14), which also takes the board temperature sensors and the other current-sense
  outputs (extras items 3, 4). They are diagnostics, not Tier-1 (P-9 unaffected).
- The switch's SPI joins SPI4: its existing level-shift/Ioff parts (U1005-U1007) stay; its SDO
  buffer must be tri-stated while its CS is high so it cannot fight the expanders on MISO*.
  Firmware sets SPI4's mode/speed per device (switch up to its max, expanders 10 MHz).
- Spare MCU pins after this: none (PG8 if PPS is dropped). The spare-pin header (extras item
  10) takes expander pins and the spare ADC inputs.
- Verify the whole map in STM32CubeMX before drawing, as section 0 says.

## 11. External ADCs for the analog inputs (user, 2026-12-27)

**Decision.** The analog inputs leave the H723's internal ADCs for external SPI ADCs, as rev5
(ADS1018). Front ends unchanged (20.0k/16.2k divider = pull-down, 100 nF, BAT54S clamp, TP).

| ADC | Bus | Inputs |
|---|---|---|
| U5xx A | SPI5 (PF7 SCK, PF8 MISO, PF9 MOSI), CS PF6, MCU domain only | APPS1, BSE, `SENS_5V_A` (+ front brake pressure) |
| U5xx B | SPI5, own CS | APPS2, steering, `SENS_5V_B`, rear brake, EBS 1/2 |
| U5xx C | SPI5, own CS | LV sense, six spare analog inputs, (SDC senses: stay on MCU pins, see below) |
| diagnostics | SPI4 (section 10) | high-side current sense, board temperatures, board ID |

APPS1 and APPS2 are on different chips with different supplies: one failed ADC cannot corrupt
both. Requirements on the part: AEC-Q100, CRC on the SPI frame (or firmware readback checks),
simultaneous sampling of signal and supply or the sensor supply as the reference (ratiometric,
R-5), ≥ 1 kHz per channel, 16 bits. Candidates to check: ADS131M0x-Q1*, ADS1118-Q1*/ADS1018-Q1*.

**Pins freed:** PA0, PA2-PA6, PF3-PF5, PF11-PF14 (13; PA1 is `ETH_REF_CLK`); SPI5 + CS A take PF6-PF9 (the old spares, now on ADC C), CS B and C take 2 of the freed.
Net 11 MCU pins back. Use: restore section 0's slow moves that cost interrupts (power-good
lines back on EXTI pins), give the switch its own SPI again if wanted, and the spare header.
The SDC senses stay on the internal ADC (independent of the SPI ADCs, read-only, P-13).
Section 10's `ADC_APPS2` move (PA1 -> PA6) is void.

## 12. Telemetry radio on switch port 5 with 24 V passive PoE (user, 2026-12-27)

**Radio.** Ubiquiti Bullet AC (B-DB-AC / BulletAC-IP67), datasheet read 2026-12-27: Gigabit
Ethernet port; **24 V passive PoE, pairs 4,5 + and 7,8 return**; supply 24 VDC 0.3 A minimum;
max 8 W (B-DB-AC) / 7 W (IP67); -40 to 70 °C.

**Switch ports after this:** P1 CM5, P2 Orin, P3 OS1, P4 debug laptop (J1213, M12 X-coded),
**P5 telemetry radio (new)**, P6 MCU RMII (section 10), P7 unused (SGMII on the KSZ9477*; no
cheap use).

**Circuit (page 10_5_Telemetry_PoE, new; connector on 12).**
- P5 through PoE-rated magnetics with the line-side centre taps brought out (TG111-E001J24 is
  not rated for DC on the taps*; pick a 1000BASE-T PoE part, ≥ 0.5 A a tap).
- `POE_24V`: buck-boost from `LV_PROT` to 24.0 V (LV is 9-32 V, so both directions are needed),
  ≥ 0.5 A. Candidate: LM5176-Q1 (U902's part, reused) or a smaller 1 A buck-boost*.
- `POE_OUT`: TPS1H200A-Q1 eFuse, 0.5 A limit, IN on `EN_POE` (100k pull-down: off by default,
  P-3), FAULT to an expander input; status LED (section 9); TVS on the output.
- Injection: `POE_OUT` on the pair C centre tap (pins 4,5), GND return on pair D (pins 7,8),
  as the radio's spec; 1000BASE-T data still on all four pairs.
- Connector: new M12 X-coded 8-pin (as J1212/J1213; HARTING X-coding carries PoE*), Bob Smith
  termination on pairs A/B only, shell to `CHASSIS`.
- Power: up to 8 W + converter loss on `LV_PROT`; add to the power budget and U101's breaker.
- R-19: off-car telemetry one way, enforced in the CM5/switch config (VLAN/ACL), not hardware.

**Laptop access.** Ethernet: J1213 (P4) with an M12-X to RJ45 cable. USB: the debug USB-C
already reaches the CM5's USB boot port through the hub (#574); with the CM5 in USB device
mode (NCM/RNDIS gadget) the laptop gets a network link through the CM5 into the switch. That
is software only and works while the CM5 runs; a hardware USB-Ethernet NIC on the hub would
need a free switch port (none left after P5).

## 13. Part picks (2026-12-27, from product pages; datasheet pages still to cite when drawn)

| Use | Part | Notes |
|---|---|---|
| Pedal/analog ADCs (section 11) | **ADS7038-Q1** (WQFN-16 RTE, ADS7038QRTERQ1), one per sensor supply (user, 2026-12-27) | AEC-Q100 Grade 1, 8 ch, 12-bit, 1 MSPS, CRC. Reference = its AVDD: AVDD from `SENS_5V_A` (ADC A) / `SENS_5V_B` (ADC B), so 0-5 V sensor outputs read ratiometrically in hardware, no divider (the 36k pull-down stays for open-input detection). 1.2 mV/count. A: APPS1, BSE, front brake + spares; B: APPS2, steering, rear brake, EBS 1/2 + spares. Separate DVDD at 3.3 V to confirm in the datasheet. ADS131M04-Q1 (1.2 V) rejected by the user |
| Diagnostics ADC | **ADS7953-Q1** (TSSOP-38), 16 ch, 12-bit, 0-2.5/5 V | spare analog inputs (not ratiometric-critical), HS current senses, board ID |
| Fault log | **MB85RS4MTY** 4 Mbit SPI FRAM, Grade 1 | on SPI5 with the ADCs (MCU domain) |
| Board temperature | **TMP126-Q1** (SPI), x3 | SPI4 |
| Enclosure humidity | **HDC3020-Q1** (I2C) | needs an I2C: two of the 11 freed MCU pins |
| LED driver | **TLC6C598-Q1** (PW-16), x3 | pin is CLR (not SRCLR), 50 mA/output at 5 V, 40 V outputs |
| TX/RX one-shots | **74LVC1G123DP-Q100** (TSSOP8) | TI has no -Q1 '123 |
| RMII crossing | **SN74LVC125A-Q1** (PW-14) | Ioff to confirm in the datasheet |
| KSZ9477 | P6: RGMII / RMII with 50 MHz ref in/out option / MII; **P7: SGMII** | RMII clock pin name to confirm (DS00002392 §4.9) |
| 24 V PoE supply | **LM5176-Q1** (U902's part) | TPS55289-Q1 fails (22 V max out) |
| PoE magnetics | open | HALO TG1G-AE11NZ6NL candidate: DC on the centre taps not confirmed |
| LSE crystal | Abracon ABS07AIG-32.768KHZ (6 or 7 pF) | match to AN2867 when drawn |

## 14. Final MCU pin map (checked 2026-12-27)

Supersedes the pin tables in sections 0, 10 and 11. `tools/pinmap/changes.csv` lists every move
with the alternate function it needs; `tools/pinmap/check.py` checks each against ST's open pin
database (STM32_open_pin_data, `STM32H723ZGTx.xml`, the data CubeMX uses) and writes
`final.csv`: **no missing AF, no pin used twice**.

Changes from sections 0/10/11:
- **Ethernet TX on PB11/PB12/PB13** (ETH_TX_EN, ETH_TXD0, ETH_TXD1; all valid on the H723), not
  PG11-PG13: the switch **keeps SPI6 on PG12-PG15 unchanged**, so it never shares SPI4 with the
  expanders (section 10's MISO-sharing problem is gone). `RES_GO`/`RES_STOP_SENSE` move PB12/PB13 ->
  PF12/PF13 (freed by the external ADCs), keeping EXTI12/EXTI13.
- SPI4 (PE2/PE5/PE6): expanders (CS PG5), INA229s (PG6, PG7), diagnostics ADC ADS7953 (PA6),
  FRAM (PA4), TMP126 (PA5), TLC6C598 LED chain (latch PA3; its SER_OUT is not wired to MISO).
- SPI5 (PF7/PF8/PF9): the two ADS7038-Q1 pedal ADCs only (CS PF6, PF11), MCU domain only.
- I2C4 on PF14/PF15 for the HDC3020-Q1 humidity sensor; `IMU_SPI_CS` moves PF15 -> PF4.
- `LV_SENSE` stays on the internal ADC (PF3, ADC3_INP5).
- LSE crystal on PC14/PC15; `ORIN_ATTN` on PB0 (EXTI0).
- Spare: PA0, PF5 (spare header), PA2 used for a user button (polled).

EXTI lines shared by two interrupt inputs (pre-existing, for firmware): line 7 `BSPD_BRAKE_HIGH`
(PB7) / `TS_ACTIVE_SENSE` (PC7); line 8 `BSPD_FAULT` (PA8) / `BSPD_SENSOR_OK` (PB8); line 4
`DAQ_CANFD_INT` (PD4) / `SAFE_EN_RB` (PG4). Poll one of each pair or move it.

## Open questions (with a recommendation each)

1. **J1218 VBUS rating** (TE 2340901-1: 1.5 A a contact vs 5 A family figure). Recommend: get
   TE 108-115152; if under 5 A, cap U1213 at 3 A (ADCIN4 = 1) and run the Orin at 15 W on bench.
2. **Hub part.** TUSB4041I-Q1 (AEC, needs `1V1_DBG`, 12 x 12 mm) vs USB2514BT-I/M2 (not AEC,
   6 x 6 mm, 3.3 V only). Recommend TUSB4041I-Q1 (preference for AEC; its pins are verified here).
3. **`5V_MCU` load** rises to ~1.2 A of 1.5 A. Recommend: measure the hub and FT supply
   currents on the data sheets' tables before drawing; if over 1.3 A, feed `3V3_DBG` from its
   own LMR36015-Q1 off `VIN_MCU`.
4. **GLVMS with PD power on the car.** Recommend J1219 DNP on the car variant (Altium variant)
   and a label "bench only"; firmware also refuses to close the DV relay or enable inverters
   while `PD_SINK_EN_N` is low.
5. **Expander part.** Recommend MCP23S17-E/SSVAO; check TXE8116-Q1 (TI, SPI, AEC) only if
   stock of the VAO part is poor.
6. **Cross-domain open-drain flags** (U802, U903, U1101, U1102, U1104) pulled up to
   `3V3_MCU`. Recommend 100k pull-ups and checking each pin's rating with its part unpowered;
   if any is not rated, route that flag through an SN74LVC1G17-Q1 on its own domain.
7. **PhotoMOS off-capacitance** (AQY4C2PX not published) and no readback. Recommend asking
   Panasonic for Coff; accept ≤ 20 pF a line, else keep the DIP switches on FRONT/DAQ
   (5 Mbit/s) and use PhotoMOS on ACC/INV only.
8. **TPS25730 VIN_3V3 grounded permanently.** Recommend confirming on TI E2E or the EVM
   schematic; fallback tie VIN_3V3 to `PD_LDO_3V3`.
9. **Brake light rules and sensor.** Recommend reading FSAE 2027 T.3.3 and the DV supplement
   before drawing, and choosing the `BRAKE_PRESS_R` sensor so the 150k can be set.

## Conflicts with DESIGN.md (to fix there when drawn)

- **CAN termination:** DESIGN (The CAN buses, Termination row; Interfaces CAN note) says a
  DIP switch, "not an MCU-switched FET: it must not depend on firmware". #573 reverses this;
  Form B keeps the firmware-free default (terminated) but the bus now carries PhotoMOS
  capacitance.
- **#584 join point:** the tq says "OR'd into LV_IN ahead of U101". Ahead of U101 needs a
  second ideal diode in the car's 17.6 A path (≈ 2 W more) to stop back-feed out of `LV_IN`,
  and the SMBJ40A clamp (65.5 V) exceeds the LM74700-Q1's 65 V. Spec joins `LV_PROT` instead,
  plus `LV_BSPD` through D1208; U101's surge/OV/breaker then do not cover the PD path (the
  PD source and U1213/U1214 do).
- **#581:** tq title says SPI0 via SN74AXC4T774-Q1 to SPI4/SPI5; #582's firmware uses a UART
  for the Orin. Spec: UART5 + attention line; SPI4 goes to the expanders.
- **#574:** tq says USB2514B is AEC-Q100; it is not. P-7's netlist check names J4 and J5:
  NRST, BOOT0 and SWD now also reach U1207 (MCU domain debug bridge) and the TC2050 footprint.
  IF-57/58/59/60/61/65 and J1215/J1216/J1217 change; Connectors "Debug USB" and "Consoles".
- **MCU pins:** DESIGN "Why this part" says 15 spare (PB0, PC0, PC1, ...); the netlist has 4.
  The Decisions log's PG5-PG8, PC8/PC9/PC12, PD0, PG9/PG10, PF10, PE11 assignments move.
- **#576 "dedicated SPI":** only possible by moving `RTD_BUZZER`, `DV_ALERT_SOUND` and
  `LOWSIDE_1` off PE2/PE5/PE6 (every SPI peripheral's pins are taken today).
- **PC14** stays the LSE crystal (user wants the RTC); `ORIN_ATTN` is on PB0 (section 10).
- **MCU Ethernet** (section 10): DESIGN has the MAC unused and SPI6 for the switch; both change.
- **Firmware:** `LV_FAULT` is asserted on PD power (U101 UV with `LV_IN` absent).
