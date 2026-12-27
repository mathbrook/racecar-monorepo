# The vehicle computer board: high-level design

One board for the next car's computing: a safety MCU, a Raspberry Pi Compute Module 5 and an
NVIDIA Jetson Orin NX module, with the BSPD, the Ethernet switch, the camera deserializer, the
CAN FD transceivers, an IMU and the storage they need. It replaces the rev5 VCU
(`hardware/vcu/`, Teensy 4.1, with its BSPD), the Pi 5 car computer and the Orin NX devkit
(`software/os/readme.md`). A separate front node by the pedal box digitises the pedals and
front sensors and sends them here over CAN FD (tq #459 designs it; this document fixes its
interface).

Status: round 2 (tq #456). The MCU is chosen (STM32H723ZGT6) and drawn with its supply,
clock, debug and boot parts; the BSPD is drawn in full as a hardware island. The board
moves to Altium (`altium/`, started from scratch 2026-12-25): its MCU sheet (`04_MCU`) is
drawn (tq #507) from project-local libraries built from the datasheets
(`altium/datasheets/SOURCES.md`), and so are its power sheets (`01_Power_Input`, `02_Rails`,
tq #510) except the CM5's hold-up controller and the Orin's buck-boost ([Rails](#rails)),
the BSPD (`03_BSPD`, tq #514), the CAN buses (`07_CAN`, tq #515), the MCU's analog and
digital inputs (`05_MCU_Analog`) and the safety outputs with the watchdog
(`06_Safety_Outputs`, tq #516), and the two module sheets (`08_CM5`, `09_Orin`, tq #517:
[The CM5 domain](#the-cm5-domain-08_cm5), [The Orin domain](#the-orin-domain-09_orin)), with
the Orin's buck-boost but the CM5's hold-up controller still a placeholder, and the network
and camera sheets (`10_Ethernet`, `11_GMSL2`, tq #518: [The network](#the-network-10_ethernet),
[The camera](#the-camera-11_gmsl2)), the switch placed (tq #522) and the deserializer drawn
(tq #519; its footprint waits for Maxim's package outline). The connector sheet (`12_Connectors`, tq #520) is drawn: every off-board net
ends on an Amphenol AT/ATM, M12 X-coded, FAKRA, USB-C or header pin ([Connectors](#connectors)). The project is
hierarchical (net identifier scope Hierarchical, tq #521): the top sheet `00_Top` (D size) carries one sheet entry
per port and wires every cross-sheet net between them; power ports stay global. The KiCad sheets are the
reference until the Altium sheets catch up, then they go.

## Contents

- [Decided](#decided)
- [Decisions log](#decisions-log)
- [Requirements](#requirements)
- [Partitioning rules](#partitioning-rules)
- [Block diagram](#block-diagram)
- [The MCU](#the-mcu)
- [The BSPD](#the-bspd)
- [The CAN buses](#the-can-buses)
- [The MCU's analog and digital inputs](#the-mcus-analog-and-digital-inputs)
- [Safety outputs and the watchdog](#safety-outputs-and-the-watchdog)
- [The front node interface](#the-front-node-interface)
- [The CM5 domain (08_CM5)](#the-cm5-domain-08_cm5)
- [The Orin domain (09_Orin)](#the-orin-domain-09_orin)
- [The network (10_Ethernet)](#the-network-10_ethernet)
- [The camera (11_GMSL2)](#the-camera-11_gmsl2)
- [Interfaces](#interfaces)
- [Power](#power)
- [Ground speed](#ground-speed)
- [Connectors](#connectors)
- [Schematic sheets](#schematic-sheets)
- [Layout setup](#layout-setup)
- [Bring-up and HIL tests](#bring-up-and-hil-tests)
- [Open questions](#open-questions)

## Decided

The user (binding):

- **One board, three computers, by tier** (2026-12-25).
  - **MCU** (tier 1, the safety authority, replacing the Teensy 4.1): an **STM32H723ZGT6**
    ([The MCU](#the-mcu)).
  - **Raspberry Pi CM5** (tiers 3 and 6): vehicle control including torque vectoring
    (`pi_motor_torque_command`, 0x011), the logger, the update manager.
  - **Jetson Orin NX** (tiers 4 and 5): the autonomy stack and perception.
- **Partitioned inside the board.** The MCU's domain has its own regulator from the LV input
  and boots first. Only the MCU drives safety outputs (DV relay, EBS, inverter enables,
  steering enable). The modules reach the MCU over CAN or SPI, as requests it checks. The MCU
  has a watchdog over each module and controls its power and reset.
- **The Pi decides, the MCU executes** (2026-12-26). Every driving decision is the modules':
  vehicle control on the CM5, and on the Orin the autonomy stack's mission, its torque,
  steering and brakes, when a run is done (it asks for Finished) and when it must end (it asks
  for Emergency, `dv_abort`). The MCU is a thin safety executor: the watchdog on each module,
  the safety outputs, the hard bounds on every request (torque, steering), the rules' timings
  (DD.3.2.2's 5 s before Go, DD.3.2.3's 3 s hold) and the safety reactions that act whatever a
  module says (the remote stop, the DSMS, the mission switch, the EBS and DSB checks, the TS
  lost). A request that a rule conditions, it checks before acting: Finished only at a
  standstill (DO.1.1.1). `firmware/vcu/docs/driverless.md` "Who decides what" has the list.
- **The BSPD is on this board** (the motherboard approach), as a hardware island: discrete
  comparators and a latch, its own regulator, its trip opens the shutdown circuit directly.
  The MCU reads its state lines only (P-13, [The BSPD](#the-bspd)).
- **A front node by the pedal box** digitises APPS, BSE, brake pressures, load cells and the
  other front sensors (with its own IMU) and sends them here over CAN FD. It is the primary
  path for the pedals; the board keeps an analog pedal group as a fallback, fitted only if
  the front node is not used ([The front node interface](#the-front-node-interface)).
- **On the board:** an Ethernet switch with PTP (CM5, Orin, an OS1 LiDAR port, a debug port);
  a GMSL2 deserializer into the Orin's camera input (a ZED X class stereo camera); CAN FD
  transceivers for every bus; an IMU; NVMe for the Orin and storage for the logger; the
  VectorNav stays the primary INS, wired to the board over UART/SPI, its GNSS antenna
  outside.
- **Off the board, where physics puts them:** the BMS and ACU in the pack, the four DTI or AMK
  hub inverters at the motors, the front node at the pedals, strain-gauge amplifiers at the
  sensors, the steering actuator driver, the dash, the remote-stop receiver, the BSPD's
  current sensor (with its test coil and CS+/CS- jacks) in the accumulator, and the cameras
  and LiDAR where they see.
- **LV input 9-32 V**; the board sits **behind the firewall near the main hoop**, with
  **switchable termination on each bus**; **two pedal-sensor supplies**; a **hold-up on the
  CM5 domain**; the project is in **Altium** (`altium/`; was KiCad 10) ([Decisions log](#decisions-log)).

## Decisions log

| Date | Decision | Was |
|---|---|---|
| 2026-12-25 | One board for the MCU, the CM5 and the Orin NX; partitioned; GMSL2, IMU, CAN FD on board | round 1 |
| 2026-12-25 | MCU: STM32H7, single-core H72x/H73x class, LQFP; the part is chosen by pin budget: STM32H723ZGT6 (LQFP-144) | trade study |
| 2026-12-25 | On-chip 16-bit ADC replaces rev5's ADS1018; measurement stays ratiometric to the sensor supplies | R-4 open |
| 2026-12-25 | BSPD on this board, a hardware island (P-13), its own regulator, trips the SDC directly | Q3 (was: its own board) |
| 2026-12-25 | Q1: design for 9-32 V input | Q1 |
| 2026-12-25 | Q2: board behind the firewall near the main hoop; switchable termination on each bus | Q2 |
| 2026-12-25 | Q8: two pedal-sensor supplies | Q8 |
| 2026-12-25 | Q13: hold-up, a supercap on the CM5 domain, about 1 s to sync and unmount the logger | Q13 |
| 2026-12-25 | Q14: the project moves to KiCad 10 (nixpkgs 10.0.7) | Q14 |
| 2026-12-25 | Front node by the pedal box sends APPS/BSE over CAN FD with E2E protection; the board's analog pedal inputs become a fallback group | new |
| 2026-12-25 | Rules: FSAE Rules 2027 V1.0 (repo root, `FSAE_Rules_2027_V1.pdf`); the BSPD is EV.8.7 | round 1 cited the rules via `requirements.md` |
| 2026-12-25 | Q14 again: the board is drawn in Altium (Designer 25, the team's tool), started from scratch in `altium/`; the team's older boards are student work, used for interfaces only | KiCad 10 |
| 2026-12-25 | MCU sheet in Altium: HSE 25 MHz CL 10 pF (ABM8), IMU ASM330LHHX on SPI3, SWD on a 10-pin Cortex header (FTSH-105), VCAP pins tied; project-local libraries from the datasheets | KiCad sheet: 25 MHz, no IMU part, VCAP1/VCAP2 separate nets |
| 2026-12-25 | LV input in Altium: LM74930-Q1 with back-to-back 80 V FETs (reverse block, surge stopper clamping at 34 V, 16 A circuit breaker, UVLO 8 V), SMBJ40A + SMBJ28A back to back | "reverse polarity, surge, eFuse" |
| 2026-12-25 | DT.2.1: steering and brake actuator power comes in on its own input, `ACT_IN`, already switched by the GLVMS, DSMS, RES relay and EBS relay in the harness; the board only protects it (`ACT_PWR`) | EBS valves fed from `HS_LV` (LV_PROT) |
| 2026-12-25 | Rails: MCU domain LMR36015-Q1 5 V then TLV767-Q1 3.3 V; sensor supplies TPS7B4253-Q1 tracking `5V_MCU`; network LMR36015-Q1 3.3 V; CM5 LM61460-Q1 5 V/6 A from the hold-up bus; front node and VectorNav TPS1H200A-Q1, on by default | "buck", "LDO", "tracking LDO", "eFuse" |
| 2026-12-25 | The MCU domain's input is `LV_PROT` OR the CM5 hold-up bus (two Schottkys), so the MCU outlives an LV loss long enough to sequence the CM5's shutdown | MCU from `LV_PROT` only (it would die first and drop `EN_CM5`) |
| 2026-12-26 | BSPD in Altium (03_BSPD): LM2901B-Q1 comparators on `LV_PROT` (input range), sensor supply TPS7B4253-Q1 tracking `5V_BSPD`, persistence 0.31 s nominal / 0.455 s worst case, current trip 6.3 A nominal / 7.7 A worst case (DHAB S/133 ch1; 5 kW = 8.34 A at the 599 V full charge), brake 30 bar (Q18), SN74HCS74-Q1 latch cleared only at power-on, G5Q-1A4 relay (5 A 30 VDC), SN74LVC2G17-Q1 Schmitt Ioff state buffers | round 2: LM2901 on 5 V, 10 Ω sensor supply, CD4013, external reset button (IF-16), G5V-1 (1 A), 74LVC3G34/1G34, thresholds TBD |
| 2026-12-26 | BSPD current threshold sized at the maximum pack voltage (599.2 V, COSMX 140s or P50B 142s at full charge): 5 kW = 8.34 A; `VTH_I` 16.5k/18.7k, 6.3 A nominal, 7.7 A worst case | 7.4 A nominal / 8.9 A worst case against 9.31 A at the nominal 537 V |
| 2026-12-26 | CAN in Altium (07_CAN): TCAN1044AV-Q1 on FDCAN1-3 (one `CAN_STB`), TCAN4550-Q1 with a 40 MHz crystal for DAQ on SPI2 (VSUP from `LV_PROT` through a TPS7B4253-Q1 at 25.1 V), split termination 2 x 60.4 Ω + 4.7 nF behind a 2-pole sealed DIP switch per bus, ESD2CANFD36-Q1 on every bus, 1210CAN-513 chokes on ACC and INV only | "MCP2518FD class" SPI controller, 120 Ω terminator on a DIP switch |
| 2026-12-26 | The TCAN4550's VSUP comes through a TPS7B4253-Q1 set to 25.1 V (`DAQ_VSUP`), so it stays inside 5.5-30 V with `LV_PROT` up to the 34.2 V clamp | VSUP straight from `LV_PROT` (over 30 V above a 30 V input) |
| 2026-12-26 | Analog front ends in Altium (05_MCU_Analog): a passive divider per channel, 20.0k/16.2k 0.1 % (0.4475) for the 0-5 V sensors, 150k/10.0k for the SDC senses, 100 nF reservoir at the pin, SBAT54SLT1G clamp to `3V3_MCU` and GND; the divider is the T.4.2.3 pull-down. Digital inputs 33k/22k + BAT54S + 10 nF into SN74LVC2G17-Q1 | divide by 0.45 with a separate 100K pull-down; rev5's TLV9004 buffers and ADS1018 |
| 2026-12-26 | Safety outputs (06_Safety_Outputs): four TPS4H160B-Q1 quad high sides with current sense (INV_EN x4; EBS valves and STEER_EN on `ACT_PWR`; DV relay, RTD buzzer, alert; DSSI yellow and blue), NCV8406B low sides driven at 5 V | "high side" per output; rev5's ITS4100S (no current sense) |
| 2026-12-26 | P-6's watchdog: TPS3430-Q1 window watchdog (own oscillator, window 2.22-23.4 ms, SET pins hard-wired) clears an SN74HCS74-Q1 latch; its `SAFE_EN` gates every safety command line (and the low sides) through SN74AHCT08Q-Q1; only the MCU re-arms it (`WDT_ARM`), only while the watchdog is satisfied; power-on clear by RC | "an independent watchdog removes the safety outputs" |
| 2026-12-26 | `STEER_EN` is driven from `ACT_PWR` (DT.2.1); the DV relay coil, the DSSI and the alert stay on `LV_PROT` (DO.2.3.1a: the DV relay closes in Manual Mode with the DSMS off; the DSSI shows Emergency after the RES opens `ACT_PWR`) | `STEER_EN` supply unspecified |
| 2026-12-26 | MCU pins: `LV_FAULT` PG2, `WDT_ARM` PG3, `SAFE_EN_RB` PG4, `HS_DIAG_EN`/`HS_SEH`/`HS_SEL` PG5-PG7, `HS_FAULT` PG8, `HS_CS_1-4` PA6, PA7, PB1, PC5 (ADC12); 15 spare pins left | `LV_FAULT` unassigned; 26 spare |
| 2026-12-26 | Where 04_MCU's port already carries the interface's name, the connector-side net adds `_EXT` (`DV_RELAY_COIL_EXT`, `DSMS_SENSE_EXT`, ...); analog connector nets keep the interface names (`APPS1`) | the MCU pin and the connector shared the interface's name |
| 2026-12-26 | 08_CM5: CM5 on 2 x DF40C-100DS-0.4V(51) (1.5 mm stack; Amphenol 10164227-1001A1RLF is the CM5 datasheet's equivalent), GPIO bank at 3.3 V; logger NVMe on an M.2 key M socket (TE 1-2199230-6) with `3V3_NVME_CM5` from the hold-up bus (LM61460-Q1, enabled by the CM5's `PCIE_PWR_EN`); DAQ CAN FD on a TCAN4550-Q1 on SPI0 (VSUP 25.1 V from the hold-up bus, as 07); the MCU's SPI1 link with MISO through an SN74LVC2G17-Q1 (Ioff) on the CM5's 3.3 V | "CAN FD controller (SPI)", "NVMe, PCIe x1", no parts |
| 2026-12-26 | The MCU's CM5 lines: `CM5_RUN` (open drain) holds `PMIC_Enable` low, `CM5_SHUTDOWN_REQ` (open drain) pulses `PWR_Button` (the OS shuts down); `CM5_HEARTBEAT` on GPIO17 | "run and shutdown request" |
| 2026-12-26 | Time: the VectorNav's UART2 on the CM5's UART2 (GPIO4/5), its PPS on GPIO6 (pps-gpio); `LIDAR_SYNC` from the CM5 PHY's IEEE 1588 `SYNC_OUT` | IF-48, IF-53, IF-54 unassigned |
| 2026-12-26 | 09_Orin: `VIN_ORIN` 12 V 6 A from an LM5176-Q1 at 300 kHz (4.7 µH SRP1265A, 10 mΩ WSL2512, 4 x NVMFS6H836NL, 10 x 22 µF out), TI's SNVSB46B 8.2 example re-run for 8-34.2 V in | "4-switch buck-boost to 12 V", no values |
| 2026-12-26 | The Orin's control: `POWER_EN` = the LM5176's PGOOD AND not `SHUTDOWN_REQ*` (91k/47k from `VIN_ORIN`, two BAT54 to either low); the MCU's `ORIN_SYS_RESET` pulls `SYS_RESET*` through a 2V7002L, `ORIN_SHUTDOWN_REQ` presses `SLEEP/WAKE*` (the power key) through another; `FORCE_RECOVERY*` from a debug-connector button; heartbeat on `PCIE1_RST*` (3.3 V, used as a GPIO) | "power, reset" lines, no circuit |
| 2026-12-26 | The Orin's carrier rails: `3V3_ORIN` (LM61460-Q1, NVMe and I/O, enabled by `SYS_RESET*` per DS-10712 2.6.1) and `5V_ORIN` (TPS7B8150-Q1, the CAN transceiver's VCC and the `SLEEP/WAKE*` pull-up); NVMe x4 on PCIe C4 with 220 nF on the TX lanes; its DAQ transceiver a TCAN1044AV-Q1 | `3V3_ORIN`, `3V3_NVME_ORIN`, `1V8_ORIN` |
| 2026-12-26 | CM5 hold-up: D801 (NRVBS3100T3G, `LV_PROT` to `HOLDUP_CM5`) is a marked placeholder until the LTC3350's datasheet arrives; the bank stays 2 x 10 F 2.7 V in series | `HOLDUP_CM5` without a source |
| 2026-12-26 | CM5 hold-up drawn (tq #519): LTC3350 (U806), 2 x 10 F to 5.00 V, backup floor 1.2 V a cell, 22 W (the CM5 domain plus `VIN_MCU`) for 1.97 s; charger input 0.74 A (10 + 33 mΩ, Figure 3), RSNSC 4 mΩ (IPEAK 14.5 A), 500 kHz, 4.7 µH, NVMFS6H836NL x 4, PFI 8.59 V, backup VOUT 7.0 V; status and I2C to the CM5 | D801 placeholder; 17.5 W, 1.0 V floor, ~1 A charge |
| 2026-12-26 | Ethernet switch: Microchip KSZ9477STXI (five 10/100/1000BASE-T PHYs, IEEE 1588v2 E2E/P2P transparent clock, -40 to +85 °C, not AEC-Q100): every automotive switch (LAN937x, SJA1105/SJA1110, 88Q5xxx) has 100/1000BASE-T1 PHYs or bare xMII ports, and all four links here are 1000BASE-T (the OS1's standard port, the CM5's and the Orin's on-module PHYs), so they would need four external PHYs. P1 CM5, P2 Orin, P3 OS1, P4 debug, P5 spare | "Ethernet switch, PTP", `1V1_NET` |
| 2026-12-26 | Every link through a HALO TG111-E001J24LF 1CT:1CT transformer (-40 to +85 °C), the on-board CM5 and Orin links too (both modules' pins say "connect to transformer"); chip-side centre taps 100 nF each to GND (voltage-mode PHY, DS00002392C 7.2), on-board line side the same; LiDAR and debug line side Bob Smith 4 x 75R + 1 nF 2 kV to `CHASSIS`; no TVS (the TPD4E05U06-Q1 is held by the pin-table check) | no magnetics or ESD named |
| 2026-12-26 | The MCU manages the switch: SPI6 (PG13 SCK, PG14 MOSI, PG12 MISO, AF5), PG15 chip select, PG10 `NET_RESET` (Q1002 2V7002L on `RESET_N`), PG9 `NET_INT` (with `EN_LIDAR` PC13 and `PG_LIDAR` PF10, 7 MCU pins stay spare: PC14, PC15, PC0, PC1, PC4, PB0, PG1); MCU-to-switch lines through SN74LVC2G17-Q1 on `3V3_NET`, switch-to-MCU through one on `3V3_MCU` (Ioff, P-10). The switch forwards from reset with its strap defaults, so the network runs if the MCU never configures it; the MCU writes the PTP transparent-clock registers after each `EN_NET` | the CM5 or in-band management (IBA defaults to the unused port 7) |
| 2026-12-26 | PTP: the CM5 is grandmaster (its BCM54210PE timestamps; its clock disciplined by the VectorNav's PPS on GPIO6 and GNSS time on UART2), the switch an end-to-end transparent clock, the Orin, the OS1 (PTP/gPTP client) and the debug port follow; `LIDAR_SYNC` stays as the OS1's pulse fallback. Q5's recommendation, drawn | Q5 open |
| 2026-12-26 | Network rails: `1V2_NET` (switch core) from an LMR36015-Q1 on `LV_PROT` (100k/499k, 10 µH, 4 x 22 µF, the 3V3_NET block re-used), enabled by `PG_NET` so it follows `3V3_NET`, its PGOOD on `RESET_N`; `2V5_NET` (PHYs) from a TLV76701 on `3V3_NET` (21.5k/10.0k) | `1V1_NET` buck, no 2.5 V |
| 2026-12-26 | `LIDAR_PWR`: LM5060-Q1 + NVMFS6H836NL from `LV_PROT`, `EN_LIDAR` (PC13) and `PG_LIDAR` (PF10) on the MCU; VDS trip 3.32k x 16 µA = 53 mV (4.1 A minimum hot), latch-off, timer 68 nF (23 ms start-up, 12 ms over-current) | TPS16630 / TPS48110-Q1; the TPS1HB08-Q1 is held by the pin-table check |
| 2026-12-26 | Camera: the ZED X takes 6-30 V over the coax, 1.46 W typical (Stereolabs), and the ZED Link cards put 12 V on it, so `POC_CAM0/1` are `VIN_ORIN` (12 V) through TPS1H200A-Q1 high sides at 0.5 A, on while `3V3_ORIN` is up. Deserializer: the MAX9296A (two GMSL2 links, the ZED Link Mono's; the Duo and Quad use the MAX96712), not drawn: analog.com refuses scripted downloads | `POC_CAM` "buck, eFuse per link", `1V2_GMSL` |
| 2026-12-26 | Deserializer drawn (tq #519): U1103 MAX9296A from its 298-page data sheet (19-100424 Rev 0); link A to CSI-2 port A on `ORIN_CSI0/1` (4 lanes, CSI0 clock), link B to port B on `ORIN_CSI2/3`; CFG0 10.0k to GND (I2C, address 0x90), CFG1 10.0k to GND (coax, GMSL2, 6 Gbps); `VDD` and `VTERM` from `1V2_GMSL` (LMR36015-Q1 from `VIN_ORIN`, the `1V2_NET` block; the internal 1.0 V regulator, REG_ENABLE then REG_MNL), `VDD18` from `1V8_GMSL` (TLV76701 from `3V3_ORIN`), `VDDIO` `3V3_ORIN` (`CAM_I2C` is 3.3 V open drain); `PWDNB` pulled up, not driven by `CAM0_PWDN` | "deserializer core buck/LDO", `1V8_ORIN`, `PWDN` from `GMSL_PWDN` |
| 2026-12-26 | Orin re-check against DS-10712 v1.7, DG-10931 v1.5, DA-11434 v1.0 (Q19 closed): `MODULE_ID` pulled up (R925) with a legacy-module interlock on the buck-boost enable (D903); `POWER_EN` divider 49.9k/47k (4.7 V); `5V_ORIN` enabled by `3V3_ORIN`; `CAM0_PWDN`, `CSI1_CLK`, `CSI3_CLK` unused; socket footprint from TE 2309409 rev 6 | v0.1 drawing: `MODULE_ID` open, 91k (3.1 V), `5V_ORIN` on `VIN_ORIN`, no socket footprint |
| 2026-12-26 | Connectors (12_Connectors, tq #520): Amphenol Sine AT (13 A) and ATM (7.5 A) right-angle PCB receptacles, DT/DTM compatible, for every harness branch (PWR ATF13-4P, SDC ATF13-2P on its own, ACT ATF13-12PA, FRONT-A/B and REAR-A/B ATM13-12P keys A-D, ACC/COCKPIT/SENSORS-A/B ATM13-08P keys A-D); HARTING 21 03 381 4804 M12 X-coded for the OS1 and debug Ethernet; Rosenberger 59S2AA-400A5-Z twin FAKRA Z; GCT USB4105 USB-C for CM5 boot and Orin recovery; FTSH-105 console header | groups only; "M12 X-coded or an automotive Ethernet connector" |
| 2026-12-26 | `LV_IN` on two AT contacts, each with its own 10 A fuse in the harness (EV.7.6.3): 15.9 A worst case at 9 V | one pin "sized for ~13 A" |
| 2026-12-26 | INV and DAQ pass through the board (FRONT-A to REAR-A); the dash joins the front INV run in the harness; DAQ for the bench at REAR-A | INV on FRONT, REAR and COCKPIT; DAQ on DEBUG |
| 2026-12-26 | Telemetry USB VBUS: U1201 TPS1H200A-Q1 from `5V_CM5`, 0.5 A, DIAG_EN low (full protection, no diagnostics) | "the switch on 12_Connectors", no part |
| 2026-12-26 | Hold-up bulk (tq #522): C856 Chemi-Con HHXE630GRA151MJH0G 150 µF 63 V hybrid polymer, 16 mΩ, AEC-Q200, on `HOLDUP_CM5`; the 10 F automotive cells are not chosen: none meets 29 mΩ at end of life (Q26). U806, D802 (08) and U901 (09) get their library footprints by a per-part relink, not a project-wide Update From Libraries | "~150 µF polymer, part TBD" |
| 2026-12-26 | GMSL2 PoC filter (tq #522, Q21): Murata Bias-T M-3L-800-0 per link on 12_Connectors, 2 x LQW32FT2R2M0HL + LQW43FT180M0HL with 1.0k across it, 4.7 µF at the supply end; 800 mA against the 0.5 A limit; designed without ADI's PoC guide at the user's OK, validate on the bench (S-parameters / eye); `POC_CAM0/1` become ports | "PoC filter not drawn" |
| 2026-12-26 | U1001 KSZ9477STXI placed (tq #522, Q20 closed): symbol built with the pin-table check off once at the user's OK; TQFP-128 EP footprint IPC-7351B N from DS00002392C Figure 8-2; straps held by 10k pull-ups (SPI management, start switch, normal link-up, auto-negotiation, SYNCLKO high); ports 5-7 unused with No ERC; `GPIO_1` (1588 event) stays on TP1003, `LIDAR_SYNC` stays the CM5 PHY's `SYNC_OUT` | U1001 unplaced, `SW_*` labels and a note; "straps at their defaults, no resistors" |
| 2026-12-26 | Q26 closed (tq #540): hold-up cells C854/C855 are Eaton TVA1840-3R0606-R, 60 F 3.0 V, 13 mΩ, AEC-Q200 (ELX1087), 2 in series = 30 F at 2.5 V a cell; 26 mΩ at end of life meets the 29 mΩ limit; every other LTC3350 value unchanged; CCAP grows to 6 x 22 µF (C857, C858 added) for the lower cell ESR | 2 x 10 F, part open |
| 2026-12-26 | Q4: the DV relay goes on the board (drawing to follow) | Q4 (was: in the harness) |
| 2026-12-26 | Q6: the RES on discrete Go/E-stop lines plus its CANopen on FRONT, as drawn | Q6 |
| 2026-12-26 | Q7: hard-wired inverter enables as drawn; confirm the enable input in the DTI manual later | Q7 |
| 2026-12-26 | Q9: the EBS sensors and actuators wait on the brake-system design; the generic valve drivers and pressure inputs stay | Q9 |
| 2026-12-26 | Q11: no 4th CAN (what that changes is open, Q11) | Q11 |
| 2026-12-26 | Q12: accept the 69 W typical / 128 W peak LV budget | Q12 |
| 2026-12-26 | Layout: 6 layers, controlled impedance (PCIe, USB, Ethernet 100 Ω differential, CSI-2, 50 Ω coax); fab rules from JLCPCB's and/or PCBWay's published capabilities at layout; starting outline from the enclosure envelope in `analysis/kmslap/chassis` (rev 2), provisional ([Layout setup](#layout-setup)) | none |
| 2026-12-26 | Q16/Q18: the BSPD's brake sensor is a Honeywell MLH100BST06A (0-100 bar, 0.5-4.5 V ratiometric, DTM04-3P); `VTH_P` stays at 29.8 bar | sensor TBD |
| 2026-12-26 | Q22/Q24 closed: TPD4E05U06-Q1 ESD arrays, D1003-D1006 on the switch side of T1003/T1004, D1201-D1205 at J1210, J1215-J1217 | not fitted |
| 2026-12-26 | Q17 settled (tq #558): the BSPD island (U201, U306, `VCMP`) runs from `LV_BSPD`, taken from `LV_IN` upstream of U101's switch through F101 (SF-1206F100-2, 1 A 63 V), D105 (NRVBS3100T3G), R119 10 Ω (CRCW2512-HP) and D106 (SMBJ33A), so no U101 retry, UVLO or breaker trip power-cycles the latch; only a real GLV power cycle (the GLVMS) clears it. U101 latch-off: R120 100k across C110 (SNOSDF6 7.3.5) | `5V_BSPD`, `BSPD_SENS_5V`, `VCMP` from `LV_PROT`; U101 auto-retry every 1.5 s |
| 2026-12-26 | EV.8.9.2a, accepted interpretation (user, tq #558): after the GLVMS opens, the hold-up may keep the MCU and CM5 domains alive (about 1 s for the unmount, 2 s at most) because that held-up domain is internal to the board, powers no GLV circuit outside it and can enable nothing; enforced in hardware (paths below) and the MCU switches it off when done (`HOLDUP_EN`) | an MCU-held cut-off switch, or no rule |
| 2026-12-26 | Hold-up hygiene (tq #558): U208 TPS1H200A-Q1 (1.0 A) in the D202 leg and Q805/R844/D803 pulling the LTC3350's OUTFB to INTVCC, both on `HOLDUP_EN` (PC1, R220 100k pull-down): with the line low the step-up and the output ideal diode are off (LTC3350 Rev. D, OUTFB pin) and `VIN_MCU` has no hold-up leg. USB telemetry VBUS gated by "LV present" (D1206/D1207, R1212-R1214) | D202 straight from `HOLDUP_CM5`; the step-up always armed |
| 2026-12-26 | P-10 (tq #558): `VN_UART2_RX` and `VN_SYNC_OUT` through U807 SN74LVC2G17-Q1 on `3V3_CM5` | 100R/1k straight into the CM5's GPIO |
| 2026-12-26 | `POWER_EN` level (tq #558): `ORIN_PG` pulled up from `VIN_ORIN` (R910 15k) and divided for the MCU (R911 10k, R930 10k): 6.86 V at PGOOD (8.5 V rated), 3.43 V at PC12, so D901 stays off and `POWER_EN` is the divider's 4.69 V | 10k to `3V3_MCU`: D901 clamped `POWER_EN` near 3.85 V against a 3.75 V VIH |
| 2026-12-26 | An MCU reset clears `SAFE_EN`: D1 BAT54H from `WDT_CLR_N` to NRST (tq #558) | only the watchdog and the power-on RC cleared U602 |
| 2026-12-26 | P-1 eFuses (tq #558): U209 TPS1H200A-Q1 1.5 A (`LV_NET`, U206 and U1002, on `EN_NET`); U106 LM5060-Q1 + Q103, 4.1 A minimum (`LV_HU`, U806); U107 LM5060-Q1 + Q104, R127 5.62k, 8.2 A minimum (`LV_ORIN`, U902); U106/U107 always on from `3V3_MCU`, latch-off after 12 ms | module domains straight on `LV_PROT` |
| 2026-12-26 | Orin console (tq #558): U1203/U1204 SN74AXC1T45-Q1 between the module's 1.8 V UART2 (`1V8_GMSL`) and J1217 at 3.3 V (`3V3_ORIN`); D1202's ESD now on the 3.3 V side; IF-60 is 3.3 V | 1.8 V on J1217 |
| 2026-12-26 | Breaker (tq #558): R110 23.2k: 25.8 A nominal, 19.1-32.7 A over the OCP threshold, gain and offset spread, against 17.6 A worst case at 9 V; short-circuit trip raised to 40 mV (R121 1.82k in ISCP, 34.7-43.8 A) so it stays above the breaker | 16 A, under the 17 A worst case |
| 2026-12-26 | VectorNav UART1 (tq #558): the VN-300 Rugged's serial 1 is RS-232 (UM005 2.2.2), so U1205 MAX3232E-Q1 on `3V3_MCU` with R1209/R1210 100R on the logic side; its bus pins carry ±8 kV IEC ESD | MCU USART2 straight to J1211 |
| 2026-12-26 | Inverter enables at most 12 V (tq #558): U606 on `12V_AUX`, a new LMR36015-Q1 buck (U105, 100k/9.09k, 22 µH, 3 x 10 µF 50 V) from `LV_PROT`, under the DTI's 28 V | U606 on `LV_PROT`, up to 34.2 V |
| 2026-12-26 | Sensor-LDO outputs (C216/C249, C220/C250, C317/C320) 2 x 10 µF 50 V X7R 1210; WDT_KICK 100k pull-down (R652); Y801 pin 4 to GND; every resistor on a RESC footprint (IPC-7351B N from the Vishay CRCW outlines: RESC1005X40N, RESC1608X50N, RESC3216X60N, RESC6332X70N) (tq #558) | one 10 µF 16 V 1206; WDI floating at reset; Y801-4 open; CAPC footprints |
| 2026-12-26 | Ground speed (tq #558): OmniPreSense OPS243-A-CW-R2 24 GHz Doppler radar, RS-232, on the chassis floor near the CG looking forward and down; to the motherboard on J1209 (COCKPIT) pins 5-8, `GSS_PWR` from `12V_AUX` through U104 TPS1H200A-Q1 (0.5 A), data through U1205's second channel to the MCU's UART9 (PD14 RX, PG1 TX); `INV_EN_FR` moved to PC0, `HOLDUP_EN` on PC1 ([Ground speed](#ground-speed)) | none (VectorNav only) |
| 2026-12-26 | ERC clean after the review fixes (tq #558): `1V8_GMSL` on 11_GMSL2 and `3V3_MCU` at R925 on 09_Orin are power ports (net labels stay on their sheet in this hierarchical project, so each had made a second net of the same name, and R925 a one-pin net); U105's No ERC markers back on its NC and PG pins; resistor instance descriptions match the library's RESC footprints. ERC: 0 errors, 258 warnings in three expected classes: "possible connection problems" (162, the MCU's and modules' GPIOs are IO pins meeting directional ports or pins), "no driving source" (84, inputs driven only through resistors, dividers or connector pins, which are passive) and "duplicate ports" (12, Q24's second ports on 12_Connectors) | net labels for `1V8_GMSL` on 11 and `3V3_MCU` on 09 |
| 2026-12-26 | Q25: the OS1's sync input through a 5 V buffer (U1202 SN74AHCT08Q-Q1, R1208 100R) as `LIDAR_SYNC_OS1`; power and ground at J1210 as drawn | 3.3 V `LIDAR_SYNC` straight to the connector |
| 2026-12-27 | `5V_MCU` on an LM61460-Q1 (6 A), the `5V_CM5` design, instead of the LMR36015-Q1 (1.5 A): headroom for step 4 (hub, FT4232, LEDs, ADCs) (the user) | "buck" |
| 2026-12-27 | Schematic re-flow (tq #571), the user's decision: net identifier scope stays Hierarchical; pages on B size (Tabloid 17 x 11 in, `KSU_Sheet_B.SchDot`), text at least 10 pt; each interface's inter-sheet signals bundled in one Altium signal harness (harness connectors, harness entries on the sheet symbols, definitions generated by Altium); rails stay power ports; a block with several pages keeps its old sheet as a block sheet holding its pages' sheet symbols. Blocks re-flow one at a time with the netlist compared against the pre-re-flow export (pin sets and names). Harness members also carry their harness name, so ERC adds the warning class "nets with multiple names" (one per harness member, e.g. 8 for `MCU_SWD` and `MCU_IMU`) | D-size sheets, every cross-sheet net a wire on 00_Top; Letter pages or Flat scope proposed |
| 2026-12-27 | MCU block harnesses (tq #571): one harness per interface on `MCU GPIO` (15, named by interface, so the other blocks reuse the same harness types when `00_Top` is re-flowed); the MCU's ports A to G stay on one page because each port bank mixes interfaces; J5's comment is `BOOT0 jumper` | only `MCU_SWD` and `MCU_IMU` harnessed, 100 single sheet entries |
| 2026-12-27 | `GSS_PWR` reaches J1209-6 (tq #571): 12_Connectors had it as a net label, which in this hierarchical project never joined U104's `GSS_PWR` power port on the power sheet, so the radar's 12 V stopped at the board; now a power port on both. Found by ERC (duplicate nets) during the power re-flow; the name-based netlist comparison cannot see two nets of one name, so ERC's duplicate-net check is the guard | `GSS_PWR` a label on 12_Connectors |
| 2026-12-27 | Board location (user): behind the firewall by the main hoop in its own GLV enclosure, not in the rear box with the inverters: TS/GLV segregation stays between enclosures, the Orin's heat and the GMSL2/Ethernet/CAN FD stay away from the SiC inverters, and the debug ports stay reachable; costs about 1 m more to the inverters, accumulator and actuator loads. `analysis/kmslap/chassis/packaging.py` (rev 2, rear box) to follow (tq #585) | Q2 (2026-12-25) said behind the firewall; packaging rev 2 had the rear box |
| 2026-12-27 | `VIN_MCU` OR-ing by two LM74700-Q1 ideal-diode controllers with NVMFS6H836NL FETs (the input FET's part), replacing the Schottkys (user: "use a real dedicated chip"); about 6 mV drop at 1 A instead of 0.4 V | D201/D202 NRVBS3100T3G |

Round 2 also chose, within those decisions (each can be revisited): the front node on its
own CAN FD bus on a native FDCAN, the DAQ bus on an SPI CAN FD controller; the BSPD's own
brake-pressure sensor near the board (Q16); the VREFBUF as the ADC reference. The Altium
MCU sheet chose: the 25 MHz HSE with CL 10 pF (gm margin), the ASM330LHHX IMU, the 10-pin
Cortex SWD header, VCAP pins tied ([The MCU](#the-mcu)).

## Requirements

Each requirement cites where it comes from. "FSAE" is the Formula SAE Rules 2027 V1.0
(`FSAE_Rules_2027_V1.pdf` in the repo root; `firmware/vcu/docs/requirements.md` paraphrases
the parts the firmware owns). "DV" is the FSAE Driverless Supplement 2026 as
`sim/AUTONOMY.md` ("The rules") digests it. The rulebooks are the authority.

### Pedals and the brake (tier 1)

| ID | Requirement | Source |
|---|---|---|
| R-1 | APPS and BSE reach the MCU from the front node over CAN FD (primary), or as analog inputs on the board (fallback, fitted only without the front node). Analog inputs have a pull-down (the input divider, 36.2 kΩ) so an open circuit reads out of range. | FSAE T.4.2.8, T.4.3.3 (analog or a digital bus such as CAN); T.4.2.3, T.4.2.10; rev5 R46/R50 100K |
| R-2 | Analog: open, shorted to ground, to the sensor supply and to GLV all read out of range; an input survives a short to GLV (up to 32 V, R-35) indefinitely. Digital: sensor failure, out-of-range signals, message corruption, message loss and timeouts are each detected. | FSAE T.4.2.9-11, T.4.3.3-5; `renode/test_pedals_hil.py` faults |
| R-3 | APPS, BSE and steering angle reach the MCU with no module (CM5, Orin) in the path: directly, or over the front node's private bus. The MCU runs all plausibility logic. | Decided (tier 1); FSAE T.4.2.4-5, EV.4.7 |
| R-4 | Resolution at least rev5's: 12 bits over the APPS' 0-4.096 V (2 mV a count, the ADS1018's ±4.096 V range). The H723's 16-bit ADC gives this with margin. | `firmware/vcu/docs/hardware.md`, `parameters.hpp` |
| R-5 | Every pedal reading is ratiometric to its sensor supply, which is measured (a supply droop is not a pedal movement). | Design rule, from R-2's short-to-supply case |
| R-6 | Brake line pressure inputs: the DV start needs "brakes engaged" (the DSB holding pressure), EV.4.7.1 needs "the mechanical brakes engaged". | DV DT.3.1.3, `driverless.hpp` `Inputs::brakes_engaged`; FSAE EV.4.7.1 |
| R-38 | A digital pedal link: each frame carries a counter and a CRC, and a deadline; a bad, stale or missing frame is an implausibility (torque to 0 at once, latched as today), well inside the 100 ms of T.4.2.5/T.4.3.3. A BSE failure stops motor power immediately. The BSE's failure modes, detection and tests are written up (the ETC Systems Form). | FSAE T.4.2.11b, T.4.3.5a-c, T.4.2.5, T.4.3.3 |

### Shutdown circuit, BSPD, activation

| ID | Requirement | Source |
|---|---|---|
| R-7 | The MCU reads the shutdown circuit at two points: either side of the BSPD's contacts (rev5 `SDC_NO`, `SDC_COMMON`). | `hardware.md` (Teensy A0/A1), `vcu_board_readings_one` |
| R-8 | The BSPD is a standalone, non-programmable circuit on this board. It opens the shutdown circuit when hard braking and a TS current of 5 kW at nominal pack voltage exist together for more than 0.5 s, and on an open or short circuit in any sensor input. Its part of the SDC is normally open and independent of the BMS's and IMD's, with no path to feed power into the SDC. The MCU only reads its state. | FSAE EV.8.7.1-3, EV.8.1.4-5 |
| R-39 | The BSPD can be tested at Electrical Technical Inspection without power to the motors: a wire or coil through the BSPD's current sensor, fed from two 4 mm shrouded banana jacks, not red and not black, labelled CS+ and CS-, reachable on the vehicle or on an adaptor harness. | FSAE EV.8.7.4-6 |
| R-40 | Once the BSPD opens the SDC, the TS stays off until a person directly at the vehicle resets it; the driver cannot reactivate it; the shutdown buttons and TSMS cannot close it. | FSAE EV.8.2.3 |
| R-9 | The Ready to Drive sound: a driven buzzer, 1-3 s, 80 dBA (the buzzer's). | FSAE EV.10.7.2; rev5 `RTD_Buzz_EN` high side, J1.26 |
| R-10 | The Ready to Move light stays hard-wired: no output from this board drives it. | FSAE EV.6.2 (`requirements.md`) |
| R-11 | Two low-side outputs (cooling pumps or fans), as rev5. | `hardware.md` `LOWSide1/2` (J1.13, J1.25) |

### Driverless hardware (tier 1, the MCU's)

| ID | Requirement | Source |
|---|---|---|
| R-12 | Drive the Driverless System relay in the shutdown circuit: normally open, closed only in Driverless Mode once the brakes hold pressure. Opening it is how the MCU stops the car. | DV DT.4, DO.2.3; `firmware/vcu/docs/driverless.md`; `driverless.hpp` `Outputs::close_relay` |
| R-13 | Read the DSMS. With it off the Driverless System can't steer, brake or drive; sensors and computers may keep running. | DV DT.1.1.3; `Inputs::dsms_on` |
| R-14 | Read the remote stop: Go, and Stop having opened the circuit. | DV DT.3.3, DD.3.2.2; `Inputs::go`, `Inputs::remote_stop` |
| R-15 | Read the EBS (armed, activated) and support its startup check. The EBS brakes on a DSB fault or a loss of power, decelerating within 200 ms of the circuit opening. | DV DT.3.1.3, DT.3.2; `Inputs::ebs` |
| R-16 | Steering may actuate only when ready to drive: the MCU gates the steering actuator's enable. | DV DT.2.2.2; `vcu_dv_actuators` (0x0D0) |
| R-17 | Driverless System Status Indicators (the 2027 supplement's DSSI, was ASSI: three indicators, yellow and blue, steady and flashing) and the Emergency alert sound (1-5 Hz, 8-10 s, 80-90 dBA). | DV 2027 DT.1.3, DO.1.1.3, DT.1.4.2; `Outputs::light`, `Outputs::alert_sound` |
| R-18 | The mission is chosen on the car, never from an external device, and shown on the car. | DV DO.1.2.2, DO.1.4; `sim/AUTONOMY.md` "Driving the car" (the dash sends it) |
| R-19 | During a run only the remote stop may send to the car; telemetry off the car is one way. | DV DO.2.2 |

### Torque and the inverters

| ID | Requirement | Source |
|---|---|---|
| R-20 | Only the MCU commands the inverters; the modules' torque is a request the MCU bounds. Control may only lower the driver's torque. | FSAE EV.3.1.3; `firmware/vcu/docs/pi-supervisor.md` |
| R-21 | A hard-wired enable per inverter, driven only by the MCU; disabled whenever the MCU isn't in Ready to Drive. | Decided (inverter enable is a safety output); FSAE EV.10.6.1 |
| R-22 | The MCU needs ground speed for the regen floor (no regen at 0-5 km/h) and traction control, so it reads the INS itself, not through a module. | FSAE EV.3.3.3; `docs/traction-control.md` (VectorNav 0x1F7) |
| R-23 | The MCU keeps the power limit on the inverters' DC V and I (80 kW). | FSAE EV.3.3.1; `requirements.md` |

### Buses, network, sensors

| ID | Requirement | Source |
|---|---|---|
| R-24 | Four CAN buses: ACC (500 kbit/s, the ACU, precharge, BMS, charger), INV (500 kbit/s, the inverters and the dash), DAQ (1 Mbit/s, the car computer, sensor nodes, OTA) as today, and FRONT (CAN FD, the MCU and the front node only). The MCU is on all four and forwards between them. | `protocols/can/spec/cars.toml`; front node (2026-12-25) |
| R-25 | Every transceiver is CAN FD capable: the next car's buses are FD, except classic-only vendor devices' (the Cascadia, the inverter bus). | `protocols/DESIGN.md` "Buses: classic CAN now, CAN FD on the next car" |
| R-26 | Module requests to the MCU keep today's frames: `pi_torque_command` 0x010, `pi_motor_torque_command` 0x011, `dv_drive_command` 0x012, each with a counter and CRC, checked by the MCU. | `pi-supervisor.md`, `driverless.md` |
| R-27 | Firmware updates for the MCU stay over CAN, signed (the update manager on the CM5 sends them). | `firmware/vcu/README.md` (OTA over CAN), `lib/ota` |
| R-28 | Ethernet with PTP between the CM5, the Orin, the LiDAR and a debug port; the car network's addressing as today (192.168.1.0/24). | Decided; `software/os/modules/car-computer.nix` |
| R-29 | The VectorNav over UART (115200 from the factory) or SPI; its time feeds the logger's clock. | `software/os/modules/vectornav.nix`; `car-computer.nix` `clockFromVectornav` |
| R-30 | A GMSL2 camera input for a ZED X class stereo camera, into the Orin's CSI. | Decided; `sim/AUTONOMY.md` "Sensors" |
| R-31 | An Ouster OS1 (64 or 128 channel) on Ethernet: power and a gigabit port. | `sim/AUTONOMY.md` "Sensors" |
| R-32 | The telemetry link is a Ubiquiti Bullet AC on the vehicle network (gigabit Ethernet, 24 V passive PoE from this board): the Foxglove/telemetry stack broadcasts over it. Required. | The user, 2026-12-27; step-4 spec section 12 |
| R-32a | An auxiliary USB host port on SENSORS (`USB_TELEMETRY` on J1210; was the XBee rule in `car-computer.nix`): general purpose, not a requirement for any radio. | The user, 2026-12-27 |
| R-33 | Storage: NVMe for the Orin (its root today), storage for the logger's MCAP recordings, offloaded over Ethernet. | `software/os/readme.md` (`orin-nx` on NVMe); `data_offload_app.nix` |
| R-34 | An IMU on the board. | Decided |

### Everything else

| ID | Requirement | Source |
|---|---|---|
| R-35 | Runs from the car's LV (GLV) system, 9-32 V, and reports its own input voltage (`ERR_LOW_VOLTAGE`). | `firmware/vcu/include/vcu.hpp`; Q1 decided |
| R-36 | Every computer can be flashed and debugged on the bench without taking the board out: MCU SWD, CM5 USB boot, Orin USB recovery, a console UART each. | Bring-up below |
| R-37 | Hardware-in-the-loop: the board's real connectors run against the big sim. | tq #458 |
| R-41 | On a sudden LV loss the logger syncs and unmounts its storage: about 1 s of hold-up on the CM5 domain. | Q13 decided |

## Partitioning rules

The split they serve: the Pi decides, the MCU executes. The modules make every driving
decision and send it as a request; the MCU checks it, bounds it and acts on it, and keeps only
what must work whatever the modules do (the watchdogs, the safety outputs, the rules' timings
and safety reactions). Nothing below gives a module a path to a safety output except through a
request the MCU checks.

Each rule is a requirement with its test. "Safety outputs" are: the DV relay drive, the EBS
outputs, the four inverter enables, the steering enable (IF-28 to IF-35 below). The BSPD's
relay is not a safety output of the MCU's: it belongs to the BSPD alone (P-13).

| ID | Rule | How it's tested |
|---|---|---|
| P-1 | The MCU domain's regulator takes the LV input upstream of every module domain's switch. Nothing in another domain can pull it down: each module domain's input has its own current-limited switch (U209 `LV_NET`, U106 `LV_HU`, U107 `LV_ORIN`), so a shorted domain trips its eFuse, not U101. | Bench: short each module domain's input to ground (current-limited supply); the MCU domain stays in regulation and the MCU keeps sending on all four buses. |
| P-2 | The MCU domain comes up first and on its own: no enable pin, no sequencer input from any other domain. | Bench: scope LV_IN, the MCU's 3.3 V and reset, and each domain's enable at power-on, 20 times; the MCU is out of reset before any other domain is enabled. |
| P-3 | Every module domain (network, CM5, Orin) is switched by the MCU, and off by default: its enable is pulled to off, and held off while the MCU is in reset. So is the hold-up's output (`HOLDUP_EN`, R220 pull-down): with the MCU in reset the LTC3350 can't boost and `VIN_MCU` has no hold-up leg. | Bench: hold the MCU in reset; no module domain powers up. Netlist check: each domain switch's enable has one driver, an MCU pin. |
| P-4 | Only MCU pins drive safety outputs. No net from a module, the switch or the deserializer reaches a safety output's driver. | Netlist check (scripted on the exported netlist): every safety output's driver input traces to an MCU-domain net only. |
| P-5 | Safety outputs are safe with the MCU unpowered, in reset or with its pins floating: DV relay open, EBS de-energised, inverters disabled, steering disabled. | Bench: for each state (MCU unpowered, in reset, mid-flash), measure every safety output. |
| P-6 | An independent watchdog (its own oscillator, not the MCU's: U601 TPS3430-Q1, [Safety outputs and the watchdog](#safety-outputs-and-the-watchdog)) removes the safety outputs if the MCU stops kicking it (`WDT_KICK`). The H723's own IWDG and WWDG reset the MCU besides. | Bench: halt the MCU in the debugger; every safety output goes safe within the watchdog's window. |
| P-7 | The modules reach the MCU only by request: CAN (today's frames, R-26) or SPI with the same checks (counter, CRC, timeout). No module pin is an MCU reset, boot or debug pin. | Netlist check: NRST, BOOT0 and SWD reach only the debug connector (J4), the BOOT0 jumper (J5) and the MCU domain. HIL: garbage and stale frames (as `renode/test_pi_supervisor_hil.py`). |
| P-8 | The MCU watches each module: a heartbeat, and the request stream's freshness. On loss it falls back to local control (as today), then resets the module, then power-cycles it. | HIL: kill the CM5's controller, hang the Orin (stop its heartbeat); the MCU falls back within 30 ms (`PI_COMMAND_TIMEOUT_MS`), resets, then power-cycles, and reports each step. |
| P-9 | Tier-1 inputs (APPS, BSE, steering angle, brake and EBS pressure, SDC sense, BSPD state, DSMS, remote stop) reach the MCU only: on its own pins, or on the FRONT bus, which only the MCU and the front node are on. The modules get them from the MCU's frames. | Netlist check: these nets reach the MCU's ADC/GPIO/FDCAN3 and nothing in another domain. |
| P-10 | A powered-off domain neither loads nor back-powers a powered one: signals between domains go through parts rated for it (Ioff, or isolation). | Bench: each domain off in turn, the others on; measure the off domain's rails (under 0.3 V) and check every crossing signal still works. |
| P-11 | A module's CAN transceiver is in the module's domain; unpowered, it leaves the bus recessive and unloaded. The MCU's transceivers (and the DAQ bus's SPI controller) are in the MCU domain. | Bench: power off the CM5 and Orin domains with traffic on DAQ; no error frames, the MCU's DAQ traffic continues. |
| P-12 | A module's brownout or crash never resets the MCU, and vice versa only by the MCU's choice. | Bench: brown out each module domain (sag its rail); the MCU's reset line doesn't move. |
| P-13 | **The BSPD is a hardware island.** No MCU or module net reaches the BSPD's comparators, latch, relay driver or the SDC contacts, except the read-only state lines (through 5 V-tolerant Ioff buffers powered by the MCU domain) and the MCU's high-impedance SDC senses. The BSPD's regulator takes `LV_PROT` directly, with no enable from anything. | Bench: halt the MCU in the debugger (or hold it in reset), turn every module domain off; drive the current sensor input (the CS+/CS- test, R-39) and the BSPD brake input: the SDC opens within 0.5 s and stays open; repeat with each sensor input open and shorted. Netlist check: every net on the BSPD sheet except `LV_PROT`, `GND`, the sensor inputs, `5V_BSPD`, `3V3_MCU` (the buffers' supply), `BSPD_SENS_5V` and `SDC_BSPD_*` connects only to BSPD parts and buffer inputs. |
| P-14 | **The car drives in Manual Mode with no computer.** With the CM5 and the Orin unfitted, unpowered, held in reset, crashed or babbling on their links, the MCU alone reads APPS, BSE and steering, commands the inverters, runs the brake light and the dash, and keeps the SDC/BSPD behaviour unchanged. Module faults are reported (CAN), never acted on by stopping manual driving. | Bench/HIL: drive the inverter and dash frames from APPS/BSE inputs with (a) both modules removed, (b) each domain's eFuse held off, (c) each module hung mid-boot, (d) garbage on the Orin link and console taps; frames and timing match the all-up case. |

## Block diagram

```mermaid
flowchart LR
    LV["LV input 9-32 V<br/>(GLV)"] --> PROT["input protection<br/>reverse, surge, eFuse<br/>LV_PROT"]

    subgraph BSPDD["BSPD island (P-13, always on)"]
        REGB["5 V LDO<br/>TPS7B8150"] --> CMP["comparators x8<br/>LM2901B x2<br/>current, brake, open/short"]
        CMP --> TMR["0.5 s persistence<br/>RC timer"]
        TMR --> LATCH["latch<br/>SN74HCS74<br/>power-on clear only"]
        LATCH --> RLY["SDC relay<br/>normally open"]
    end

    subgraph MCUD["MCU domain (always on, boots first)"]
        REGM["MCU regulator"] --> MCU["STM32H723ZGT6<br/>tier 1: safety authority"]
        WDT["independent watchdog"]
        ANA["analog front ends<br/>SDC sense, EBS, spares;<br/>pedal fallback group"]
        OUT["safety output drivers<br/>DV relay, EBS, INV_EN x4,<br/>STEER_EN"]
        AUX["other outputs<br/>RTD buzzer, ASSI, alert,<br/>low sides x2"]
        IMU["IMU"]
        CANM["FDCAN x3: ACC, INV, FRONT<br/>+ SPI CAN FD controller: DAQ"]
        FPWR["front node supply<br/>eFuse"]
    end

    subgraph NETD["network domain (MCU-switched)"]
        SW["Ethernet switch KSZ9477<br/>PTP transparent clock"]
    end

    subgraph CM5D["CM5 domain (MCU-switched)"]
        CM5["Raspberry Pi CM5<br/>tiers 3 and 6: control,<br/>logger, updates"]
        CANC["CAN FD controller (SPI)<br/>+ transceiver: DAQ"]
        NV1["logger storage<br/>NVMe, PCIe x1"]
        HOLD["hold-up<br/>supercap, ~1 s"]
    end

    subgraph ORIND["Orin domain (MCU-switched)"]
        ORIN["Jetson Orin NX<br/>tiers 4 and 5: autonomy,<br/>perception"]
        CANO["transceiver: DAQ<br/>(the Orin's CAN)"]
        NV2["NVMe, PCIe x4"]
        GMSL["GMSL2 deserializer<br/>+ PoC"]
    end

    PROT --> REGB
    PROT --> REGM
    PROT --> FPWR
    PROT -->|"switch, EN from MCU"| SW
    PROT -->|"switch, EN from MCU"| HOLD
    HOLD --> CM5
    PROT -->|"switch, EN from MCU"| ORIN

    CMP -.->|"state lines, read only<br/>(Ioff buffers)"| MCU
    RLY ===|"SDC_BSPD_IN / OUT"| SDCX["shutdown circuit"]
    ANA --> MCU
    MCU --> OUT
    WDT -.->|"removes safety outputs"| OUT
    MCU --> AUX
    IMU -->|SPI| MCU
    MCU --- CANM

    MCU -.->|"power, reset, watchdog"| CM5
    MCU -.->|"power, reset, watchdog"| ORIN
    CM5 -->|"SPI requests (P-7)"| MCU
    CM5 --- CANC
    ORIN --- CANO
    CANM ===|"DAQ bus: 0x010, 0x011, 0x012"| CANC
    CANM === CANO

    CM5 --- NV1
    ORIN --- NV2
    GMSL -->|"CSI-2"| ORIN
    CM5 ---|"1000BASE-T<br/>(transformer)"| SW
    ORIN ---|"1000BASE-T<br/>(transformer)"| SW
    MCU -.->|"SPI6, reset<br/>(Ioff buffers)"| SW

    FN["front node (tq #459)<br/>APPS, BSE, pressures,<br/>load cells, IMU"] ===|"FRONT bus, CAN FD<br/>E2E: counter, CRC, deadline"| CANM
    FPWR -->|"FRONT_PWR"| FN
    VN["VectorNav<br/>(off board)"] -->|UART 1| MCU
    VN -->|"UART 2, PPS"| CM5
    CAM["ZED X class camera"] -->|"GMSL2 coax"| GMSL
    LIDAR["Ouster OS1"] ---|1000BASE-T| SW
    DBG["debug port"] --- SW
    HALL["TS current sensor<br/>+ test coil, CS+/CS-<br/>(accumulator)"] --> CMP
    BP["BSPD brake pressure<br/>sensor (Q16)"] --> CMP
    OUT --> ACT["DV relay, EBS,<br/>inverters,<br/>steering actuator"]
```

## The MCU

**STM32H723ZGT6**: Cortex-M7 at 550 MHz, 1 MB flash, 564 KB SRAM, ECC on flash and on all
SRAM, three FDCANs (one TT-FDCAN), two 16-bit ADCs (ADC1, ADC2) and a 12-bit ADC3, an
independent and a window watchdog, LQFP-144 (DS13313 Rev 5). The Altium MCU sheet
(`altium/04_MCU.SchDoc`) has it as a 9-part symbol (supplies, system, ports A-G) from
the project library, with every supply pin decoupled, the HSE crystal, the SWD header, NRST,
BOOT0 and the IMU, and each peripheral's pin on a port named as its interface (the KiCad
sheet's pin allocation, unchanged: checked against DS13313 Table 7, no conflicts).

The MCU sheet's parts (AN5419 Rev 3 for the supply and the support parts):

- **Supplies:** 100 nF (0402 X7R) on each of the 11 VDD pins, VDD33USB and VBAT (both tied
  to `3V3_MCU`: no USB, no backup battery), plus 4.7 µF bulk; PDR_ON to VDD (internal
  POR/PDR on). VDDA from `3V3_MCU` through a 600 Ω ferrite (BLM18KG601), 1 µF + 100 nF.
  VREF+ (`VREF_ADC`, the VREFBUF) 1 µF + 100 nF, inside the 0.5-1.5 µF of Table 88.
- **VCAP:** LDO mode, the two VCAP pins tied, 2.2 µF X5R (ESR under 100 mΩ) at each.
- **HSE:** 25 MHz, Abracon ABM8 3.2 x 2.5 mm, CL 10 pF, -40 to 85 °C
  (ABM8-25.000MHZ-10-D2X-T). 25 MHz gives FDCAN an exact 80 MHz kernel clock (PLL2:
  /5 x32 /2; 80 MHz divides every nominal and data rate in use) and USB an exact 48 MHz if
  ever needed. CL 10 pF, not the family's standard 18 pF, keeps the oscillator in margin:
  gm_crit = 4·ESR·(2πf)²·(C0+CL)² = 0.83 mA/V with ESR 50 Ω and C0 3 pF, against the H723's
  Gm_critmax of 1.5 mA/V (DS13313 Table 33); at 18 pF it would be 2.2 mA/V, over the limit.
  Load caps 2 x 10 pF C0G, for CL 10 pF with 5 pF stray (AN2867). No LSE: no RTC need
  (time comes over the buses); PC14/PC15 stay free.
- **NRST** 100 nF to GND, to J4 only; no external supervisor (the internal POR/PDR/BOR does
  it; P-6's watchdog is on the safety-output side). **BOOT0** 10k to GND, J5 to 3V3.
- **Debug, J4:** the 10-pin 1.27 mm Cortex header, Samtec FTSH-105-01-F-DV-K (keyed): the
  standard ST-LINK/J-Link cable with SWO, and a header that stays put in a car, where a
  Tag-Connect needs its cable held or clipped. Pins: 1 VTref, 2 SWDIO, 4 SWCLK, 6 SWO,
  10 nRESET, 3/5/9 GND.
- **IMU (R-34): ST ASM330LHHX** on SPI3 (`IMU_SPI_*`, INT1 to `IMU_INT`): automotive
  grade (AEC-Q100), -40 to 105 °C, ±16 g and ±4000 dps, 6 axes, LGA-14 2.5 x 3 mm; a 10k
  pull-up holds its CS idle while the MCU is in reset; MSDA/MSCL to GND (mode 1).

### Why this part

The pin budget, counted from the interfaces and the on-board links the MCU serves:

| Function | Pins | Which |
|---|---|---|
| Analog | 23 | 10 on the 16-bit ADC1/ADC2: APPS1, APPS2, BSE, steering, both sensor supplies, two brake and two EBS pressures; 9 on ADC3: the two SDC senses, LV sense, six spares; 4 on ADC1/ADC2: the high sides' current sense |
| CAN | 6 | FDCAN1 ACC, FDCAN2 INV, FDCAN3 FRONT (TX, RX each) |
| SPI links | 14 | the CM5's request link (SPI1, the MCU as slave, with NSS); the DAQ bus's CAN FD controller (SPI2, CS, INT); the IMU (SPI3, CS, INT) |
| UART | 4 | the VectorNav (USART2), the MCU's console (USART3) |
| Debug, clock | 5 | SWDIO, SWCLK, SWO; HSE in and out |
| Digital inputs | 18 | the BSPD's four state lines; DSMS, Go, Stop, EBS state, TS active; four power-good lines (network, CM5, Orin, front node); two module heartbeats; `LV_FAULT`, `SAFE_EN_RB`, `HS_FAULT` |
| Digital outputs | 29 | 8 safety outputs; 6 other outputs; 9 domain and module controls (four domain enables, the front node's supply, the CM5's run and shutdown request, the Orin's reset and shutdown request); the external watchdog's kick and the safety latch's arm; the high sides' diagnostic enable and channel select (3); the CAN transceivers' standby |
| **Total** | **99** | |

| Package | Parts | GPIO | Spare | Verdict |
|---|---|---|---|---|
| LQFP-100 | H723VG, H733VG, H725VG, H735VG | 82 | -6 | too few |
| LQFP-144 | H723ZG, H733ZG, H725ZG, H735ZG | 114 | 26 (30% of 88) at the choice; 15 (15% of 99) with the safety-output diagnostics | **the smallest with 20% spare** when chosen |
| LQFP-176 | H725IG, H735IG | more | | not needed |

Among the LQFP-144 parts: the H725/H735 add an SMPS this board doesn't need (it has its own
3.3 V rail); the H733/H735 add the crypto and hash accelerators, which the MCU's signed OTA
doesn't need (`lib/ota` checks the image signature in software today, on a Teensy with no
crypto). So the **H723ZG**. The H733ZGT6 is pin-compatible if hardware crypto is wanted
later. The temperature grade (the T6's -40 to 85 °C ambient) is to confirm against where
the board sits (behind the firewall).

The pin assignment on the MCU sheet is a first pass, made from the stock symbol's alternate
functions; it should be checked in STM32CubeMX before layout. The 15 spare pins (PB0, PC0,
PC1, PC4, PC13-PC15, PF10, PG1, PG9, PG10, PG12-PG15) include four ADC inputs (PB0, PC0,
PC1, PC4); PC14/PC15 are left free for an optional 32.768 kHz crystal. Tq #516 took PG2-PG8,
PA6, PA7, PB1 and PC5 (Decisions log).

### Ratiometric measurement on the on-chip ADC

The on-chip ADC replaces rev5's ADS1018 for APPS, BSE and the pressures (in the fallback
group; with the front node, the front node measures them the same way):

- Each signal and its sensor supply are sampled at the same instant: ADC1 takes the signal
  (APPS1, APPS2, BSE, steering, the pressures) while ADC2 takes its supply (`SENS_5V_A` or
  `_B`) in dual regular simultaneous mode. Firmware works on the ratio signal / supply, so
  the supply's droop and the reference's error both cancel (R-5).
- The reference is the H723's internal VREFBUF at 2.5 V (VSCALE 000, which needs VDDA of
  2.8 V or more: VDDA is 3.3 V) on the VREF+ pin, with 1.1 µF on it (the datasheet's 0.5-1.5
  µF). Because the measurement is ratiometric, its absolute accuracy doesn't matter.
- The front ends divide 0-5 V by 0.4475 (20.0k/16.2k 0.1 %: 5 V reads 2.24 V, inside 2.5 V); the divider is the pull-down (R-1); a BAT54S clamps the pin for a 32 V short ([The MCU's analog and digital inputs](#the-mcus-analog-and-digital-inputs)).
- Out of range (T.4.2.10, T.4.3.4): open reads ratio 0 (the pull-down); shorted to the supply
  reads 1.0, above the sensors' 0.9 (4.5 V of 5 V); shorted to GLV clamps at full scale.
- Resolution (R-4): 16 bits over 2.5 V is 38 µV a count at the pin, 85 µV at the sensor.
  Even at 12 effective bits it is 1.4 mV at the sensor, better than rev5's 2 mV.
- The T.4.2 plausibility checks (`Pedals`, `requirements.md` T.4.2.3-10, T.4.3.3-4, EV.4.7)
  stay in firmware unchanged; only `adc` changes. `parameters.hpp`'s count thresholds become
  ratio thresholds.

### Power (ST's figures)

DS13313 Rev 5, Table 20 (code in ITCM, all peripherals enabled, 550 MHz, VOS0): 215 mA
typical at 25 °C; maximum 250 mA at TJ 25 °C, 360 mA at 85 °C, 430 mA at 105 °C. At 3.3 V:
**0.7 W typical, 1.4 W worst case** (105 °C junction). Running from flash with the cache on
is lower (Table 22 gives 170 mA typical with cache off).

## The BSPD

### What the rules ask (FSAE 2027)

- EV.8.7.1: a standalone non-programmable circuit, in addition to the APPS/brake
  plausibility check (EV.4.7).
- EV.8.7.2: open the SDC when Demand for Hard Braking (EV.4.6, the BSE) and a TS current at
  which 5 kW reaches the motors at nominal pack voltage both exist for more than 0.5 s.
- EV.8.7.3: open the SDC on an open or short circuit in any sensor input.
- EV.8.7.4-6: a test that proves the complete BSPD including the current sensor without
  power to the motors: a wire or coil through the current sensor, and two 4 mm shrouded
  banana jacks, not red and not black, labelled CS+ and CS-, on the vehicle or on an adaptor
  harness.
- EV.8.1.4-5: the BSPD's part of the SDC is normally open, its circuit independent of the
  BMS's and IMD's, and a failure can't feed power into the SDC.
- EV.8.2.3: after a trip the TS stays off until a person directly at the vehicle resets it;
  the driver can't reactivate it.

### What rev5 had

From `firmware/vcu/docs/hardware.md` and the Altium project's net list
(`VCU rev5 for KS9e.PrjPcb`; `BSPD.SchDoc` itself is binary and was not parsed): its own 5 V
(`+5V_BSPD`, `BSPD +5`); the current sensor on J1.15 `HALL`, to the BSPD only; a reset
button on J1.4 that resets the latch in hardware; three 5 V state outputs, `FAULT_HIGH`,
`Hall_OK_HIGH`, `BSE_OK_HIGH`, read by the Teensy on A2, A6, A7 through 6K8/12K0 dividers
(`update_bspd`: relay, current, brake).

Not confirmed (it would take the schematic): that J1.2 `SDC_NO` and J1.3 `SDC_COMMON` are
the BSPD relay's contacts (the names suggest it; this design assumes it and keeps the two
senses); that rev5's brake input is the BSE signal (`BSE_OK_HIGH` suggests it); rev5's
thresholds, delay, relay part and whether its reset button was reachable from the cockpit.

### This board's BSPD (the BSPD sheet)

Drawn on `altium/03_BSPD` (tq #514); the KiCad sheet `bspd.kicad_sch` is round 2 and is
superseded. Every value below was rechecked against the datasheets in `altium/datasheets/`
and FSAE 2027 EV.8.7.

| Block | Parts | What it does |
|---|---|---|
| Supply | `5V_BSPD` from 02_Rails (U201 TPS7B8150-Q1 on `LV_BSPD`, EN tied to IN) | the thresholds, pull-ups, timers, latch and relay coil: ~45 mA (relay 40 mA). The comparators and the sensors no longer load it |
| Comparator supply | R316 150 Ω, C310 10 µF 50 V, C308/C309 | `VCMP` from `LV_BSPD` (at 9 V GLV, 5 mA: ≥ 7.0 V; a 1.5 ms RC keeps a surge on `LV_BSPD` under the LM2901B's 38 V): the LM2901B's inputs work only up to VCC - 2 V (SLCS142H 5.7), so a 5 V supply could not see the 4.85 V short-to-supply threshold |
| Sensor supply | U306 TPS7B4253-Q1 from `LV_BSPD`, ADJ on `5V_BSPD`, C315, C316, C317/C320 (2 x 10 µF 50 V), TP314 | `BSPD_SENS_5V` (IF-63) tracks `5V_BSPD` within ±4 mV, current-limited (≥ 301 mA) and short-to-battery proof, so a harness short can't take the BSPD's logic down with it (was a 10 Ω resistor from `5V_BSPD`) |
| Inputs | R301/R304 10k series, R302/R305 100k pull-down at the connector side, C301/C302 100 nF 50 V | an open input reads 0 V; a short to LV (up to 34 V) is within the LM2901B's 36 V input rating; 1.6 kHz filter. The pull-down sits before the series resistor, so the comparator sees the sensor without a divider error |
| Thresholds | R307/R308 16.5k/18.7k 0.1 % (`VTH_I`, 2.656 V), R309/R310 38.3k/19.6k (`VTH_P`), R313-R315 3.01k/93.1k/3.01k (`VTH_HI`, `VTH_LO`), R311/R312 49.9k/49.9k (`VMID`), 100 nF each, TP303-TP307 | ratiometric to `5V_BSPD`, which the sensors' supply tracks. Values from `design_compute_component_value` (E96) and checked with `design_describe_circuits` (ratios 0.339, 0.970, 0.030, 0.500; `VTH_I` 0.531 from the tool's 1.65k/1.87k, scaled ×10) |
| Condition comparators | U301A current (`I_HIGH`), U301B brake (`P_HIGH`); R303/R306 2.2M hysteresis to the input node; R317/R318 10k pull-ups | open-collector outputs high while the condition holds; 0.85 A of hysteresis on the current (release 5.5 A) |
| Open/short windows | U302A-D onto `SOK_RAW` (wired, R320 pull-up) | low when either input is under 0.15 V (open, short to GND) or over 4.85 V (short to the supply or to LV) (EV.8.7.3) |
| Persistence timer | D301/D302 BAT54H (AND), R321 470k 1 %, C311 1 µF 50 V X7R, U301C against `VMID`, TP309 | C311 charges only while both conditions hold; either one dropping empties it through its diode. U301C pulls `PRE_N` low when `TIMER` passes 2.5 V (EV.8.7.2) |
| Sensor-fault filter | R322 1M, C312 100 nF, U301D against `VMID`, TP310 | a window fault for 47-92 ms pulls `PRE_N` low; a connector glitch shorter than that doesn't latch the car off |
| Latch | U303A SN74HCS74-Q1 (Schmitt inputs), D and CLK to GND; `PRE_N` from U301C/U301D (R319 pull-up), TP308, TP311 | `PRE_N` low sets Q (`BSPD_TRIP`) high and holds it. U303B unused, inputs tied to `5V_BSPD` |
| Reset | R323 1M, C314 1 µF on `CLR_N`; D303 empties C314 when `5V_BSPD` drops; TP312 | the only reset is power-on: a GLV power cycle, which a person at the car makes (EV.8.2.3). The island's supply `LV_BSPD` comes from `LV_IN` ahead of U101, so U101's breaker, UVLO or retry never power-cycles it (Q17). With PRE and CLR both low the '74 holds Q high, so a sensor fault present at power-on keeps the relay open; the 70 ms the fault filter takes to settle at power-up ends long before the 0.28 s minimum clear. Was: also an external button (`BSPD_RESET`, IF-16), now dropped |
| SDC switch | Q301 NTRV4101P (P-MOSFET high side), R324 100k gate pull-up, K301 Omron G5Q-1A4 DC5 (sealed SPST-NO, 40 mA coil), D304 BAT54H flyback, TP313 | relay on only while Q is low. Its NO contact is the BSPD's part of the SDC: `SDC_BSPD_IN` (pin 2) to `SDC_BSPD_OUT` (pin 3), normally open (EV.8.1.4). No `5V_BSPD`, no coil current: open. Coil and contacts are isolated (4 kV), so nothing feeds the SDC (EV.8.1.5) |
| State lines | U304/U305 SN74LVC2G17-Q1 on `3V3_MCU` | `BSPD_FAULT` (Q), `BSPD_SENSOR_OK` (`SOK_RAW`), `BSPD_CURRENT_HIGH`, `BSPD_BRAKE_HIGH` to 04_MCU. Schmitt inputs take the comparators' slow edges; 5.5 V-tolerant inputs and Ioff (±10 µA), so an unpowered MCU domain neither loads nor back-powers the BSPD (P-10, P-13). Were 74LVC3G34/1G34, whose 10 ns/V input-edge limit the open-collector edges break |

**The island's supply, `LV_BSPD` (01_Power_Input, tq #558).** `LV_IN` → F101 SF-1206F100-2
(1 A, 63 VDC, 0.132 Ω, melting I²t 0.034 A²s) → D105 NRVBS3100T3G (reverse block, and the -46 V
side of the input TVS) → R119 10 Ω CRCW2512-HP (pulse proof) → `LV_BSPD`, clamped by D106
SMBJ33A (VBR 36.7-40.6 V, so it never conducts at 32 V even at -40 °C) with C117 10 µF 50 V
and TP107. Load about 80 mA (U201 45 mA, U306 and its sensors 30 mA, `VCMP` up to 5 mA): at
the 9 V minimum `LV_BSPD` is ≥ 7.75 V. Surge: the input TVS holds `LV_IN` at 65.5 V, so R119
passes (65.5 - 36.7) / 10 = 2.9 A into D106, which then sits at 43.4 V at most (40.6 V plus
2.9 / 11.3 of its 12.7 V slope), under U201's and U306's 45 V; R316/C310 (1.5 ms) keep `VCMP`
under the LM2901B's 38 V for a millisecond-long pulse on a 32 V supply (37.8 V; a 12 V GLV
leaves 20 V of margin). The 2.9 A for about 1 ms is 0.008 A²s, under F101's 0.034. F101
opens only if D106 or the island fails short. Every part of the island now sits behind
`LV_IN` alone: the GLVMS is its only off switch.

The sensors (off the board):

- **TS current: LEM DHAB S/133, channel 1** (±75 A, 26.7 mV/A, 2.5 V at 0 A, fully
  ratiometric, output clamped to 0.2-0.3 V and 4.7-4.8 V, total error 0.35 A at 0 A and 1.5 A
  at 37 A over -40 to 125 °C, 70 Hz). Channel 2 (±750 A) is left for the ACU. The test coil
  and the CS+/CS- jacks are by it (IF-66, IF-67).
- **5 kW, held at the maximum pack voltage:** EV.8.7.2 names the nominal voltage, but the
  threshold is sized so the worst-case trip stays under 5 kW at full charge, which covers
  both candidate packs: COSMX 140s1p at 4.28 V max a cell is 599.2 V (`kmslap accumulator
  layout cosmx 140 1`), Molicel P50B 142s at 4.2 V is 596 V. 5 kW at 599.2 V is **8.34 A**
  (9.31 A at the COSMX 144s nominal 537 V, 3.73 V a cell). The BSPD trips at **6.3 A
  nominal** (3.8 kW at 599 V) and **7.7 A worst case** (4.63 kW at 599 V, 0.62 A margin).
- **The minimum trip (4.8 A, 2.6 kW at 537 V) is above any braking current:** while
  braking the motors regenerate, so the DC current is negative and can't reach a positive
  threshold; the TS's own idle draw (inverter logic, a DC-DC if fitted) is well under 1 A.
- **Hard braking: 30 bar** on the BSPD's own 0.5-4.5 V, 0-100 bar sensor (Q16). The rules
  give no number (EV.4.6 points to the BSE); 30 bar is a placeholder for the brake design
  to set (Q18): one resistor, R310, moves it.

Worst case (-40 to 125 °C; resistors 1 % ±100 ppm/K unless marked, the 0.1 % pair 25 ppm/K;
X7R +10 % tolerance, ±15 % over temperature, -5 % DC bias, -5 % ageing; LM2901B Vos 5.5 mV,
Ib 50 nA, Vol 0-0.55 V; SN74HCS74 VT+ 1.7-3.15 V):

| Quantity | Limit | Min | Nom | Max | Notes |
|---|---|---|---|---|---|
| Persistence, timer only | < 0.5 s (EV.8.7.2) | 0.19 s | 0.31 s | 0.43 s | t = RC ln((5 - V0)/(5 - VMID)), V0 = Vol + diode Vf, 0-0.45 V |
| Persistence, to the contact opening | < 0.5 s | | | 0.455 s | + relay release (5 ms max, 20 ms allowed with the diode) + DHAB and the 1.6 kHz filter (5 ms) + comparator and latch (µs) |
| Current trip, circuit only | | 5.7 A | 6.3 A | 6.8 A | divider 0.1 %, Vos, Vol into the hysteresis |
| Current trip, with the sensor | ≤ 8.34 A (5 kW at 599.2 V) | 4.8 A | 6.3 A | 7.7 A | + DHAB 0.6 A total error at ~8 A (gain and offset, error table), ratiometric 0.2 A, tracking 4 mV (0.08 A); 4.63 kW at 599 V |
| Current release | | | 5.5 A | | hysteresis R303 2.2M |
| Brake trip, circuit only | hard braking | 29.2 bar | 30.0 bar | 30.7 bar | plus the pressure sensor's own error |
| Window low / high | DHAB clamps 0.2 V / 4.7 V | 0.149 / 4.845 V | 0.152 / 4.848 V | 0.155 / 4.851 V | 45 mV and 145 mV of margin to the clamps |
| Sensor-fault filter | | 47 ms | 70 ms | 92 ms | |
| Power-on clear | > the 91 ms fault filter at power-up | 0.28 s | | 1.28 s | the relay closes ~0.1 s after GLV on, the clear ends later |

EV.8.7 point by point:

- **8.7.1** non-programmable: comparators, a flip-flop and a relay; the MCU only reads
  buffered copies (P-13).
- **8.7.2** current ≥ the 5 kW level AND hard braking for 0.5 s opens the SDC: the timer's
  maximum to the contact opening is 0.455 s; the current threshold's maximum is 7.7 A,
  under the 8.34 A of 5 kW at the full-charge 599 V (and the 9.31 A at nominal).
- **8.7.3** open or short on either sensor input opens the SDC within 92 ms: open (100k
  pull-down to 0 V), short to GND (0 V), short to the 5 V supply or to LV (above 4.85 V);
  a short of `BSPD_SENS_5V` itself drops both outputs to 0 V.
- **8.7.4-6** the test: a coil through the DHAB from an external supply on the CS+/CS-
  jacks (ACC harness, IF-66, IF-67) with the brake pedal pressed; TP301 (`VI`), TP302
  (`VP`), TP309 (`TIMER`) and TP311 (`BSPD_TRIP`) show each stage at inspection.
- **8.1.4-5, 8.2.3** normally open contact, isolated from its coil; latched until a GLV
  power cycle; the shutdown buttons and TSMS can't clear it (they don't touch the BSPD's
  supply).

Its brake input: the BSPD can't read the front node's CAN (EV.8.7.1, non-programmable), so
it needs an analog brake signal of its own. This design gives it a dedicated pressure
sensor on a brake line near the board (`BSPD_BRAKE_PRESS`, IF-62), powered by the BSPD
([Q16](#open-questions)).

Still open: the SDC current. K301 is rated 5 A at 30 VDC resistive; the SDC carries the IR
and precharge relay coils (EV.8.1.2), which are inductive, so the ACU's coil current
(inrush included) must stay well under that; check it with the ACU's IR choice. The BSPD's
GND against the current sensor's: the DHAB takes its supply and ground from this board,
so its 15-20 mA return is the only ground offset (a few mV, toward an earlier trip).

## The CAN buses

Drawn on `altium/07_CAN` (tq #515). Only what the MCU domain owns is on this sheet (P-11):
the three FDCAN transceivers, the DAQ bus's SPI controller, each bus's termination,
protection and test points. The CM5's CAN controller and the Orin's transceiver join
`CAN_DAQ_H/L` on their own sheets (08, 09), in their own domains.

| Bus | MCU side | Bit rate | Choke | Leaves the sheet as |
|---|---|---|---|---|
| ACC | FDCAN1, U701 TCAN1044AV-Q1 | 500 kbit/s classic today; FD (500k/2M) once the ACU and BMS are FD | L701 | `CAN_ACC_H/L` (IF-42) |
| INV | FDCAN2, U702 TCAN1044AV-Q1 | 500 kbit/s classic (four DTI inverters, the dash: vendor devices) | L702 | `CAN_INV_H/L` (IF-43) |
| FRONT | FDCAN3, U703 TCAN1044AV-Q1 | FD 1 Mbit/s nominal, up to 5 Mbit/s data (the front node's E2E frames) | none | `CAN_FRONT_H/L` (IF-45) |
| DAQ | SPI2, U704 TCAN4550-Q1 | 1 Mbit/s classic today; FD 1M/5M with the next car's nodes | none | `CAN_DAQ_H/L` (IF-44) |

| Block | Parts | Why |
|---|---|---|
| Transceivers | U701-U703 TCAN1044AV-Q1 (SOIC-8), VCC `5V_MCU`, VIO `3V3_MCU`, 100 nF + 1 µF on VCC, 100 nF on VIO | AEC-Q100 Grade 1, CAN FD at 2, 5 and 8 Mbit/s, ±58 V bus fault protection, standby with wake, 3.3 V logic through VIO without a level shifter (SLLSFJ3D). One part for the three FDCAN buses; the DAQ bus's transceiver is inside U704 (below), so the board has two transceiver parts, not one. Unpowered, the bus pins are high impedance (no load on a running bus) |
| Standby | `CAN_STB` (one MCU pin, 04_MCU) to all three STB pins | STB has an internal pull-up to VIO: with the MCU in reset or unprogrammed the transceivers sit in standby, receive-only for wake-up, and never drive a bus. TXD's internal pull-up and the dominant time-out (DTO) cover a stuck TXD |
| DAQ controller | U704 TCAN4550-Q1 (VQFN-20 RGY), SPI2: `DAQ_CANFD_SCK/MOSI/MISO/CS/INT` | AEC-Q100 CAN FD controller (Bosch M_CAN) with its own transceiver, ±58 V bus fault, 5 Mbit/s data phase with a 40 MHz clock (SLLSEZ5D 9.1.1). Chosen over the MCP2518FD: Microchip's datasheet refuses scripted downloads (as analog.com did for the LTC3350), and the TCAN4550 needs no second transceiver part. The CM5's own controller (08_CM5) can be the same part, with the same Linux driver (`tcan4x5x`) |
| DAQ supplies | VSUP `DAQ_VSUP` with C713 100 nF 50 V + C714 4.7 µF 50 V; VIO `3V3_MCU` C715; VCCOUT C716 10 µF; FLTR C717 330 nF | VSUP is the TCAN4550's battery-side input, 5.5-30 V operating (42 V absolute). `LV_PROT` itself runs to 32 V and the input clamp lets it reach 34.2 V, so VSUP gets its own pre-regulator (next row). VCCOUT (its transceiver's 5 V) and FLTR are its own regulators' outputs |
| VSUP pre-regulator | U705 TPS7B4253-Q1 (HSOIC-8) from `LV_PROT`, ADJ on `5V_MCU`, R712 40.2k / R713 10.0k 1 % from OUT to FB with C721 47 nF across R712, C722/C723 10 µF 50 V X7R 1210 out, C724 1 µF 50 V in, C725 100 nF on ADJ, TP710 | OUT = V(ADJ) x (R1 + R2) / R2 = 5.0 x 50.2 / 10.0 = 25.1 V (SLVSCP3D Fig 6-4). Worst case high: 5V_MCU +1.5 % and both resistors 1 % the wrong way, 25.1 x 1.015 x 1.02 = 26.0 V, under 30 V. Low LV: the tracker is in dropout (520 mV max at 200 mA), so VSUP = 9 V - 0.52 V = 8.5 V at the 9 V minimum and 7.5 V at the 8 V UVLO, over 5.5 V. Load: ISUP 90 mA max dominant (50 Ω), 180 mA with a bus fault (SLLSEZ5D 6.6), against a 301 mA minimum current limit. Dissipation, RθJA 45.4 °C/W, 85 °C ambient: 32 V steady and 90 mA, (32 - 25.1) x 0.09 = 0.62 W, Tj 113 °C; 32 V with a bus fault, 6.9 x 0.18 = 1.24 W, Tj 141 °C; the 34.2 V surge with a bus fault, 9.1 x 0.18 = 1.64 W, Tj 159 °C for the surge only, under the 175 °C shutdown. On a 12 V GLV it sits in dropout and dissipates under 0.1 W. `LV_PROT` stays upstream of every domain switch (P-1), and the tracker is short-to-battery and reverse proof. The same part as the sensor supplies (one fewer part number) |
| DAQ pins | R707 10k pull-up on `DAQ_CANFD_INT` (open drain); `DAQ_RST` R708 10k to GND + TP707; WAKE to GND; INH, nWKRQ, GPIO1, GPO2 not connected | nCS, SCLK and SDI have internal pull-ups, so the controller stays deselected while the MCU is in reset; RST has a weak internal pull-down too, the TP lets the bench reset it. Unused WAKE tied to GND, INH left floating (SLLSEZ5D 8.3.5-8.3.6). Firmware: disable the sleep-on-inactivity timeout and use the device watchdog so a hung MCU drops it to standby |
| DAQ clock | Y701 ABM8-40.000MHZ-8-D2X-T (CL 8 pF, ESR 35 Ω max), C718/C719 10 pF C0G, R709 68 Ω at OSC1 | 40 MHz for 5 Mbit/s; ESR under the 60 Ω limit; 10 pF x 2 with ~3 pF stray gives CL 8 pF; R709 damps the swing so the clock-input detector keeps the oscillator on (SLLA549 sections 10-11). Check drive level (100 µW max) and margin on the bench and retune R709/C718 there |
| Termination | per bus: SW70x CTS 219-2MST (2 poles), R 2 x 60.4 Ω 1 % 1206, C 4.7 nF 100 V to GND at the split (`<bus>_SPLIT`) | Split termination (Q2: switchable on each bus). Pole 1 opens the CANH leg, pole 2 the CANL leg, so "off" leaves no half-network on the bus. A DIP switch, not an MCU-switched FET: termination is a harness setting, it must not depend on firmware or a GPIO, and a FET adds capacitance and leakage on the bus. Solder jumpers were rejected because the board's position on each bus is set at the car, not at assembly. The 219 is sealed, AEC-Q200, rated to 15 g vibration, 100 mA 50 V non-switching (the terminator carries ~17 mA dominant). A short of CANH to LV with the terminator on overheats the 1206 resistors (~4 W at 32 V); the transceivers survive it (±58 V) |
| Common-mode chokes | L701 (ACC), L702 (INV) Coilcraft 1210CAN-513 (51 µH, AEC-Q200, rated for CAN FD) | ACC runs into the accumulator and INV past the four inverters: long runs next to HV switching, at classic (or 2 Mbit/s) rates where a choke costs no timing margin. FRONT and DAQ have none: they run at up to 5 Mbit/s data phase, where a choke's leakage inductance and its ringing with the bus capacitance eat into the bit timing, and FRONT is a short two-node run away from the HV. Fit a 1210CAN on FRONT/DAQ later only if EMC testing asks for it (layout keeps room) |
| ESD | D701-D704 ESD2CANFD36-Q1 (SOT-23) at the connector side of each bus | CAN FD specific: 2.6 pF typical I/O capacitance, 36 V working voltage so a short to the 9-32 V LV doesn't conduct (a 24 V part would), ±18 kV IEC 61000-4-2, AEC-Q101 (SLVSH16B) |
| Test points | TP701-TP706, TP708, TP709 on every `CAN_<bus>_H` and `_L` | a scope or a CAN probe on each bus at the board |

Connector-side nets for 12_Connectors: `CAN_ACC_H/L`, `CAN_INV_H/L`, `CAN_FRONT_H/L`,
`CAN_DAQ_H/L`. The transceiver-side nets of the choked buses are `ACC_CANH_XCVR` /
`ACC_CANL_XCVR` and `INV_CANH_XCVR` / `INV_CANL_XCVR` (on this sheet only). No 04_MCU spare
pin is used.

## The MCU's analog and digital inputs

Drawn on `altium/05_MCU_Analog` (tq #516): every tier-1 analog channel and digital input
between its connector net and its MCU pin (04_MCU's `ADC_*` and input ports). Rules: FSAE
2027 T.4.2.3 (a pull-down that brings an open input to 0 %), T.4.2.10 and T.4.3.4 (open and
short circuits read outside the operating range), T.4.2.9 and T.4.3.3 (any wiring fault is
detected); the ADC model is DS13313 Rev 5 (Tables 9, 10, 50, 80-82).

**What the ADC asks of a source.** The 16-bit ADC's external impedance limit is 170 Ω at
16 bits (Table 80, RAIN at 125 °C; Table 81 gives sampling times for up to 220 Ω); its
sample-and-hold is 4 pF. A sensor through a protective divider is kilohms, so each pin gets
a 100 nF reservoir capacitor: the 4 pF sample takes its charge from the 100 nF, an error of
4 pF / 100 nF x 2.5 V = 0.1 mV (2.6 LSB) at worst, and the divider recharges the capacitor
between samples. This replaces rev5's TLV9004 buffers and ADS1018: no op-amp offset, no
op-amp to protect. The 100 nF is also the anti-alias filter. Pins: in analog mode an FT_a
pin may see 4.0 V at most (Table 9 note 5) and positive injection is not allowed on these
pins (Table 10, Table 50: "NA"), so a short to GLV must be clamped outside the MCU; ST
asks for a Schottky to ground against negative injection (note under Table 82).

| Channels | Front end (per channel) | Why |
|---|---|---|
| APPS1, APPS2, BSE, steering, two brake and two EBS pressures, six spares (14): R501-R528, C501-C514, D501-D514, TP501-TP514 | 20.0k 0.1 % 0603 from the connector, 16.2k 0.1 % to GND (0.4475), 100 nF X7R at the pin, SBAT54SLT1G (dual series Schottky) from the pin to `3V3_MCU` and GND, a test point on the pin | 5 V reads 2.24 V and the ADC's 2.5 V full scale is 5.59 V at the connector, so a short to the sensor supply (5.0 V) is in range and reads ratio 1.0 (out of the sensors' 0.1-0.9, T.4.2.10), and anything above 5.6 V reads full scale. The divider (36.2 kΩ) is the pull-down of T.4.2.3/T.4.3.4: an open input reads 0. Sensor load 36 kΩ (0.14 mA at 5 V). Thevenin 8.95 kΩ with 100 nF: 178 Hz low-pass |
| SDC senses (2): R529-R532, C515, C516, D515, D516, TP515, TP516 | 150k / 10.0k 1 % (1/16), 100 nF, BAT54S | 34.2 V (the input clamp) reads 2.14 V. 160 kΩ on the SDC is the "high-impedance sense" of P-13: 0.2 mA from the shutdown circuit. 170 Hz |
| DSMS, Go, Stop, EBS state, TS active (5): R533-R542, C517-C521, D517-D521, TP517-TP521, U501-U503 | 33k / 22k (0.4), 10 nF, BAT54S, then an SN74LVC2G17-Q1 Schmitt buffer on `3V3_MCU` (the sixth input grounded) | VT+ is at most about 2.4 V at 3.3 V supply (SCES618C 6.5: 2.2 V at 3 V, 3.1 V at 4.5 V), reached by 6.0 V at the connector, under the 8 V minimum GLV; VT- at least 0.6 V needs 1.5 V, so an open input (pulled down by the 22k) reads low. 1.2 kHz filter, then hysteresis. The LVC2G17 has Ioff and 5.5 V-tolerant inputs, the part already used for the BSPD state lines |

**Short to GLV (R-2), worst case at the 34.2 V input clamp.** A pedal channel passes
(34.2 - 3.65) / 20.0k = 1.5 mA into its clamp diode and dissipates 47 mW in the 0603
(0.1 W); an SDC channel 0.2 mA; a digital input 0.93 mA (28 mW in a 0402). Every channel
shorted at once puts about 30 mA into `3V3_MCU`, less than the MCU domain draws (the MCU
alone 170 mA or more), so the rail stays regulated; the clamp holds the pin at 3.3 V plus
0.29-0.42 V (BAT54S VF at 1.5 mA, 85 to -40 °C, Fig. 2), at most 3.8 V, inside the 4.0 V limit; no current enters the MCU, so the
other channels' readings are unaffected (Table 50). Negative transients go to GND through
the lower diode.

**Out of range (T.4.2.10, T.4.3.4).** Open: 0 V (ratio 0). Short to GND: 0. Short to the
sensor supply: ratio 1.0. Short to GLV: full scale (65535). Short between APPS1 and APPS2:
the two transfer functions differ (T.4.2.3), so it is an implausibility. Supply loss or
droop: measured on `ADC_SENS_A/B` (02_Rails) and divided out (R-5). Firmware thresholds:
ratio under 0.08 or over 0.92.

**Accuracy, an APPS or BSE channel** (per cent of the sensor's 5 V span, -40 to 85 °C,
the ratio signal / supply as the firmware computes it):

| Error | Size | Calibrated out? |
|---|---|---|
| Channel divider, 0.1 % parts: (1 - k)(0.1 % + 0.1 %) | ±0.11 % | yes, at pedal calibration (rest and full travel) |
| Supply-sense divider on 02 (16.2k/13.3k, 1 %): (1 - k)(2 %) | ±1.1 % | yes (fit 0.1 % there to drop it to ±0.11 %) |
| The two dividers' nominal mismatch (0.4475 vs 0.4508) | -0.74 % gain | yes, a constant in firmware |
| Resistor drift, 25 ppm/°C, 60 K from calibration, both dividers | ±0.33 % | no |
| BAT54S leakage at 85 °C (about 1.5 µA at 1-2 V reverse, Fig. 3; the two diodes' currents partly cancel) x 8.95 kΩ | ±0.6 % (13 mV at the pin) | no |
| ADC TUE, signal and supply each +10/-20 LSB at 16 bits (Table 82), 38 µV a count | ±0.07 % | no |
| Charge sharing, 4 pF into 100 nF | under 0.01 % | no |
| **Worst case after calibration** | **±1.0 %** | against the 10 % implausibility of T.4.2.4: 10x margin |
| Worst case uncalibrated | ±2.2 % (plus the -0.74 % constant) | |

Resolution: 85 µV at the sensor a count; at the ADC's 12.2 effective bits (Table 82),
1.4 mV, better than rev5's 2 mV (R-4).

`design_describe_circuits` reads each channel as an RC low-pass from the series resistor
alone (79.6 Hz pedal, 10.6 Hz SDC, 482 Hz digital, 3.19 kHz current sense); the shunt
resistor lowers the Thevenin resistance, so the real corners are the 178 Hz, 170 Hz,
1.2 kHz and 3.0 kHz above.

## Safety outputs and the watchdog

Drawn on `altium/06_Safety_Outputs` (tq #516). P-4: every safety output's driver input
comes from an MCU pin through the safety-enable gate, nothing else. P-5 and P-6: the
independent watchdog removes them.

**The watchdog path (P-6).** U601 **TPS3430-Q1**, a standalone window watchdog with its
own oscillator on `3V3_MCU` (SBVS367A). SET0 tied low, SET1 high, CWD and CRST open: the
window is 1.48-2.22 ms (lower) to 23.4-31.6 ms (upper), WDO's reset pulse 170-230 ms. The
SET pins are hard-wired, so firmware can't select the disable code (SET0 = 1, SET1 = 0).
The MCU kicks `WDT_KICK` (PF1) with a falling edge every 10 ms. A kick before 2.22 ms (a
runaway loop) or none by 23.4 ms (a hang, a halted core, the debugger) pulls WDO low;
through R601 220 Ω it pulls `WDT_CLR_N` low, which clears U602A, an **SN74HCS74-Q1**
D flip-flop (D and PRE high, Schmitt inputs). Its Q is **`SAFE_EN`**, the B input of every
gate in U603-U605 (**SN74AHCT08Q-Q1**, 5 V, TTL inputs), whose A inputs are the MCU's
command lines. With `SAFE_EN` low every safety driver input is low: every safety output is
off within 31.6 ms of the last good kick plus the driver's turn-off (tens of µs). The latch
doesn't come back by itself when WDO releases: the MCU must kick correctly and then give
`WDT_ARM` (PG3) a rising edge, which it does only from a safe state. R602 47k / C602
100 nF hold `WDT_CLR_N` low for about 5 ms at power-up (the TPS3430 keeps WDO high until
its first tRST), so `SAFE_EN` starts low. `SAFE_EN` reads back on PG4 through R603 1k
(`SAFE_EN_RB`) for the self-test: stop kicking, see it fall.

**With the MCU in reset or unprogrammed (P-5):** its pins float; each command line has a
1k series resistor and a 100k pull-down on the gate side (R604-R625), so every A input
and `WDT_ARM` sit low, and the TPS4H160's IN pins have their own pull-downs. **With the MCU
domain unpowered:** the gates and the latch are unpowered, their outputs low; the
TPS4H160 inputs are pulled down. **Halted in the debugger:** the pins hold, the watchdog
trips within 31.6 ms.

**Drivers.** All four high sides are **TPS4H160B-Q1** (SLVSCV8E): AEC-Q100 Grade 1, 4 x
160 mΩ (280 mΩ at 150 °C), 40 V, an adjustable current limit for all four channels
(ICL = 0.8 V x 2500 / RCL, ±15 % above 0.5 A, ±20 % at 0.25 A), an active drain-source
clamp (50-70 V) that demagnetises inductive loads fast with no freewheeling diode (40 mJ
per channel, single pulse), thermal shutdown with auto-retry (THER low), open load, short
to battery and short to ground detection, a multiplexed current sense (CS, K = 300) and an
open-drain FAULT. One part for every high side: one symbol, one footprint, and current
sense on each output (rev5's ITS4100S had none). Each device's CS goes through R(CS)
330 Ω (1.1 V/A, linear to 2.27 A at the 2.5 V full scale; Eq. 3 needs ≥ 300 Ω for the
15 mA fault current) and 4.99k + 10 nF + BAT54S to an ADC pin (`HS_CS_1-4`: PA6, PA7,
PB1, PC5); a fault drives CS to 4.5-6.5 V, which the clamp holds at full scale. DIAG_EN,
SEH and SEL are shared (PG5-PG7, 100 Ω each) and select the channel; the four FAULT pins
are wired together with a 10k pull-up (`HS_FAULT`, PG8, 1k). The DTI F-SiC's digital
inputs take ≤ 28 V, low ≤ 1 V, high ≥ 2 V (`F-SIC-A_inverter_Specification_V1.4`,
Table 1), so a GLV-level enable from a high side fits them; the inverter's own LV input is
8-20 V, so the car's GLV is a 12 V system; the board takes 9-32 V, so U606 runs from `12V_AUX` (U105,
12.0 V; in dropout about 8.4 V at the 9 V minimum) and the enables never exceed 12 V (tq #558).

| Device | Supply | Channels (connector net) | Load (assumed until the harness is fixed) | RCL, limit | Dissipation at 85 °C ambient |
|---|---|---|---|---|---|
| U606 | `12V_AUX` | `INV_EN_FL/FR/RL/RR_EXT`, each with a 47k pull-down (R636-R639) and a TP | inverter enable inputs, mA (DTI: ≥ 2 V high) | 4.02k: 0.50 A (0.40-0.60) | negligible; a shorted enable cycles in current limit and thermal shutdown |
| U607 | `ACT_PWR` | `EBS_VALVE_1/2_EXT`, `STEER_EN_EXT` (47k pull-down), ch 4 unused | EBS solenoid valves ≤ 1.5 A each (Q9), steering enable mA | 806 Ω: 2.48 A (2.11-2.85) | 2 x 1.5² x 0.28 = 1.26 W, RθJA 32.7 °C/W: Tj 126 °C |
| U608 | `LV_PROT` | `DV_RELAY_COIL_EXT`, `RTD_BUZZER_EXT`, `DV_ALERT_SOUND_EXT`, ch 4 unused | relay coil ~0.2 A, buzzer ≤ 0.5 A, alert sounder ≤ 1 A | 1.33k: 1.50 A (1.28-1.73) | (0.2² + 0.5² + 1²) x 0.28 = 0.36 W: Tj 97 °C |
| U609 | `LV_PROT` | `ASSI_YELLOW_EXT`, `ASSI_BLUE_EXT`, ch 3-4 unused | three DSSI lamps per colour, ≤ 1.5 A per colour (one colour at a time) | 806 Ω: 2.48 A | 1.5² x 0.28 = 0.63 W (1.26 W both on): Tj 106 °C (126 °C) |
| Q601, Q602 | low side | `LOWSIDE_1/2_EXT` | pump or fan relay, or a pump ≤ 1.5 A | NCV8406B internal: 3.5-6 A at 150 °C | 0.52 Ω at 150 °C, RθJA 54 °C/W on 700 mm²: 1.2 W, so 1.5 A continuous |

Inductive loads: the clamp's 40 mJ covers ½LI² plus the supply's energy during the clamp
time; a valve of L·I² ≤ about 50 mH·A² is fine (1 A, 50 mH: 25 mJ of load energy). Check it
when the EBS valves are chosen (Q9); a bigger valve needs a Zener-clamped freewheel, not a
plain diode (that would slow the EBS's release, DT.3.2.5a).

**Which supply.** `ACT_PWR` (IF-68: GLVMS, DSMS, RES relay and EBS relay in the harness)
feeds the EBS valves and `STEER_EN`: with the DSMS or the GLVMS off, power to the brake and
steering actuators is gone whatever the MCU does (DT.2.1), and the steering enable with it.
The DV relay coil stays on `LV_PROT`: it must close in Manual Mode with the DSMS off
(DO.2.3.1a). The DSSI and the alert sound stay on `LV_PROT` too: the DSSI must show
Emergency (blue flashing) after the RES has opened `ACT_PWR` (DO.1.1.3, DT.1.3.5, DT.1.4.1).

**Not safety outputs, same drivers.** The RTD buzzer (EV.10.7.2: 1-3 s, 80 dBA), the
alert sound (DT.1.4.2: 1-5 Hz 50 %, 8-10 s, 80-90 dBA at 2 m) and the DSSI (DT.1.3,
DO.1.1.3) are timed by firmware on U608/U609 directly from MCU pins, not through
`SAFE_EN`. The low sides go through U605 with `SAFE_EN` on B, so a floating MCU pin can't
run a pump; U605 drives the NCV8406B gates at 5 V through 100 Ω (Rdson is specified at
5 V), with a 100k gate pull-down. The NCV8406B (onsemi, AEC-Q101, DPAK) limits current,
shuts down on temperature and clamps at 60 V; it has no fault flag.

**Test points:** every safety and other output (TP603-TP608, TP610-TP616, TP618, TP619),
each current-sense pin (TP609, TP613, TP617, TP620), `WDT_CLR_N` (TP601) and `SAFE_EN`
(TP602).

Connector-side nets for 12_Connectors: the `*_EXT` nets above. On this sheet only:
`A_*` (gate inputs), `G_*` (gate outputs), `SAFE_EN`, `ARM_L`, `HS_*_L`, `LS*_DRV`.

**Requirements traced to 05 and 06:**

| Requirement | Where | Bench or HIL check |
|---|---|---|
| R-1, R-2 (pull-down; open, short to GND, supply and GLV read out of range; survives GLV) | 05: 36.2k divider, BAT54S clamp, 20.0k 0603 series | per channel: open, GND, `SENS_5V_*`, 32 V for 1 min; the other channels' readings don't move |
| R-4, R-5 (resolution, ratiometric) | 05: 0.4475 divider, 100 nF; 02: `ADC_SENS_A/B` | sweep the sensor supply 4.5-5.5 V with a fixed pedal: the ratio stays within 0.1 % |
| R-7 (SDC sensed either side of the BSPD) | 05: `SDC_BSPD_IN/OUT` 150k/10.0k to `ADC_SDC_IN/OUT` | open the BSPD relay: one sense drops |
| R-9, R-17 (RTD sound; DSSI and alert) | 06: U608 ch 2-3, U609 ch 1-2 | sound level at 2 m; flash rates from firmware |
| R-11 (two low sides) | 06: Q601, Q602 | 1.5 A for 1 h at 85 °C ambient |
| R-12 (DV relay), R-15 (EBS valves), R-16 (steering enable), R-21 (inverter enables) | 06: U606-U608 behind `SAFE_EN` | each output with its load; short each to GND and to 32 V |
| P-4 | 06: the only inputs of U603/U604 are `A_*` (MCU lines) and `SAFE_EN` | netlist script |
| P-5 | 06: 1k/100k on each command line, IN pull-downs, latch power-on clear | MCU unpowered, in reset, mid-flash: every output measured off |
| P-6 | 06: U601 TPS3430-Q1 window watchdog, U602 latch, U603-U605 gates | halt the MCU: every safety output off within 32 ms; kick too fast: off too; re-arm only by `WDT_ARM` |
| DT.2.1 | 06: U607 on `ACT_PWR` | DSMS off: valves and `STEER_EN` lose power with the MCU still commanding them |

## The front node interface

The front node's internals are tq #459. What this board gives it:

- **Bus: FRONT, its own CAN FD bus, on the MCU's native FDCAN3** (IF-45), with only the MCU
  and the front node on it, terminated at both ends. Recommended over putting the front node
  on DAQ: the pedals are tier 1 and DAQ carries the modules' requests, logging and OTA
  bursts, so a babbling or busy module could delay pedal frames; on a private bus the load
  and the latency are fixed by the two nodes alone, and a module fault can't reach the
  pedals (P-9). The cost: the H723 has three FDCANs, so DAQ moves to an SPI CAN FD controller
  (a TCAN4550-Q1 on SPI2, in the MCU domain: [The CAN buses](#the-can-buses)). Which bus takes the SPI controller is
  still [Q11](#open-questions).
- **Power: `FRONT_PWR`** (IF-64), LV through an eFuse in the MCU domain, on by default (the
  front node is tier 1 like the MCU), which the MCU can power-cycle (`EN_FRONT`) and watch
  (`PG_FRONT`). A third wire is its ground.
- **Frames:** APPS1, APPS2, BSE, each sensor's supply, the front brake pressures and
  steering, raw (counts and supply), so the MCU runs every plausibility check (R-3). Each
  frame has a counter, a CRC and a deadline. A bad CRC, a repeated or skipped counter or a
  missed deadline is an implausibility: torque to 0 at once, latched as today, well inside
  the 100 ms of T.4.2.5 and T.4.3.3 (R-38). Suggested: 1 kHz, a 10 ms deadline. The frame
  layout goes in `protocols/can/spec` with #459.
- The analog pedal inputs on this board (IF-3 to IF-9) stay as a **fallback group**, fitted
  only if the front node is not used, with both sensor supplies and their ADC channels.

## The CM5 domain (08_CM5)

Drawn on `altium/08_CM5` (tq #517) from the CM5 datasheet (RP-008180-DS, pin table Table 4
p. 17-22, power 3, mechanical 4.1). Everything here is switched by the MCU (`EN_CM5` on
02_Rails) and runs from `HOLDUP_CM5`, so it all outlives an LV loss.

| Block | Parts | Why |
|---|---|---|
| Module | U801 Raspberry Pi CM5, a 5-part symbol (power, ground, Ethernet/USB/PCIe, GPIO and control, video) on footprint `RPI_CM5_2xDF40C-100DS`: two Hirose DF40C-100DS-0.4V(51) receptacles, 1.5 mm stack | The pad pattern is the DF40 catalogue's recommended layout (0.2 mm lands on a 0.4 mm pitch, rows 3.78 mm outer / 2.38 mm inner); the two connectors' places are the CM5's (Figure 4: 21.5 mm and 3 mm from the M2.5 holes) cross-checked against the CM4IO board's KiCad footprint (the CM5 is a drop-in for CM4 carriers): pads 1-100 and 101-200 as the pinout, the holes 48 x 33 mm. The CM5 datasheet names the Amphenol 10164227-1001A1RLF (1.5 mm stack) and -1004A1RLF (4.0 mm); the DF40C-100DS-0.4V(51) is its Hirose equivalent. 1.5 mm keeps the module low for vibration; the four M2.5 standoffs go in at layout |
| Supplies | 6 x `5V` to `5V_CM5` (2 x 22 µF + 100 nF at the connector); `GPIO_VREF` to `3V3_CM5`; `CM5_3.3V` out as `3V3_CM5`; `CM5_1.8V`, `VBAT` not used | GPIO_VREF sets the GPIO bank to 3.3 V, the MCU's level. No RTC cell: time comes from PTP and the VectorNav |
| MCU links | `CM5_RUN` -> 1k -> `PMIC_Enable`; `CM5_SHUTDOWN_REQ` -> 1k -> `PWR_Button`; GPIO17 -> 1k -> `CM5_HEARTBEAT`; SPI1 (GPIO21 SCK, GPIO20 MOSI, GPIO18 CE0) -> 33R -> `CM5_SPI_*`; `CM5_SPI_MISO` -> U805 SN74LVC2G17-Q1 -> GPIO19 | The MCU drives `CM5_RUN` and `CM5_SHUTDOWN_REQ` open drain: low holds the PMIC off; a low pulse on `PWR_Button` makes the OS shut down (RP-008180-DS Table 3), more than 5 s forces it off. Open drain means no MCU pin drives the unpowered CM5 (P-10). The CM5 is the SPI master; the MCU's MISO goes through an Ioff buffer on `3V3_CM5`, so with the CM5 off the MCU sees a high-impedance input |
| Logger NVMe | J801 TE 1-2199230-6, M.2 key M, 4.2 mm (2230/2242 cards; the standoff at layout), PCIe Gen 2 x1 | The CM5 has the TX AC caps on the module, the card has its own (RP-008180-DS 2.3). M.2 pins are named from the card: the CM5's `PCIe_TX` goes to PERp0/n0 (49/47), its RX from PETp0/n0 (43/41) (the SSD pin tables say so, UD info and Swissbit); `PCIe_CLK`, `PCIe_CLK_nREQ`, `PCIe_nRST` connected as required (2.3.2); `PCIE_nWAKE` not used (no software support) |
| `3V3_NVME_CM5` | U802 LM61460-Q1 from `HOLDUP_CM5`, 400 kHz (RT 33.2k), 4.7 µH SRP1265A, 100k/43.2k, CFF 22 pF, 6 x 22 µF out, 2 x 4.7 µF 50 V + 2 x 100 nF in | TI's 3.3 V/400 kHz BOM (SNVSB70F Table 10-5). Enabled by the CM5's `PCIE_PWR_EN`, 100k pull-down: off while the CM5 is off or in reset. 6 A for a drive that peaks near 2.5 A; the same part as `5V_CM5` |
| DAQ CAN | U803 TCAN4550-Q1 on SPI0 (GPIO8-11, INT GPIO25 with 10k to `3V3_CM5`, RST GPIO24 with 10k down), Y801 40 MHz with 68R and 2 x 10 pF, VIO `3V3_CM5`; U804 TPS7B4253-Q1 makes its VSUP, 25.1 V (40.2k/10.0k, ADJ on `5V_CM5`) | The same controller and pre-regulator as 07's U704/U705 (one Linux driver, `tcan4x5x`), in the CM5's domain (P-11): with `5V_CM5` off, VSUP is 0 and the bus pins are high impedance. Its `CANH/CANL` join `CAN_DAQ_H/L` |
| Ethernet and time | `Ethernet_Pair0-3` to `ETH_CM5_TRD0-3_P/N` (10_Ethernet); `Ethernet_SYNC_OUT` -> 33R -> `LIDAR_SYNC` (IF-48); `VN_UART2_TX/RX` on GPIO4/5 (UART2, 100R); `VN_SYNC_OUT` -> 1k -> GPIO6 (pps-gpio) | The CM5's own PHY (BCM54210PE, IEEE 1588) gives the switch an MDI port; its SYNC_OUT is the PTP-disciplined pulse for the OS1 (Q5) |
| USB and debug | `USB_P/N` (USB 2.0, rpiboot) to `USB_CM5_BOOT_P/N`; `USB3-0-DP/DM` to `USB_TELEMETRY_P/N`, `VBUS_EN` to `USB_TELEMETRY_VBUS_EN` (the switch on 12_Connectors); `nRPIBOOT` -> 100R -> `CM5_NRPIBOOT` (a jumper on the debug connector); GPIO14/15 -> 100R -> `UART_CM5_CONSOLE_TX/RX` | R-36 |
| Hold-up | U806 LTC3350, Q801-Q804, L802, C854/C855 2 x Eaton TVA1840 60 F, TP803 ([The CM5's hold-up](#the-cm5s-hold-up-q13)) | Charger, balancer, ideal diodes and 7 V step-up backup in one controller |

## The Orin domain (09_Orin)

Drawn on `altium/09_Orin` (tq #517) from the public data sheet DS-10712-001 v0.1, then
re-checked pin by pin (tq #519, Q19) against the current documents the user downloaded:
the data sheet **DS-10712-001 v1.7** (pin list 4.4, pin descriptions 4.1-4.3, Tables 5-1 to
5-4), the design guide **DG-10931-001 v1.5** (power and sequencing 6.1, Module ID, USB recovery
3.2, PCIe Table 7-11, Ethernet 8.1, CAN Table 12-9) and the pin and function names guide
**DA-11434-001 v1.0**. All 260 pins of U901's symbol match v1.7's pin list (the SODIMM name or
the Orin NX function on every pin). The changes from that re-check:

| Item | v0.1 drawing | Now (v1.7 / DG-10931 v1.5) |
|---|---|---|
| `MODULE_ID` (pin 217) | left open ("verify the module bought is a 20 V one") | DG 6.1 Module ID and DS v1.3+ pin 217: advanced modules float the pin and the carrier **must pull it up**; a legacy module ties it to GND and takes only 5 V. R925 10k to `3V3_MCU` pulls it up, and D903 (BAT54H) from the buck-boost's `ORIN_BB_EN` to it holds U902 off if a legacy module is fitted, so 12 V never reaches a 5 V-only module |
| `POWER_EN` level | R913 91k / R914 47k from `VIN_ORIN`: 3.1 V | v1.7 gives POWER_EN as "Analog 5.0V" into a Schmitt buffer with 100k down; at the CMOS VIH of 0.75 x VDD (Table 5-3) a 5 V pin needs 3.75 V. R913 is now **49.9k**: 12 V x (47k ∥ 100k) / (49.9k + 32.0k) = 4.69 V (4.78 V at 12.24 V), under 5 V |
| `5V_ORIN` (U904 EN) | EN on `VIN_ORIN`: 5 V up before the module | DG 6.1: the carrier must not pull up module pins while the module's rails are off; `5V_ORIN` pulls up `SLEEP/WAKE*`. U904's EN now on `3V3_ORIN` (VIH 2 V; `SYS_RESET*` at 1.8 V would not meet it), so 5 V follows `SYS_RESET*` |
| `CAM0_PWDN` (pin 114) | to `GMSL_PWDN` | 1.8 V CMOS (v1.7); the MAX9296A's PWDNB needs 0.7 x 3.3 V. Not connected (No ERC); the deserializer's PWDNB is pulled up on 11 |
| `CSI1_CLK`, `CSI3_CLK` | ports to 11 | unused in 4-lane mode (CSI0 and CSI2 clocks serve the two x4 ports): ports removed, No ERC |
| `CAM_I2C` pull-ups | "1.5k on the module" | 2.2k to 3.3 V on the module (v1.7, DG revision note): no change on the carrier |
| `SYS_RESET*` | as drawn | 10k to 1.8 V on the module (v1.7 since v1.0); still over the LM61460's 1.33 V EN threshold: no change |
| PCIe TX caps ("verify") | 220 nF on the carrier | DG Table 7-11: 0.22 µF on TX when routed to a connector, none on RX for an M.2 key M (the card has them): as drawn |
| `FORCE_RECOVERY*` ("verify") | 100R to a button | 10k to 1.8 V on the module; DG 3.2: no VBUS or ID detection needed for recovery on USB0: as drawn |
| 3.3 V fall time ("verify") | bring-up check | DG 6.1: carrier 3.3 V off within 1.5 ms of `SYS_RESET*`, 1.8 V within 4 ms, "discharge may be required": still a bring-up measurement on `3V3_ORIN` (add a discharge FET if it misses) |
| `VDD_IN` | 5-20 V | 4.75-20 V with MODULE_ID high, 5 A max, and ≥ 8 V for the Orin NX's 40 W MAXN_SUPER (DS v1.5+): 12 V meets it |
| CAN | pins 143 `CAN_RX`, 145 `CAN_TX`, 3.3 V | as drawn. DG Table 12-9's SoC column swaps GP17/GP18 against DA-11434 and the DS; the module pin names agree everywhere |
| Ethernet | `GBE_MDI0-3` to T1002 | DG Table 8-3: "connect to magnetics": as drawn |

The socket: footprint `TE_2309409_SODIMM260_H5.2` built from TE's customer drawing 2309409 rev 6
(recommended PCB layout and Detail D: 2 x 130 lands 0.30 x 1.75 mm at 0.5 mm, rows ±4.10 mm from
the datum holes, a 0.25 mm stagger, the key gap 2.50, NPTH Ø1.60 (X) and Ø1.10 (Y) 68.80 apart,
two 3.50 x 4.60 mm hold-down lands 12.00 mm behind the holes, unnumbered), checked side by side
with footprint_compare_drawing, and linked to U901's symbol (pins and pads match, 260).

3D: TE's STEP model of the socket (`c-2309409-1-1-3d.stp`, from ENG_CVM_CVM_2309409-1_1) is linked
to the footprint and checked against the lands (tq #572, [3D models](#3d-models-tq-572)): turned
X +90° (TE draws Y up), the two pegs on the datum holes, the larger one on HX, the hold-downs on
the 12 mm lands, seated on the contact tails (5.16 mm tall). NVIDIA's module envelope (`P3767-pcba-envelop_20230310.stp`) is **not linked**: its origin
and the module's seated height over the socket can't be checked here, and a misplaced body would
mislead the height DRC. The LTC3350's QFN and the SOD123 carry extruded bodies.

| Block | Parts | Why |
|---|---|---|
| Module | U901 Jetson Orin NX, a 5-part symbol (power and control, ground, PCIe/USB/GbE, CAN/UART/I2C/GPIO, CSI/camera) checked against the DS pin list (Orin NX function names; v1.7 re-check above) | Socket TE 2309409-2 (DDR4 SO-DIMM 260P, 5.2 mm); footprint `TE_2309409_SODIMM260_H5.2` from TE's customer drawing (above). The placed U901 picks the footprint up at the next Update From Libraries |
| `VIN_ORIN` | U902 LM5176-Q1 4-switch buck-boost from `LV_PROT`, 12.0 V, 6 A ([below](#the-orins-buck-boost-u902)) | The module takes 4.75-20 V on `VDD_IN` with `MODULE_ID` high (DS v1.7 Table 5-1; R925 pulls it up and D903 keeps U902 off for a legacy 5 V module); 12 V rides through cranking dips and keeps the module's current low |
| Power and reset | `POWER_EN` = U902 PGOOD (`ORIN_PG`) AND `SHUTDOWN_REQ*`: R913 49.9k from `VIN_ORIN` / R914 47k (with the module's 100k pull-down, 4.7 V), D901/D902 BAT54H to either low (0.4 V), 10 nF. `SYS_RESET*`: Q905 2V7002L from `ORIN_SYS_RESET` (1k, 100k down). `SLEEP/WAKE*`: Q906 from `ORIN_SHUTDOWN_REQ`, 10k to `5V_ORIN`. `FORCE_RECOVERY*` -> 100R -> `ORIN_FORCE_RECOVERY_N` (button to GND on the debug connector). `PCIE1_RST*` (3.3 V, 4.7k up on the module, as a GPIO) -> 10k -> `ORIN_HEARTBEAT` | DS 2.6-2.7: the carrier asserts `POWER_EN` only once `VDD_IN` is good, and drops it as soon as the module asserts `SHUTDOWN_REQ*` (open drain to `VDD_IN`): the diode AND does both without the MCU. The MCU's shutdown request is a press of the power key (`SLEEP/WAKE*`, a 5 V input): the OS shuts down, asserts `SHUTDOWN_REQ*`, `POWER_EN` falls, the module asserts `SYS_RESET*`; the MCU then drops `EN_ORIN` (or after its time-out). To start again the MCU cycles `EN_ORIN` (P-8). The MCU's lines reach the module only through FET gates and 10k (P-10). `POWER_EN` at 4.7 V and the force-recovery strap checked against v1.7 and DG-10931 (above) |
| Carrier rails | `3V3_ORIN` U903 LM61460-Q1 from `VIN_ORIN` (as U802), EN = `SYS_RESET*`; `5V_ORIN` U904 TPS7B8150-Q1, EN = `3V3_ORIN` | DS 2.6.1: carrier supplies come up after `SYS_RESET*` goes high, and no I/O may be above 0.5 V before; `SYS_RESET*` (1.8 V) is over the LM61460's 1.33 V EN threshold. At shutdown the 3.3 V I/O must be under 0.5 V 1.5 ms after `SYS_RESET*` (2.6.2): `3V3_ORIN` has no active discharge, so **check its fall time at bring-up** (add a discharge FET if the NVMe's load doesn't do it) |
| NVMe | J902 TE 1-2199230-6, PCIe C4 (`PCIE0`) x4, `PCIE0_TX0-3` -> C 220 nF 0402 -> PERp/n0-3, PETp/n0-3 -> `PCIE0_RX0-3`; REFCLK, CLKREQ*, RST* (3.3 V open drain, pulled up on the module) | Host TX caps on the carrier, none on RX: DG-10931 Table 7-11 for a link to an M.2 connector. `PCIE_WAKE*` not used |
| DAQ CAN | U905 TCAN1044AV-Q1, VCC `5V_ORIN`, VIO `3V3_ORIN`, STB low | The Orin's own CAN (3.3 V pins), in its domain (P-11) |
| Interfaces | `GBE_MDI0-3` to `ETH_ORIN_TRD0-3_P/N` (10_Ethernet); `USB0_D_P/N` to `USB_ORIN_RECOVERY_P/N` (the recovery port); `UART2` to `UART_ORIN_CONSOLE_TX/RX` (**1.8 V**: the debug adapter must be 1.8 V); CSI0-3 to `ORIN_CSI*` ports, `CAM_I2C_SCL/SDA` (3.3 V, 2.2k up on the module) to `GMSL_I2C_*` (11_GMSL2); `CAM0_PWDN` not used | R-30, R-36 |

### The Orin's buck-boost (U902)

TI's application example (SNVSB46B 8.2: 6-50 V to 12 V, 6 A, 300 kHz) re-run for this input,
8-34.2 V (UVLO to the clamp), 12 V, 6 A (72 W, against about 57 W at the Orin's 40 W MAXN
plus its NVMe, rails and the camera):

| Item | Equation (SNVSB46B) | Value |
|---|---|---|
| Frequency | RT (Eq. 5) | 27.4k: 300 kHz |
| Output | 0.8 V x (1 + RFB2/RFB1) (Eq. 12) | 280k/20.0k: 12.0 V |
| Inductor | Lbuck = (34.2 - 12) x 12 / (0.4 x 6 x 300k x 34.2) = 10.8 µH; Lboost = 8² x 4 / (0.3 x 6 x 300k x 144) = 3.3 µH (Eq. 13, 14) | 4.7 µH (as TI, keeps the RHP zero high): ripple 5.5 A at 34.2 V, 1.9 A at 8 V; IL(max) = 12 x 6 / (0.9 x 8) = 10.0 A, peak 10.9 A (Eq. 15, 16). SRP1265A-4R7M: Isat 28 A, Irms 13.5 A, DCR 8.4 mΩ max |
| Sense resistor | 120 mV / 10.9 A = 11 mΩ (boost), 80 mV / 6 A = 13 mΩ (buck) (Eq. 23, 24) | 10 mΩ WSL2512 (1 W): current limit 12 A peak in boost, 8 + 5.5 = 13.5 A in buck at 34.2 V (Eq. 17, 18), under the inductor's Isat; 0.48 W worst case (Eq. 25); CS/CSG through 10R with 1 nF |
| Slope | gm x L / (Rs x Acs) = 2 µS x 4.7 µH / (10 mΩ x 5) = 188 pF (Eq. 26) | 180 pF C0G |
| Soft start | Css x 0.8 V / 5 µA | 100 nF: 16 ms |
| Mode, dither | MODE 93.1k (CCM, hiccup on); DITH to AGND | dither off (EMI: revisit with a DITH cap) |
| Output caps | ripple IOUT x (1 - Vin/Vout) / (C x f) | 10 x 22 µF 25 V X7R 1210 (~110 µF at 12 V): 61 mV at 8 V in; RMS 6 x sqrt(12/8 - 1) = 4.2 A shared by ten |
| Input caps | IOUT/2 = 3 A RMS at D = 0.5 | 5 x 4.7 µF 50 V X7R 1210 + 100 nF |
| Compensation | fRHP = 2 Ω x (1 - 0.33)² / (2π x 4.7 µH) = 30 kHz; fbw = 6 kHz (< fRHP/3, < fsw/20); Rc1 = (2π x 6k / 1.31 mS) x 15 x (5 x 10 mΩ x 110 µF) / 0.667 = 3.56k; fzc = 1.5 x fp(boost) = 1.5 x 2 / (2π x 2 Ω x 110 µF) = 2.2 kHz; Cc1 = 1 / (2π x 2.2k x 3.57k) = 20 nF; Cc2 at 60 kHz = 740 pF (Eq. 38-46) | 3.57k, 22 nF, 680 pF; tune on the bench (load step 1-5 A at 9, 12, 32 V) |
| BIAS, VCC | BIAS from `VIN_ORIN` (12 V > 8 V switch-over): VCC from the output, less loss at 32 V in | VCC 1 µF, BOOT1/2 100 nF |
| FETs | NVMFS6H836NL (80 V, 6.2 mΩ at 10 V, AEC-Q101, RθJA 40.7 °C/W on 650 mm²) for all four (Q901-Q904): the input pair sees 34.2 V plus ringing, the output pair 12 V | Worst losses (Rds 9.3 mΩ hot, tr + tf ~30 ns): QH1 at 32 V buck 0.13 W conduction + 0.86 W switching = 1.0 W, Tj 126 °C at 85 °C; QL2 at 8 V boost 0.25 + 0.49 = 0.74 W; QH1 at 8 V 0.75 W; QH2 0.5 W; QL1 0.21 W. All under 175 °C with the datasheet's copper; the layout gives each FET its own pour |
| Controller | gate drive ~2 x 26 nC x 300 kHz x 12 V = 0.19 W, RθJA 32.6 °C/W | +6 °C |

Efficiency about 93 % at 12 V in and full load (losses ~4.5 W at 8 V in: FETs 2.2 W,
inductor 0.84 W, sense resistor 0.48 W, controller 0.2 W). `LV_PROT` current at 9 V and
57 W: 6.8 A.

## The network (10_Ethernet)

Drawn on `altium/10_Ethernet` (tq #518) from the KSZ9477S data sheet (DS00002392C: pins
Table 3-1, straps 3.2.1, PTP 4.6, clock 4.9, power 4.10 and Figure 4-10, reset 7.1, magnetics
7.2, supply currents Table 6-1, power-up timing Table 6-12). Everything is in the network
domain (`EN_NET`/`PG_NET`, 02_Rails) except the MCU-side buffer U1007 and the pull-ups to
`3V3_MCU`.

| Block | Parts | Why |
|---|---|---|
| Switch | U1001 KSZ9477STXI, TQFP-128 EP, placed in four parts (tq #522): A ports 1-4, B port 5 (spare, No ERC), clock, bias, reset, management, PTP and port 7 (No ERC), C port 6 (No ERC) and the LED/strap pins, D power. Its symbol went in with the pin-table check off for that one build (Q20); footprint `QFP40P1600X1600X120-129N` (IPC-7351B N from Figure 8-2, C04-418B: lands 0.25 x 1.45 mm, span 15.3 mm, exposed-pad land 10.15 mm; audited against the drawing, no findings). Microchip's own pattern (Figure 8-3, C04-2418B) is 0.20 x 1.54 on 15.40 with a 10.50 mm pad and 0.33 mm thermal vias at 1.20 mm: same span within 0.1 mm; at layout, check the 0.15 mm gap between 0.25 mm lands against the fab's mask web and narrow them to Microchip's 0.20 if needed | Five integrated 1000BASE-T PHYs and a 1588v2 transparent clock in one part; ports 6 (RGMII) and 7 (SGMII) unused, `S_REXT` 191R, `ISET` 6.04k (pin table). θJA 14.4 °C/W on 4 layers, 11.3 on 6: 2.5 W is +36 °C, 121 °C at 85 °C ambient against 125 °C, so **use 6 layers or a heatsink pad** |
| Ports | P1 CM5 (T1001, `ETH_CM5_TRD0-3`), P2 Orin (T1002, `ETH_ORIN_TRD0-3`), P3 OS1 (T1003, `ETH_LIDAR_TRD0-3`), P4 debug (T1004, `ETH_DEBUG_TRD0-3`), P5 spare | Pair A-D to TRD0-3; auto MDI-X and pair swap correction on every PHY. P5 open and powered down in software, kept for a second LiDAR or a radio |
| Magnetics | T1001-T1004 HALO TG111-E001J24LF (J24, IPC-7351B lands from HALO's drawing) | DS 7.2: 1:1 transformer at every line interface, 350 µH OCL, 1500 Vrms; separate chip-side centre taps, each 100 nF to GND. On-board links: the module side's taps 100 nF to GND too. External links: Bob Smith 75R x 4 to 1 nF 2 kV to `CHASSIS` (the connector shells on 12) |
| Clock | Y1001 25 MHz ABM8 (the MCU's part, ±20 ppm against the switch's ±50), 2 x 12 pF C0G | DS 4.9.1. `SYNCLKO` (25 MHz from the crystal) to TP1004 through 33R: measure the clock without loading the crystal |
| Management | U1005, U1006 SN74LVC2G17-Q1 on `3V3_NET` (SCK, MOSI, CS in; 2A tied high), U1007 on `3V3_MCU` (SDO, `INTRP_N` out), 33R in each line; `SDI` 4.7k, `INTRP_N` 4.7k, `SDO` 100k, `PME_N` 10k to `3V3_NET`; `NET_SPI_CS` 10k to `3V3_MCU` | Ioff on both sides: neither domain back-powers the other (P-10) |
| Straps | R1032-R1038 10k to `3V3_NET` on LED2_0, LED2_1, LED3_1, LED4_0, LED4_1, LED5_1 and SYNCLKO; IBA left to its internal pull-down; LED1_0/LED1_1 and RXD6_0-3 left at their internal defaults | DS 3.2.1, Table 3-3, sampled at `RESET_N`'s rising edge: [LED4_1, LED3_1] = 11 SPI management, LED5_1 = 1 switch forwards from reset, LED2_1 = 1 normal link-up, [LED4_0, LED2_0] = 11 auto-negotiation, SYNCLKO = 1 (SGMII "must be strapped high"; `INTRP_N`'s 4.7k does the same for its strap). These are the defaults, but the internal pulls are weak and these set how the network comes up with no MCU, so they are held by resistors. 10k is the DS's 1-10k for a strap high and leaves the LED outputs free |
| Reset | 10k to `3V3_NET`, 10 µF, D1002 BAT54H (Figure 7-2); Q1002 2V7002L from `NET_RESET` (1k, 100k down); U1002 PGOOD | `RESET_N` stays low until `1V2_NET` is in regulation, then 100 ms (RC) against the 10 ms Table 6-12 asks; the MCU can reset the switch on its own |
| PTP | `GPIO_1` (1588 event in/out) to TP1003 | The switch clock's pulse for bring-up (PTP offset measured against the CM5's `SYNC_OUT`) |
| `1V2_NET` | U1002 LMR36015-Q1 from `LV_PROT`, EN `PG_NET`, 400 kHz, L1001 10 µH SRP6060FA, 4 x 22 µF, 100k/499k (1.200 V), CFF 20 pF; TP1001 | Table 6-1: DVDDL 750 + AVDDL 460 + VDDLS 15 mA = 1.23 A at full gigabit load, under 1.5 A. 34.2 V in: on-time 88 ns at 400 kHz against 83 ns max t(ON-MIN) (Eq. 2: no foldback below 36 V). Enabled by `3V3_NET`'s power good, so it comes up after 3.3 V and falls with it (Note 3: core down first or together) |
| `2V5_NET` | U1003 TLV76701 from `3V3_NET`, 21.5k/10.0k (2.52 V), 1 µF in, 10 µF out; TP1002 | AVDDH 330 + VDDHS 20 mA = 0.35 A: 0.28 W |
| Decoupling | `1V2_NET` 3 x 22 µF + 20 x 100 nF, `2V5_NET` 2 x 22 µF + 9 x 100 nF, `3V3_NET` (VDDIO) 10 µF + 3 x 100 nF | Figure 4-10, one 100 nF per supply pin; placed at the pins in layout |
| `LIDAR_PWR` | U1004 LM5060-Q1 + Q1001 NVMFS6H836NL from `LV_PROT`; RS 3.32k, CTIMER 68 nF, UVLO tied to EN, OVP to GND; C 100 nF 100 V in and out, D1001 NRVBS3100T3G output clamp, TP1005; `EN_LIDAR` 100k down, `PG_LIDAR` (nPGD) 10k to `3V3_MCU` | OS1 rev7: 9.5-51 V, 14-20 W, 28 W peak starting at -40 °C, so 3 A at 9.5 V. Trip 53 mV ±14 mV over 6.2-9.3 mΩ: 4.1 A minimum (hot), latch-off after 12 ms; the MCU re-arms it by toggling `EN_LIDAR`. 85 mW in the FET at 3 A. No OVP: `LV_PROT` is clamped at 34.2 V, under the OS1's 51 V |

PTP scheme ([Decisions log](#decisions-log), Q5): the CM5 is the grandmaster, its PHC
disciplined by the VectorNav's PPS (GPIO6, `pps-gpio`) and GNSS time (UART2); the switch is
an end-to-end transparent clock (one-step or two-step, DS 4.6), which the MCU sets up over
SPI after each `EN_NET`; the Orin's MAC, the OS1 and the debug laptop are PTP clients. The
KSZ9477 needs 100 or 1000 Mbit/s on every PTP port (DS 4.6). The OS1 also takes
`LIDAR_SYNC`, the CM5 PHY's `SYNC_OUT`, if PTP isn't enough.

## The camera (11_GMSL2)

Drawn on `altium/11_GMSL2`: the PoC power in tq #518, the deserializer in tq #519 from the MAX9296A data sheet (19-100424 Rev 0, 11/18, 298 pages).

| Block | Parts | Why |
|---|---|---|
| PoC power | U1101, U1102 TPS1H200A-Q1 from `VIN_ORIN` (12 V) to `POC_CAM0`, `POC_CAM1`; CL 4.02k (0.5 A), IN and DIAG_EN 10k to `3V3_ORIN`, FAULT 10k to `3V3_ORIN` to TP1102/TP1104; 100 nF 100 V in and out; TP1101/TP1103 | The ZED X takes 6-30 V over the coax and draws 1.46 W typical, 1.48 W max at 12 V (0.122 A); the ZED Link cards output 12 V (Stereolabs, "GMSL2 power requirements"). The PoC is on only while the Orin's carrier I/O rail is |
| Deserializer | U1103 MAX9296A (MAX9296AGTM/V+, 48-TQFN 7 x 7, AEC-Q100, -40 to +105 °C), the ZED Link Mono's part. Link A to CSI-2 port A (`ORIN_CSI0_D0/D1`, `ORIN_CSI1_D0/D1`, clock `ORIN_CSI0_CLK`), link B to port B (`ORIN_CSI2/3`, clock `ORIN_CSI2_CLK`); `CSI1_CLK` and `CSI3_CLK` unused on 09 (No ERC). I2C (MFP11/MFP12) on `GMSL_I2C_SDA/SCL`, the module's `CAM_I2C` (2.2k to 3.3 V on the module) | Pin Description p. 16-20 (the symbol passed the pin-table check), Table 2 p. 22, Tables 10 and 11 p. 44-45. **No footprint**: the data sheet points to outline 21-0144 and land pattern 90-0130 on maximintegrated.com, which refuses scripts (HTTP/2 reset, 2026-12-26) |
| Straps and clock | CFG0 R1110 10.0k 1 % to GND (0x90, I2C), CFG1 R1111 10.0k to GND (coax, GMSL2, 6 Gbps), R1 open on both (Tables 10, 11); XRES R1109 402R 1 %; Y1101 25 MHz ABM8 (the MCU's crystal, ±20 ppm against ±200 ppm), C1116/C1117 15 pF; `PWDNB` R1118 10k to `3V3_ORIN` | CL 10 pF = (C + 3 pF)(C + 1 pF)/(2C + 4 pF) + 2 pF stray (CIN_X1 3 pF, CIN_X2 1 pF): C = 14 pF, 15 pF fitted (+0.5 pF, a few ppm). `PWDNB`'s VIH is 0.7 x VDDIO = 2.31 V and the Orin's `CAM0_PWDN` is 1.8 V CMOS (DS-10712 v1.7), so the deserializer runs whenever its rails are up and is reset over I2C (RESET_ALL); `GMSL_PWDN` is no longer used. LOCK (MFP1) to TP1105, ERRB (MFP4) to TP1106 (open drain, 40k up inside) |
| Coax and line | C1118/C1120 100 nF 50 V 0603 in series with SIOAP/SIOBP to `GMSL2_CAM0/1` (CLINK, Table 2: 0.1 µF in GMSL2); SIOAN/SIOBN AC-terminated: 100 nF + 49.9R to GND ("any unused SIO pins must be AC-terminated with 50 Ω", p. 35) | 50 V because the coax side carries the 12 V PoC. Line-fault detection (LMN0-3) can't be used with PoC (p. 35): MFP7-10 left open (1M pull-downs inside) |
| Supplies | `1V2_GMSL`: U1104 LMR36015-Q1 from `VIN_ORIN`, EN `3V3_ORIN`, 400 kHz, L1101 10 µH SRP6060FA, 4 x 22 µF, 100k/499k (1.200 V), CFF 20 pF, TP1107 (the `1V2_NET` block of 10). `VTERM` through FB1101. `1V8_GMSL`: U1105 TLV76701 from `3V3_ORIN`, 12.4k/10.0k (1.79 V), TP1108. Decoupling per Table 2: 10 nF at each VDD18, VTERM and VDDIO pin, 100 nF at VDD and CAP_VDD, 10 µF bulk on each | Two 6 Gbps links: VDD 240 mA typ / 550 mA max at 1.05-1.26 V, VDD18 150/190 mA, VTERM 33/50 mA (p. 7): about 1.1 W worst case. 12 V to 1.2 V at 400 kHz is a 250 ns on-time, over the 83 ns minimum. VDD18's 25 mVp-p noise limit (Table 1) is why it is an LDO. The rails follow `3V3_ORIN`, which follows `SYS_RESET*`, so no camera I/O is up before the module (DG-10931 6.1). The parts may power up in any order (p. 46) |
| PoC filter | On `12_Connectors` beside J1214 (tq #522), one per link: `POC_CAMx` (now a port on 11 and 12) - C1204/C1205 4.7 µF 50 V 1210 to GND - L1203/L1206 LQW43FT180M0HL 18 µH with R1206/R1207 1.0k 0603 across it - L1202/L1205 LQW32FT2R2M0HL 2.2 µH - L1201/L1204 LQW32FT2R2M0HL 2.2 µH - `GMSL2_CAMx` (the FAKRA centre pin, coax side of C1118/C1120). Footprints from Murata's recommended lands (11.1): `MURATA_LQW32FT` 0.9 x 2.5 mm pads, 2.2 mm gap; `MURATA_LQW43FT` 0.98 x 3.2 mm, 2.94 mm gap. **Validate on the bench** (note on the sheet): S-parameters of the tap against the GMSL2 channel limits and the link's eye / LOCK / ERRB at 6 Gbps forward, 187.5 Mbps reverse, camera powered | Designed without ADI's PoC guide (restricted; the user agreed, 2026-12-26). The network is Murata's Bias-T M-3L-800-0, which Murata lists as an ADI GMSL3-approved configuration (GMSL3 approval covers GMSL2) from ADI's public GMSL2/3 hardware guide circuit names (murata.com, "PoC solutions for GMSL"). Rated 800 mA at 105 °C; parts (JELF243A-9147G, -9156A, AEC-Q200, -40 to +125 °C): LQW32FT2R2M0HL 0.19 Ω, SRF ≥ 200 MHz, 1000 mA for ±30 % L, 880 mA at 105 °C; LQW43FT180M0HL 0.16 Ω, SRF ≥ 40 MHz, 800 mA for ±30 % L, 845 mA at 105 °C. Load: the ZED X's 1.48 W at 12 V, 0.12 A; U1101/U1102 limit at 0.5 A, so the smallest saturation-type rating (800 mA) is 1.6x the worst-case current and 6.6x the load. DC drop 0.54 Ω x 0.12 A = 66 mV. Impedance: the two 2.2 µH coils give ≥ 1.4 kΩ from 50 MHz up to their 200 MHz SRF and stay capacitive-high above it (forward 3 or 6 Gbps, Nyquist 1.5/3 GHz); the 18 µH coil covers the reverse channel's low end (≈ 0.1 kΩ at 1 MHz, 1.1 kΩ at 10 MHz), its 1.0k flattens its 40 MHz resonance. No ferrite bead: none is in the approved configuration and adding one changes it. The 1.0k is Murata's R3 for this row (read as across L3, as ADI's PoC circuits damp their inductors); confirm in Murata's Bias-T viewer and on the bench. Layout: L1201/L1204 right on the 50 Ω trace between the FAKRA and C1118/C1120, no stub |
| Channel | the ADI GMSL2 channel specification (the copy Stereolabs publishes) | Insertion and return loss limits for the coax, connectors and the PCB trace to the FAKRA: 50 Ω, short |

## Interfaces

Every signal that leaves the board. Direction is the board's. "Domain" is who owns it.
"Group" is the connector group ([Connectors](#connectors)). "Source" is where the repo shows
the signal; **new** means nothing in the repo has it yet (it comes from a requirement above).
The KiCad sheet pins carry these names.

### Power

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-1 | `LV_IN` | power, GLV 9-32 V | in | power | PWR | R-35; `renode/board.py` (12 V) |
| IF-2 | `LV_GND` | power return | in | power | PWR | R-35 |
| IF-68 | `ACT_IN` | GLV switched by the GLVMS, the DSMS, the RES relay and the EBS relay; feeds `ACT_PWR` (actuator drivers only) | in | actuators | PWR | **new**: DV DT.2.1, DT.3.2.1b |

### Tier 1: analog (the MCU's ADC)

IF-3 to IF-9 are the **fallback pedal group: fitted only if the front node is not used**.
With the front node they come over the FRONT bus (IF-45). Front ends: 05_MCU_Analog
([The MCU's analog and digital inputs](#the-mcus-analog-and-digital-inputs)); the connector
nets carry these names, the MCU side is `ADC_*`.

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-3 | `APPS1` | analog 0-5 V, pulled down by the 36.2k divider (fallback) | in | MCU | FRONT | `hardware.md` ADS1018 AIN1, J1.12 |
| IF-4 | `APPS2` | analog 0-5 V, pulled down by the 36.2k divider (fallback) | in | MCU | FRONT | `hardware.md` AIN0, J1.11 |
| IF-5 | `BSE` | analog 0-5 V, pulled down by the 36.2k divider (fallback) | in | MCU | FRONT | `hardware.md` AIN2, J1.21 |
| IF-6 | `STEER_ANGLE` | analog 0-5 V (fallback) | in | MCU | FRONT | `hardware.md` AIN3, J1.20 |
| IF-7 | `SENS_5V_A` | 5 V sensor supply, current-limited (fallback) | out | MCU | FRONT | R-5 (APPS1, BSE) |
| IF-8 | `SENS_5V_B` | 5 V sensor supply, current-limited (fallback) | out | MCU | FRONT | R-5 (APPS2, steering): Q8, two supplies |
| IF-9 | `BRAKE_PRESS_F` | analog 0.5-4.5 V (fallback) | in | MCU | FRONT | **new**: R-6 |
| IF-10 | `BRAKE_PRESS_R` | analog 0.5-4.5 V | in | MCU | REAR | **new**: R-6 |
| IF-11 | `EBS_PRESS_1` | analog 0.5-4.5 V | in | MCU | REAR | **new**: R-15 (Q9) |
| IF-12 | `EBS_PRESS_2` | analog 0.5-4.5 V | in | MCU | REAR | **new**: R-15 (Q9) |
| IF-13 | `SDC_BSPD_IN` | shutdown circuit, into the BSPD's contact; sensed by the MCU | bidir | BSPD | ACC | `hardware.md` J1.3 `SDC_COMMON`, Teensy A1 |
| IF-14 | `SDC_BSPD_OUT` | shutdown circuit, out of the BSPD's contact; sensed by the MCU | bidir | BSPD | ACC | `hardware.md` J1.2 `SDC_NO`, Teensy A0 |
| IF-15 | `BSPD_HALL` | analog, the TS current sensor | in | BSPD | ACC | `hardware.md` J1.15 (to the BSPD only) |
| IF-16 | ~~`BSPD_RESET`~~ | dropped: the BSPD clears only at power-on (EV.8.2.3, Q17) | | BSPD | | `hardware.md` J1.4 (rev5's button) |
| IF-17 | `AIN_SPARE_1` | analog 0-5 V | in | MCU | FRONT | `hardware.md` J1.9, Teensy A11 |
| IF-18 | `AIN_SPARE_2` | analog 0-5 V | in | MCU | FRONT | `hardware.md` J1.10, A10 |
| IF-19 | `AIN_SPARE_3` | analog 0-5 V | in | MCU | REAR | `hardware.md` J1.22, A14-A17 |
| IF-20 | `AIN_SPARE_4` | analog 0-5 V | in | MCU | REAR | `hardware.md` J1.23 |
| IF-21 | `AIN_SPARE_5` | analog 0-5 V | in | MCU | REAR | `hardware.md` J1.30 |
| IF-22 | `AIN_SPARE_6` | analog 0-5 V | in | MCU | REAR | `hardware.md` J1.31 |
| IF-62 | `BSPD_BRAKE_PRESS` | analog 0.5-4.5 V, the BSPD's own brake sensor | in | BSPD | REAR | **new**: R-8, Q16 |
| IF-63 | `BSPD_SENS_5V` | 5 V from the BSPD's supply, to its two sensors | out | BSPD | ACC, REAR | **new**: R-8 |

The BSPD's four state lines (`BSPD_FAULT`, `BSPD_CURRENT_HIGH`, `BSPD_BRAKE_HIGH`,
`BSPD_SENSOR_OK`; rev5's `FAULT_HIGH`, `Hall_OK_HIGH`, `BSE_OK_HIGH` plus the sensor check)
are on the board, from the BSPD sheet to the MCU.

### BSPD test (off the board, by the current sensor)

| ID | Name | Type | Where | Source |
|---|---|---|---|---|
| IF-66 | BSPD test coil | a wire or coil through the BSPD's current sensor, separate from the TS conductor | the accumulator, at the sensor | FSAE EV.8.7.5a |
| IF-67 | `CS+`, `CS-` | two 4 mm shrouded banana jacks, not red, not black, labelled CS+ and CS-, feeding IF-66 | the ACC harness side, reachable at Active Inspection | FSAE EV.8.7.5b, EV.8.7.6 |

### Tier 1: digital inputs

GLV level (0 or 9-32 V); 33k/22k, BAT54S clamp and an SN74LVC2G17-Q1 Schmitt buffer each
(05_MCU_Analog). The connector net is `<name>_EXT`; the name below is the MCU side.

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-23 | `DSMS_SENSE` | digital, GLV level | in | MCU | COCKPIT | `driverless.hpp` `Inputs::dsms_on`; DV DT.1.1.3 |
| IF-24 | `RES_GO` | digital (or the receiver's CAN, Q6) | in | MCU | REAR | `Inputs::go`; DV DD.3.2.2 |
| IF-25 | `RES_STOP_SENSE` | digital, the RES relay's state | in | MCU | REAR | `Inputs::remote_stop`; DV DT.3.3 |
| IF-26 | `EBS_STATE` | digital, armed/activated (or from IF-11/12) | in | MCU | REAR | `Inputs::ebs`; DV DT.3.2 (Q9) |
| IF-27 | `TS_ACTIVE_SENSE` | digital, from the ACU (backs up its CAN) | in | MCU | ACC | `Inputs::ts_active`; FSAE EV.10.4.2 |

### Tier 1: safety outputs (MCU only, P-4, P-5)

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-28 | `DV_RELAY_COIL` | high side, relay coil (relay location Q4) | out | MCU | REAR | `Outputs::close_relay`; DV DT.4, DO.2.3 |
| IF-29 | `EBS_VALVE_1` | high side, solenoid | out | MCU | REAR | **new**: the EBS startup check, R-15 (Q9) |
| IF-30 | `EBS_VALVE_2` | high side, solenoid | out | MCU | REAR | **new**: R-15 (Q9) |
| IF-31 | `INV_EN_FL` | digital enable | out | MCU | FRONT | R-21 (Q7) |
| IF-32 | `INV_EN_FR` | digital enable | out | MCU | FRONT | R-21 |
| IF-33 | `INV_EN_RL` | digital enable | out | MCU | REAR | R-21 |
| IF-34 | `INV_EN_RR` | digital enable | out | MCU | REAR | R-21 |
| IF-35 | `STEER_EN` | digital enable, high side from `ACT_PWR` | out | MCU | FRONT | R-16; `vcu_dv_actuators` steering enable |

The drivers are on 06_Safety_Outputs ([Safety outputs and the watchdog](#safety-outputs-and-the-watchdog)):
each MCU command line goes through the `SAFE_EN` gate to a TPS4H160B-Q1 high side; the
connector net is `<name>_EXT` (`DV_RELAY_COIL_EXT`, ...). IF-28, IF-31 to IF-34 switch
`LV_PROT`; IF-29, IF-30 and IF-35 switch `ACT_PWR` (DT.2.1), so `STEER_EN` is a GLV-level
enable that disappears with the DSMS or the RES as well as with the MCU.

### MCU: other outputs

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-36 | `RTD_BUZZER` | high side | out | MCU | COCKPIT | `hardware.md` J1.26 `RTDBuzz`, Teensy 9 |
| IF-37 | `ASSI_YELLOW` | high side, lamps (the 2027 DSSI) | out | MCU | REAR | `Outputs::light`; DV DT.1.3, DO.1.1.3 |
| IF-38 | `ASSI_BLUE` | high side, lamps (the 2027 DSSI) | out | MCU | REAR | `Outputs::light`; DV DT.1.3, DO.1.1.3 |
| IF-39 | `DV_ALERT_SOUND` | high side | out | MCU | COCKPIT | `Outputs::alert_sound`; DV DT.1.4.2 |
| IF-40 | `LOWSIDE_1` | low side, pump/fan (NCV8406B, ≤ 1.5 A continuous) | out | MCU | REAR | `hardware.md` J1.13 |
| IF-41 | `LOWSIDE_2` | low side, pump/fan (NCV8406B, ≤ 1.5 A continuous) | out | MCU | REAR | `hardware.md` J1.25 |

### CAN

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-42 | `CAN_ACC_H/L` | CAN FD transceiver, classic 500k today (FDCAN1) | bidir | MCU | ACC | `cars.toml` `buses.ACC` |
| IF-43 | `CAN_INV_H/L` | CAN FD transceiver, classic 500k (vendor devices) (FDCAN2) | bidir | MCU | FRONT, REAR (the dash on the front run) | `cars.toml` `buses.INV` |
| IF-44 | `CAN_DAQ_H/L` | CAN FD, 1M today; FD on the next car (TCAN4550-Q1 on SPI2, Q11) | bidir | MCU, CM5, Orin | FRONT, REAR | `cars.toml` `buses.DAQ`; `protocols/DESIGN.md` |
| IF-45 | `CAN_FRONT_H/L` | CAN FD, the front node's private bus (FDCAN3) | bidir | MCU | FRONT | front node (2026-12-25); was the spare fourth bus |
| IF-64 | `FRONT_PWR` | LV out to the front node, eFuse, MCU-switchable, on by default | out | MCU | FRONT | **new**: front node |

Each bus has a split 120 Ω terminator on the board (2 x 60.4 Ω and 4.7 nF), switched by a
2-pole DIP switch (no MCU pin: it's a harness setting; [The CAN buses](#the-can-buses)). With
the board near the main hoop (Q2) it ends ACC and FRONT and is a pass-through or an end on
INV and DAQ depending on the harness.

### Ethernet and time

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-46 | `ETH_LIDAR` (`ETH_LIDAR_TRD0-3_P/N`, line side of T1003) | 1000BASE-T, automotive connector | bidir | network | SENSORS | `sim/AUTONOMY.md` (OS1, Ethernet) |
| IF-47 | `LIDAR_PWR` | power out, LM5060-Q1 + FET, 4.1 A trip; `CHASSIS` for the shield | out | network | SENSORS | R-31 |
| IF-48 | `LIDAR_SYNC` | PPS out to the OS1's sync input | out | CM5 | SENSORS | R-28 (only if PTP isn't enough) |
| IF-49 | `ETH_DEBUG` (`ETH_DEBUG_TRD0-3_P/N`, T1004) | 1000BASE-T | bidir | network | DEBUG | `car-computer.nix` (SSH, Foxglove 8765, offload 3000) |

### Camera

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-50 | `GMSL2_CAM0` | GMSL2 coax (FAKRA Z), power over coax (`POC_CAM0`, 12 V, 0.5 A) | bidir | Orin | SENSORS | R-30 |
| IF-51 | `GMSL2_CAM1` | GMSL2 coax, spare | bidir | Orin | SENSORS | `sim/AUTONOMY.md` (teams fit up to three cameras) |

### INS

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-52 | `VN_RS232_TX/RX` (MCU side `VN_UART1_TX/RX`) | RS-232 (the VN-300 Rugged's serial 1, UM005 2.2.2) through U1205 MAX3232E-Q1, USART2 | bidir | MCU | SENSORS | R-22 (ground speed for regen and TC) |
| IF-53 | `VN_UART2` | UART, 3.3 V (or SPI) | bidir | CM5 | SENSORS | `vectornav.nix` `uart`; R-29 |
| IF-54 | `VN_SYNC_OUT` | the VN's time pulse | in | CM5 | SENSORS | `car-computer.nix` `clockFromVectornav` (Q5) |
| IF-55 | `VN_PWR` | power out, eFuse | out | MCU | SENSORS | R-29 |
| IF-69 | `GSS_PWR` | power out, 12 V, 0.5 A (U104) | out | MCU | COCKPIT (J1209-6) | **new**: R-22, ground speed |
| IF-70 | `GSS_RS232_TX/RX` | RS-232, U1205 channel 2 to the MCU's UART9 (PG1 TX, PD14 RX); return J1209-5 | bidir | MCU | COCKPIT (J1209-7, -8) | **new**: R-22, the OPS243-A-CW-R2 |

### USB and debug

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-56 | `USB_TELEMETRY` | USB 2.0 host, VBUS out | bidir | CM5 | SENSORS | R-32 |
| IF-57 | `USB_CM5_BOOT` | USB 2.0 device (rpiboot) | bidir | CM5 | DEBUG | R-36 |
| IF-58 | `USB_ORIN_RECOVERY` | USB 2.0 device, with the recovery strap | bidir | Orin | DEBUG | R-36; `software/os` (jetpack-nixos flashing) |
| IF-59 | `UART_CM5_CONSOLE` | UART 3.3 V | bidir | CM5 | DEBUG | R-36 |
| IF-60 | `UART_ORIN_CONSOLE` | UART 3.3 V at J1217 (`ORIN_CON_TX/RX_3V3`), shifted from the module's 1.8 V by U1203/U1204 | bidir | Orin | DEBUG | R-36 |
| IF-61 | `SWD_MCU` | J4, a 10-pin 1.27 mm Cortex debug header: SWDIO, SWCLK, SWO, NRST, VTref; J5, the BOOT0 jumper | bidir | MCU | DEBUG | R-36; on the MCU sheet |
| IF-65 | `MCU_CONSOLE_TX/RX` | UART 3.3 V (USART3) | bidir | MCU | DEBUG | R-36 |

70 interfaces (two of them, IF-66 and IF-67, off the board). On the board, not at a
connector: the module links (CM5 and Orin to the switch, the CM5's SPI to the MCU, the MCU's
power/reset/heartbeat lines to each module, the deserializer's CSI-2 into the Orin), the IMU
and the DAQ controller on the MCU's SPI, the BSPD's state lines, the NVMe slots.

### What rev5 had that this drops

- Teensy 36/37 (`CS2`/`CS3`, open drain to J1.8/J1.29): unused (`hardware.md`). Not carried.
- The ADS1018 and its TXB0104 level shifter: replaced by the H723's 16-bit ADC (R-4).
- The TLV9004/NCV20074 input buffers: each channel is a divider with a 100 nF reservoir and a
  Schottky clamp instead (05_MCU_Analog).
- The ITS4100S buzzer high side: all high sides are TPS4H160B-Q1 with current sense.

## Power

### The LV input

9-32 V continuous (Q1, decided), reverse-polarity protected, surge-clamped, behind an
eFuse: `LV_PROT`. That covers a 12 V lead-acid or 4S LiFePO4 pack and a 24 V one. The repo
has 12 V nominal (`firmware/vcu/renode/board.py`) and the ACU's GLV voltage and current
(`acu_glv_voltage`, `acu_glv_current` up to 8.25 A); the battery itself is Q12.

The Orin NX takes 5-20 V, so `VIN_ORIN` can't come straight from a 32 V input: a 4-switch
buck-boost to 12 V (it also rides through cranking dips at the low end).

Drawn on `altium/01_Power_Input` (TI SNOSDF6, the 24 V battery case of its section 8.4.3,
since this input goes to 32 V):

- **TVS:** SMBJ40A and SMBJ28A back to back (D101, D102) on `LV_IN`. Positive surges clamp at
  65.5 V (64.5 V at 9.3 A, 10/1000 µs, plus a forward drop), inside the controller's 70 V on
  A and VS; negative ones at about -46 V, so C to A stays under its 85 V with 32 V on the
  output. The SMBJ28A stands off a -32 V reversed battery. (Bourns SMBJ isn't AEC-Q101.)
- **LM74930-Q1** (U101, AEC-Q100) with two NVMFS6H836NL (80 V, 6.2 mΩ, AEC-Q101) in common
  source: Q101 (HGATE) is the load switch and surge stopper, Q102 (DGATE) the ideal diode
  for reverse polarity and hold-up. OVCLAMP is tied to OV with the divider on SW, so a surge
  is clamped at **34.2 V** on `LV_PROT` (107k/1.91k, 0.6 V) for the circuit-breaker time and
  then cut; every part downstream is rated 36 V (LM61460-Q1, 42 V tolerant) or more. UVLO
  from `LV_IN`, 107k/7.87k: off below **8.0 V**. Current: R101 1 mΩ (WSL2512), RSET 49.9 Ω;
  the short-circuit comparator's 20 mV is **20 A**; RILIM 23.2k (R110, tq #558) sets the circuit breaker at
  **25.8 A** (12·RSET/(ILIM·RSNS)); over the OCP comparator's 1.08-1.32 V, the 82-97 gain and
  ±2.1 mV offset that is **19.1-32.7 A**, against the **17.6 A** worst case at 9 V (128 W /
  9 V = 14.2 A, the `LV_PROT` high-side loads 3.2 A, the GSS 0.2 A). The short-circuit
  comparator gets R121 1.82k in ISCP (Eq. 6): 20 mV + 1.82k x 11 µA = **40 A** (34.7-43.8 A),
  above the breaker's maximum. **Latch-off** (SNOSDF6 7.3.5): R120 100k across C110 68 nF;
  the breaker still trips in 1.0-1.7 ms (85 µA into 100k ∥ 68 nF to 1.2 V), and the retry
  current (2.97 µA x 100k = 0.3 V) can no longer reach V(TMR_FLT), so Q101 stays off until
  VS is power-cycled (the GLVMS) or EN toggles. Side effect (Q27): the over-voltage clamp's
  timer (4.5-6.6 µA x 100k = 0.45-0.66 V) no longer reaches V(TMR_OC), so a sustained input
  above 34.2 V is clamped by Q101 for as long as it lasts instead of being cut after the
  timer. At 17.6 A Q101 and Q102 each dissipate 1.9 W (6.2 mΩ) to 2.9 W (9.3 mΩ hot): Tj ≤
  150 °C at 85 °C ambient needs RθJA ≤ 22 °C/W, so each gets a 2 oz pour with thermal vias at
  layout. The `LV_IN` contacts carry 8.8 A each of 13 A at 17.6 A. Inrush: C102 47 nF on Q101's gate with the
  55 µA HGATE source ramps `LV_PROT` at about 1.2 V/ms (about 0.2 A into the rails' input
  capacitance). C109 1 µF on CAP, C108 1 µF on VS through 10 Ω. Thermal: Q101 and Q102 each
  dissipate 1.0 W at 12.7 A (6.2 mΩ) and need copper; Q101's SOA during a long clamp is the
  limit (the breaker cuts after 1 ms).
- **`LV_FAULT`**: U101's open-drain FLT (UV, OV, overcurrent, short), pulled up to `3V3_MCU`;
  it goes to PG2 on the MCU sheet (an input; tq #516).
- **`LV_SENSE`**: 140k/10k from `LV_PROT` (36 V reads 2.4 V on the 2.5 V reference) with
  100 nF, to ADC3.
- **No board fuse.** The GLV fuse at the battery (T.9.2.2) and the harness' own (EV.7.6.6)
  protect the wiring; on the board, U101's breaker and short-circuit trip open Q101. A
  fuse for a shorted Q101 would need a DC rating of 32 V or more at 15-20 A (EV.7.6.2);
  open: add one if the ESF reviewers ask.

**Actuator power and DT.2.1.** DT.2.1 (2027 DV supplement): with the DSMS or the LVMS off,
power to all steering and brake actuators must be removed; DT.3.2.1b: the EBS is supplied
directly through the GLVMS, the DSMS, the RES relay and the EBS relay. The EBS valves'
drivers are on this board (IF-29, IF-30), so their supply does pass through it: it comes in
on its own pin, **`ACT_IN`** (IF-68), wired in the harness from the GLVMS through the DSMS,
the RES relay and the EBS relay, and leaves as **`ACT_PWR`** after a TVS (SMBJ36A) and a
reverse-blocking Schottky (NRVBS3100T3G, 100 V 3 A). `ACT_PWR` feeds only actuator drivers
(the EBS valves, and the steering actuator's supply if it is routed through the board),
never `LV_PROT`. Switching either master switch off removes it in hardware, whatever the MCU
does. The steering actuator's driver is off the board; its power comes from the same
switched feed in the harness.

### Rails

Drawn on `altium/02_Rails` (the BSPD's supply too, so the power tree is on one sheet;
`5V_BSPD` goes to the BSPD sheet as a power net). "Sheet" says which are drawn. Currents
are the design maxima; thermals at 85 °C ambient.

| Domain | Rail | From | Part | Feeds | Notes | Sheet |
|---|---|---|---|---|---|---|
| input | `LV_PROT` | `LV_IN` | LM74930-Q1, 2 x NVMFS6H836NL | every domain, the BSPD | 9-32 V, clamped at 34.2 V, breaker 16 A; `LV_SENSE`, `LV_FAULT` ([The LV input](#the-lv-input)) | 01 |
| actuators | `ACT_PWR` | `ACT_IN` (GLVMS, DSMS, RES and EBS relays in the harness) | SMBJ36A, NRVBS3100T3G | EBS valves and `STEER_EN` (U607 TPS4H160B-Q1, 06), steering actuator supply | DT.2.1; never joins `LV_PROT` | 01 |
| BSPD | `LV_BSPD` | `LV_IN` | F101 1 A, D105, R119 10 Ω, D106 SMBJ33A | U201, U306, `VCMP` | ahead of U101, so only the GLVMS power-cycles the island (Q17); ≥ 7.75 V at 9 V GLV, ≤ 43.4 V in a surge | 01 |
| BSPD | `5V_BSPD` | `LV_BSPD` | TPS7B8150-Q1 (HVSSOP-8) | the BSPD's thresholds, timers, latch, relay coil | EN tied to IN, no enable from anything (P-13); ~45 mA (relay 40 mA; the comparators and sensors moved to `LV_PROT`): 1.2 W at 32 V; thermal shutdown opens the relay (fail-safe); a 24 V GLV needs a pre-regulator | 02 |
| BSPD | `BSPD_SENS_5V` | `LV_BSPD`, tracking `5V_BSPD` | TPS7B4253-Q1 (U306) | the current sensor, the BSPD brake sensor (IF-63) | ±4 mV tracking (ratiometric with the thresholds), current-limited, short-to-battery proof; ~30 mA | 03 |
| BSPD | `VCMP` | `LV_BSPD` via 150 Ω, 10 µF | | the BSPD's two LM2901B | inputs valid to VCC - 2 V, so the 4.85 V window needs more than 5 V | 03 |
| MCU | `VIN_MCU` | `LV_PROT` OR `HOLDUP_MCU` | 2 x LM74700-Q1 ideal diode (U210, U211) + NVMFS6H836NL (Q201, Q202), EN tied to ANODE, 100 nF VCAP, 100 nF 100 V in, 1 µF 100 V out (SNOSD17G 6.3, 10.1.1.2) | `5V_MCU`'s buck | before any domain switch (P-1); the hold-up leg keeps the MCU up after an LV loss | 02 |
| MCU | `HOLDUP_MCU` | `HOLDUP_CM5` | TPS1H200A-Q1 (U208), 1.0 A (R219 2.0k) | U211 (ideal diode) | on only while the MCU holds `HOLDUP_EN` (PC1, R220 100k pull-down) | 02 |
| MCU | `12V_AUX` | `LV_PROT` | LMR36015-Q1 (U105), 400 kHz, 22 µH (SRP6060FA-220M), 100k/9.09k, 3 x 10 µF 50 V | U606 (inverter enables), `GSS_PWR` | 12.0 V, in dropout below about 12.5 V in; TI's 12 V row (SNVSAY8D Table 3) with 22 µH for its 27 µH: 0.89 A ripple at 34.2 V | 01 |
| MCU | `GSS_PWR` | `12V_AUX` | TPS1H200A-Q1 (U104), 0.5 A (R123 4.02k) | the ground speed sensor (IF-69) | on by default (IN pulled to `3V3_MCU`), DIAG_EN low | 01 |
| MCU | `5V_MCU` | `VIN_MCU` | LM61460-Q1 (U202), 400 kHz (R221 33.2k), 4.7 µH (L201 SRP1265A), 6 x 22 µF, 100k/24.9k, CFF 22 pF + RFF 1k, RBOOT 0R, BIAS from the output (SNVSB70F Table 10-2, 5 V/400 kHz) | `3V3_MCU`, CAN transceivers' 5 V, the watchdog, the sensor LDOs' reference, the debug hub and FT4232, the LED drivers | 6 A; EN/SYNC tied to VIN (P-2; 42 V abs max, 8.1); PGOOD `U202_PG` (10k to `3V3_MCU`) to the expander; ~0.8 A used today, ~1.3 A with step 4 | 02 |
| MCU | `3V3_MCU` | `5V_MCU` | TLV767-Q1 (TLV76733, WSON-8) | the MCU, the IMU, the transceivers' I/O, the BSPD's state buffers, pull-ups | 1 A; 0.5 A: 0.85 W, Tj 129 °C | 02 |
| MCU | `VDDA` | `3V3_MCU` via a ferrite | | the MCU's analog supply | | 04 |
| MCU | `VREF_ADC` | the H723's VREFBUF, 2.5 V | | the ADCs | R-4, R-5 | 04 |
| MCU | `SENS_5V_A` | `LV_PROT` | TPS7B4253-Q1 tracking `5V_MCU` | APPS1, BSE (IF-7, fallback) | 300 mA limit, short-to-battery proof; measured as `ADC_SENS_A` (16.2k/13.3k, 0.451); 20 mA: 0.54 W at 32 V | 02 |
| MCU | `SENS_5V_B` | `LV_PROT` | TPS7B4253-Q1 tracking `5V_MCU` | APPS2, steering, pressures (IF-8, fallback) | as A; `ADC_SENS_B` | 02 |
| MCU | `FRONT_PWR` | `LV_PROT` | TPS1H200A-Q1, limit 1.0 A (2.0k) | the front node (IF-64) | on by default (`EN_FRONT` pulled up), FAULT to `PG_FRONT` | 01 |
| MCU | `VN_PWR` | `LV_PROT` | TPS1H200A-Q1, limit 0.5 A (4.02k) | the VectorNav (IF-55) | on by default (`EN_VN` pulled up) | 01 |
| MCU | `DAQ_VSUP` | `LV_PROT` | TPS7B4253-Q1 (U705) tracking 5 x `5V_MCU` | the TCAN4550's VSUP (DAQ bus) | 25.1 V, under its 30 V limit at the 34.2 V clamp; dropout below that; 180 mA worst case ([The CAN buses](#the-can-buses)) | 07 |
| MCU | `HS_LV` | `LV_PROT` (U608, U609), `12V_AUX` (U606) via high sides | TPS4H160B-Q1 U606, U608, U609 | inverter enables, DV relay coil, buzzer, alert, DSSI | pass-through loads, not board power; the EBS valves and `STEER_EN` are on `ACT_PWR` (U607) | 06 |
| network | `LV_NET` | `LV_PROT` | TPS1H200A-Q1 (U209), 1.5 A (R218 1.33k), IN on `EN_NET` | U206, U1002 | P-1 eFuse: a short in the network domain current-limits here instead of tripping U101 | 02 |
| network | `3V3_NET` | `LV_NET` | LMR36015-Q1, 400 kHz, 10 µH, 4 x 22 µF | the switch, the PHYs | 1.5 A; `EN_NET` (100k pull-down, P-3), PG to `PG_NET` | 02 |
| network | `1V2_NET` | `LV_NET` | LMR36015-Q1 (U1002), 400 kHz, 10 µH, 4 x 22 µF, 100k/499k | the switch's core (DVDDL, AVDDL, VDDLS) | 1.23 A at full load (Table 6-1); EN `PG_NET`, PGOOD holds the switch's `RESET_N` | 10 |
| network | `2V5_NET` | `3V3_NET` | TLV76701 (U1003), 21.5k/10.0k | the PHYs (AVDDH, VDDHS) | 0.35 A, 0.28 W | 10 |
| network | `LIDAR_PWR` | `LV_PROT` | LM5060-Q1 (U1004) + NVMFS6H836NL (Q1001) | the OS1 (IF-47) | 3 A at 9.5 V; trip 4.1 A min, latch-off; `EN_LIDAR`, `PG_LIDAR` on the MCU | 10 |
| CM5 | `LV_HU` | `LV_PROT` | LM5060-Q1 (U106) + NVMFS6H836NL (Q103), R126 3.32k: 4.1 A minimum, 12 ms latch-off; EN/UVLO on `3V3_MCU` | U806 (VIN, Q801, R827, C836) | P-1 eFuse; the LTC3350's own input limit covers only its charger | 01 |
| CM5 | `HOLDUP_CM5` | `LV_HU` | hold-up controller, 2 x 60 F | `5V_CM5`'s buck, `3V3_NVME_CM5`'s buck, `CM5_DAQ_VSUP`, `VIN_MCU` | Q13: LTC3350 (U806), 2 x 60 F (Eaton TVA1840) to 5.0 V, charger input 0.74 A, backup 7.0 V below 8.59 V for 11.8 s at 22 W (the MCU cuts it at 2 s) ([The CM5's hold-up](#the-cm5s-hold-up-q13)) | 08 |
| CM5 | `5V_CM5` | `HOLDUP_CM5` | LM61460-Q1, 400 kHz, 4.7 µH (SRP1265A), 6 x 22 µF | the CM5, its USB VBUS | 6 A; `EN_CM5` (100k pull-down), PGOOD to `PG_CM5`; 3.4 A peak | 02 |
| CM5 | `3V3_NVME_CM5` | `HOLDUP_CM5` | LM61460-Q1 (U802), 400 kHz, 4.7 µH, 6 x 22 µF, 100k/43.2k | the logger's NVMe (J801) | `EN` from the CM5's `PCIE_PWR_EN` (100k pull-down); on the hold-up bus so the NVMe outlives an LV loss | 08 |
| CM5 | `3V3_CM5` | the CM5 | CM5's own regulator (600 mA) | the TCAN4550's VIO, U805, pull-ups, `GPIO_VREF` | rises after `PMIC_Enable` | 08 |
| CM5 | `CM5_DAQ_VSUP` | `HOLDUP_CM5` | TPS7B4253-Q1 (U804) tracking 5 x `5V_CM5` | the CM5's TCAN4550 VSUP | 25.1 V, as U705 on 07; 0 V with the CM5 domain off | 08 |
| Orin | `LV_ORIN` | `LV_PROT` | LM5060-Q1 (U107) + NVMFS6H836NL (Q104), R127 5.62k: 90 mV ±14 mV over 6.2-9.3 mΩ, 8.2 A minimum (16.8 A cold), 12 ms latch-off; EN/UVLO on `3V3_MCU` | U902 | P-1 eFuse; 6.8 A at 9 V in | 01 |
| Orin | `VIN_ORIN` | `LV_ORIN` | LM5176-Q1 (U902) 4-switch buck-boost to 12 V, 6 A, 4 x NVMFS6H836NL ([The Orin domain](#the-orin-domain-09_orin)) | the Orin NX module (5-20 V input), `3V3_ORIN`, `5V_ORIN`, the GMSL2 rails | `EN_ORIN` (10k, 100k pull-down), PGOOD (`ORIN_PG`) pulled up from `VIN_ORIN` (R910 15k), to `PG_ORIN` through R911 10k / R930 10k: 6.86 V and 3.43 V | 09 |
| Orin | `3V3_ORIN` | `VIN_ORIN` | LM61460-Q1 (U903), 400 kHz, 4.7 µH, 6 x 22 µF | the Orin's NVMe (J902), the CAN transceiver's VIO | on when the module releases `SYS_RESET*` (DS-10712 2.6.1); also replaces `3V3_NVME_ORIN` | 09 |
| Orin | `5V_ORIN` | `VIN_ORIN` | TPS7B8150-Q1 (U904) | U905's VCC, the `SLEEP/WAKE*` pull-up | ~75 mA: 0.5 W at 12 V, Tj +32 °C | 09 |
| Orin | `1V8_GMSL` | `3V3_ORIN` | TLV76701 (U1105), 12.4k/10.0k (1.79 V) | the deserializer's VDD18 | 190 mA max, 0.29 W; the module's I/O needs no 1.8 V rail, `1V8_ORIN` dropped | 11 |
| Orin | `1V2_GMSL` | `VIN_ORIN` | LMR36015-Q1 (U1104), 400 kHz, 10 µH, 4 x 22 µF, 100k/499k; EN `3V3_ORIN` | the deserializer's VDD (internal 1.0 V regulator) and VTERM (through FB1101) | 0.6 A max | 11 |
| Orin | `POC_CAM0`, `POC_CAM1` | `VIN_ORIN` | TPS1H200A-Q1 (U1101, U1102), 0.5 A | the cameras, over the coax (through the PoC filters on 12_Connectors) | 12 V, as the ZED Link cards; on with `3V3_ORIN` | 11 |

Why these parts: TI's automotive (AEC-Q100) parts, one buck (LMR36015-Q1, 60 V) for both
small rails so the library holds one footprint; the LM61460-Q1 for the CM5's 3.4 A peak (6 A,
42 V tolerant, behind the 34 V clamp); the TPS7B4253-Q1 because a sensor supply leaves the
board (short to battery and to ground proof) and tracks a reference, so `SENS_5V_A/B` follow
`5V_MCU` and the measurement stays ratiometric (R-5); the TPS7B8150-Q1 as before for the
BSPD. Every component value comes from the datasheets' tables and equations (feedback
dividers 100k/24.9k for 5 V, 100k/43.2k for 3.3 V, RT 33.2k for 400 kHz). Each rail has a
Keystone 5019 test point.

### The CM5's hold-up (Q13)

Sized from the CM5 domain's peak in the budget below: the CM5 12 W, the logger's NVMe 5 W,
its CAN about 0.5 W (the TCAN4550's VSUP through U804, linear), about 17.5 W. One second of
that, through an 85% boost, is 20.6 J; with 2x margin
(the cells' end-of-life capacitance and ESR) 40 J. A two-cell stack (5.4 V rated, charged to
5.0 V) feeding a boost that works down to 1 V gives ½C(5.0² - 1.0²) = 12·C joules, so
C ≥ 3.4 F. The cells are sized by ESR, not energy (Q26): **two Eaton TVA1840-3R0606-R 60 F,
3.0 V cells in series** (30 F), because no 10 F automotive cell meets the boost's 29 mΩ
end-of-life limit; the energy is then about 6x what the 2 s needs. A hold-up
controller (charger, cell balancing, ideal diode, boost) of the LTC3350 class does it; the
charge current is limited so start-up isn't a second peak on the LV budget. The MCU sees
LV loss on `LV_SENSE` (and U101's `LV_FAULT`), asserts `CM5_SHUTDOWN_REQ` at once, and cuts
the CM5 domain after the CM5 reports it has unmounted, or after 2 s; it can, because
`VIN_MCU` is fed from the hold-up bus too (U211, ideal diode), so the MCU outlives the LV loss. The Orin gets no
hold-up: its root is on NVMe with a journalling filesystem, and recordings live on the CM5.

Drawn on `altium/08_CM5` (tq #519) from the LTC3350 data sheet (Rev. D): U806 LTC3350IUHF#W
(AEC-Q100) replaces the D801 placeholder. The rail it makes is `HOLDUP_CM5`; `VIN_MCU`'s ORing
(U210 from `LV_PROT`, U211 from `HOLDUP_MCU`, LM74700-Q1 ideal diodes, 02_Rails) is unchanged.

The backup load: the CM5 domain's 17.5 W peak plus the MCU domain through U211 (`5V_MCU`, ~0.8 A
at 5 V through its buck, 4.4 W), **PBACKUP = 22 W**, step-up efficiency η = 0.9.

| Item | Data sheet equation (LTC3350 Rev. D) | Value |
|---|---|---|
| Stack | n = 2 (CAP_SLCT1 low, CAP_SLCT0 to VCC2P5, Table 1; CAP3, CAP4 tied to CAP2) | 2 x Eaton TVA1840-3R0606-R (C854, C855): 60 F, 3.0 V (derated linearly to 2.5 V at +85 °C), 13 mΩ max new, ≤ 200 % ESR and ≥ 70 % capacitance at end of life (1000 h at 2.5 V, 85 °C), -40 to +85 °C, AEC-Q200 (ELX1087, Sept. 2025); 30 F in series. Radial 18.5 x 42 mm max, P 7.5 mm, 0.8 mm leads |
| Charge voltage | VCAP = (1 + RFBC1/RFBC2) x 1.2 V (VCAP DAC full scale) | R834/R835 374k/118k: 5.00 V, 2.50 V a cell: the TVA rating at +85 °C (3.0 V at 65 °C), so unchanged |
| Backup floor | VCELL(MIN) = 1.2 V (stack 2.4 V); E = ½ C (VCAP² - VMIN²), t = E η / PBACKUP | E = ½ x 30 F x (5.0² - 2.4²) = 289 J: 289 x 0.9 / 22 W = **11.8 s** new; 8.3 s at end of life (70 %, 21 F); 6.6 s cold at end of life (-40 °C: 90 % capacitance, ESR x 1.55 = 40 mΩ, so the floor rises to 1.40 V a cell, below). The MCU cuts the domain after the CM5's unmount or 2 s |
| Cell ESR | RSC ≤ η(1 - αB) n VCELL(MAX)² / (4 PBACKUP), αB = 1 - (1.2/2.5)² = 0.770; VCAP(MIN) ≥ √(4 n RSC PBACKUP / η) | limit **29.5 mΩ per cell**. TVA1840: 13 mΩ new (2.3x margin), 26 mΩ at end of life at 20 °C (13 % margin; stack floor √(4 x 2 x 26 mΩ x 22 / 0.9) = 2.25 V, under 2.4 V). Cold (-40 °C, ESR 155 % of 20 °C, ELX1087 p. 4): 20 mΩ new, inside; 40 mΩ at end of life, over: the floor rises to 2.80 V (1.40 V a cell), which only shortens the backup (6.6 s). Pulse: 10.2 A at the floor against 51 A rated (6.7 A continuous; a backup lasts ≤ 2 s) |
| Backup current | P / (η VCAP) at 2.4 V | 10.2 A; ripple 2.4 (1 - 2.4/7.0) / (4.7 µH x 500 kHz) = 0.67 A, peak 10.5 A |
| Charge/backup sense RSNSC | ICHG(MAX) = 32 mV / RSNSC, IPEAK = 58 mV / RSNSC | R825 4 mΩ WSL2512: 8.0 A, IPEAK 14.5 A (38 % over 10.5 A); 10.2² x 4 mΩ = 0.42 W |
| Input current limit | Figure 3: 32 mV = RSNSI1 ILOAD + (RSNSI1 + RSNSI2) IINCHG | R823 10 mΩ (load and charger) + R824 33 mΩ (charger only): charger input 32 mV / 43 mΩ = **0.74 A** with no load, zero once the load reaches 32 mV / 10 mΩ = 3.2 A (IINCHG = 0.74 - 0.23 ILOAD). 8.9 W of charging at 12 V: ½ x 30 F x 5.0² = 375 J at about 8.0 W into the stack (η 0.9) fills it from empty in about 49 s (3.8 s at the 8 A ICHG(MAX) to 1 V, then power-limited); at 24 V, 17.8 W in, about 27 s (8 A to 2 V, then 16 W). From the 2.4 V floor after a backup: 289 J, about 36 s at 12 V. Unchanged by the cells: RSNSC, RSNSI and the limit don't depend on C. The backup current (22 W / 7 V = 3.1 A) also flows through R824: 0.33 W |
| Frequency | fSW = 53.5 / RT(kΩ) MHz | RT R829 107k: 500 kHz; tON = VCAP / (VOUT fSW) = 5 / (34.2 x 0.5 MHz) = 292 ns, over the 85 ns minimum |
| Inductor | L = (1 - VCAP/VIN(MAX)) VCAP / (0.25 ICHG(MAX) fSW) (VIN(MAX) ≥ 2 VCAP) | (1 - 5/34.2) x 5 / (0.25 x 8 A x 500 kHz) = 4.27 µH: L802 4.7 µH SRP1265A-4R7M, Isat 28 A over 1.8 x 8 A; ripple 1.82 A at 34.2 V |
| Power-fail | VIN = (1 + RPF1/RPF2) x 1.17 V, + 30 mV hysteresis | R827/R828 634k/100k: backup below **8.59 V** falling, 8.81 V rising (under the 9 V minimum, over U101's 8.0 V UVLO) |
| Backup output | VOUT = (1 + RFBO1/RFBO2) x 1.2 V; RFBO1 CFBO1 = 1 / (2π x 2 kHz) | R832/R833 442k/90.9k: **7.03 V**; C839 180 pF. 7 V keeps both LM61460-Q1s, U804 and `VIN_MCU` (through U211, ~7.0 V) in regulation |
| Compensation | VC 8.2-10 nF when backing up below 8 V; 1k-3k in series at low VOUT | C838 10 nF + R831 1.00k; tune at bring-up |
| CCAP | (1 / (8 CCAP fSW) + RESR) ≤ n RSC / 5 | with the TVA1840's 13 mΩ: ≤ 5.2 mΩ, so ≥ 1 / (8 x 500 kHz x (5.2 - 0.5) mΩ) = 53 µF effective (RESR ~0.5 mΩ for the ceramics in parallel). 4 x 22 µF (~50 µF at 5 V) falls short: **C848-C851, C857, C858 6 x 22 µF 10 V X7R 1210** (~75 µF at 5 V: 3.3 + 0.5 = 3.8 mΩ, good for cells down to 9.6 mΩ) |
| COUT | 100 µF of bulk per 2 A of backup current, plus ceramics | C843/C844 10 µF 50 V + C845 100 nF at the switch (`HU_VOUTSN`). Bulk (tq #522): **C856 Chemi-Con HHXE630GRA151MJH0G**, 150 µF 63 V conductive-polymer hybrid, ESR 16 mΩ max (20 °C, 100 kHz), 4.1 A rms ripple at 125 °C, 10 x 16.5 mm SMD (JH0), terminal G (vibration-resistant), -55 to +135 °C, AEC-Q200 compliant (HXE catalog E1001Z). 63 V over the 34.2 V clamp (1.8x); 150 µF against 100 µF per 2 A for the 3.1 A backup current; the boost's output ripple (about 3.1 A x √(D/(1-D)) = 4.3 A rms at D = 0.66, shared with C843/C844, for the ≤ 2 s of a backup) inside its 4.1 A. Footprint `CAPAE1030X1700N_CHEMICON_JH0G` (tq #540): IPC-7351B N from the HXE outline (C 11.0, P 4.2, W 1.0-1.3, A/B 10.3 mm): lands 4.3 x 1.2 mm at 7.9 mm. The catalog prints no land pattern and no size for terminal G's dummy (vibration) terminals, so these lands solder the two leads only; widen them to Chemi-Con's terminal-G land drawing before layout |
| Switches | VDSS over 34.2 V; PCOND = (VCAP/VOUT or 1 - VCAP/VOUT) I² RDS(ON)(1 + δΔT); PTRAN = ½ VOUT² I CRSS fSW | Q802 (top), Q803 (bottom) NVMFS6H836NL: 80 V, 7.8 mΩ max at 4.5 V, 11.7 mΩ hot, CRSS 11 pF, QG 16 nC. Backup at 2.4 V, 10.2 A: bottom 0.80 W, top 0.42 W; charging at 34.2 V: top 0.03 + 0.03 W, bottom 0.19 W |
| Ideal diodes | 30 mV forward regulation; VDSS over 34.2 V | Q801 (input, `LV_PROT` to `HU_VOUTSP`), Q804 (output, stack to `HU_VOUTSN`): NVMFS6H836NL, 30 mV up to 3.8 A |
| Gate drive and IC | PG = (QGTOP + QGBOT) fSW VOUT; TJ = TA + VOUT (IQ + IG) θJA | 32 nC x 500 kHz x 34.2 V = 0.55 W; 34.2 V x 20 mA x 34 °C/W: TJ 108 °C at 85 °C. VIN 34.2 V is inside the 35 V operating range (OV lockout 38.6 V) |
| Bootstrap | CB ≥ 20 x CISS of the top FET; DB a fast PN diode, VR over VOUT + DRVCC | C847 100 nF (≥ 39 nF); D802 1N4148WQ (100 V, AEC-Q101); DRVCC = INTVCC with 4.7 µF + 100 nF |
| Balancing | internal active balancer: cells within ~10 mV (10 mA), off in backup; shunts: PSHUNT ≈ 3 VSHUNT² / (16 RSHUNT), current ≈ VSHUNT / (2 RSHUNT) | R841-R843 10R 1206 unchanged. VSHUNT defaults to 2.7 V, over the TVA's 2.5 V rating at +85 °C: the CM5 programs vshunt to **2.6 V (0x3759)** at start-up, so a mismatched cell is held under 2.6 V while the 2.5 V target never trips the shunts (130 mA, 0.13 W a resistor). Leakage 135 µA a cell (72 h) against the 10 mA balancer |
| Capacitance test | RTST ≥ 121 Ω; CSTACK = RT / RTST x 336 µF x meas_cap (ctl_cap_scale = 0, large stacks) | R830 121R: 107k / 121 x 336 µF = 0.297 F per LSB, so 30 F reads about 101 (21 F at end of life, 71); leave ctl_cap_scale at 0. ESR test fails above 1024 x RSNSC = 4.1 Ω, far over 26 mΩ |
| Status | PFO, CAPGD, SMBALERT open drain; I2C | to the CM5: `HU_PFO_N` GPIO22, `HU_CAPGD` GPIO23, `HU_SMBALERT_N` GPIO27 (10k each to `3V3_CM5`), I2C on GPIO3/GPIO2 (4.7k): the logger sees the power fail at once and reads capacitance and ESR. The MCU still sees the LV loss on `LV_SENSE` and `LV_FAULT` |

**GLVMS off: EV.8.9.2a (accepted interpretation, user, tq #558).** EV.8.9.2a asks the GLVMS
to remove power from all GLV circuits. With the GLVMS open the LTC3350 boosts `HOLDUP_CM5`
and, through U208 and U211, `VIN_MCU`, for the unmount (about 1 s; the MCU stops it at 2 s).
The user's decision: this is acceptable because the held-up part is inside the board, powers
no GLV circuit outside it and enables nothing. Scrutineers may test it; the bench test to show
them: run the board on a GLV supply through a switch, with the four inverter enables, the DV
relay coil, the EBS valves, the DSSI, the buzzer, the low sides, `FRONT_PWR`, `VN_PWR`,
`LIDAR_PWR`, `GSS_PWR`, the USB VBUS, `POC_CAM0/1` and both SDC contacts on loads or meters;
open the switch and show every one at 0 V (or open) within 10 ms while the CM5 finishes its
unmount, then the board's own rails fall within 2 s.

Paths checked, from the held-up rails (`HOLDUP_CM5`, `HOLDUP_MCU`, `VIN_MCU`, `5V_MCU`,
`3V3_MCU`, `5V_CM5`, `3V3_CM5`) outward:

| Path | Why nothing is powered |
|---|---|
| `HOLDUP_CM5` to `LV_HU`/`LV_PROT` | Q801 is the LTC3350's input ideal diode (fast-off 30 mV, and off at PFI) |
| `VIN_MCU` to `LV_PROT` | U210 blocks (ideal diode off) |
| `LV_PROT` to `LV_IN`, `ACT_PWR` | U101's Q102 (ideal diode) and D104 block; nothing feeds `LV_PROT` |
| BSPD island | fed only from `LV_IN` (`LV_BSPD`); its state buffers are Ioff, inputs only |
| Safety outputs, DV relay coil, EBS, INV_EN, DSSI, buzzer, alert | the high sides' VS is `LV_PROT`, `12V_AUX` or `ACT_PWR`, all dead; the AHCT08 gates can drive IN pins but no supply is behind the switches |
| Low sides Q601/Q602 | their loads' supply is the harness GLV, dead |
| `FRONT_PWR`, `VN_PWR`, `GSS_PWR`, `LIDAR_PWR`, `POC_CAM0/1` | their switches' supplies (`LV_PROT`, `12V_AUX`, `VIN_ORIN`) are dead |
| Network and Orin domains | `LV_NET`, `LV_ORIN` behind `LV_PROT`; MCU lines reach them only through Ioff buffers or FET gates |
| USB telemetry VBUS (U1201 on `5V_CM5`) | IN gated by D1206/D1207 with "LV present" (`LV_PROT` 22k/10k): VBUS off at LV loss whatever the CM5 does |
| CAN | U704's VSUP is `DAQ_VSUP` (dead): unpowered, its bus pins are high impedance. U701-U703 stay powered: the MCU sets `CAN_STB` on LV loss (standby: receive only, bus biased to ground, SLLSFJ3D). U803 on `CM5_DAQ_VSUP` stays up until `EN_CM5` drops; the CM5 puts it in standby on `HU_PFO_N`. Dominant bits into unpowered ISO 11898-2 nodes can't power them |
| VN UART2 to the VN (CM5 TX) | 100R; the VN's UART2 is a 3 V TTL input, 0.33 mA at most into its ESD with the VN off: cannot run a 250 mA unit (residual, firmware drives TX low on `HU_PFO_N`) |
| VN UART1, GSS (U1205) | RS-232 receivers are 3-7 kΩ to ground: no back-power |
| `LIDAR_SYNC_OS1` (U1202 on `5V_CM5`) | a 1 Hz signal into the OS1's opto, which enables nothing; the CM5 stops it on `HU_PFO_N` |
| SDC | K301's coil is on `5V_BSPD` (island, dead); the DV relay coil is on U608 (`LV_PROT`, dead): nothing re-closes the SDC |

**Clean shutdown (hygiene, not the compliance argument).** The MCU asserts `HOLDUP_EN` (PC1)
after its self-test. On LV loss (`LV_SENSE`, `LV_FAULT`) it sets `CAN_STB`, drops every
output, asks the CM5 to shut down, and when the CM5 reports the unmount, or after 2 s, drops
`EN_CM5` and then `HOLDUP_EN`. `HOLDUP_EN` low turns U208 off (no hold-up leg into
`VIN_MCU`) and, through Q805/R844/D803, pulls OUTFB to INTVCC (`HU_DRVCC`): the LTC3350's
step-up stops and its output ideal diode turns off above 1.3 V on OUTFB (Rev. D, pin 7 and
"Ideal Diodes"), so `HOLDUP_CM5` falls to the stack less Q804's body diode with every load's
enable off; the MCU dies and stays off (its pin, pulled down by R220, keeps both off). D803 is
a 1N4148WQ: its leakage into OUTFB's 75 kΩ moves the backup VOUT by under 3 %.

### Sequencing

1. LV arrives. The BSPD's LDO and the MCU domain's buck start on their own (no enable input,
   P-2, P-13). The BSPD's latch is cleared by its power-on clear (0.28-1.28 s) and its relay
   closes about 0.1 s after power-up, once its sensor-fault filter sees both inputs in range. The watchdog and the MCU come out of reset when `3V3_MCU` is
   good. The front node's supply is on by default.
2. Every safety output is off by hardware default (P-5); every module domain switch is off
   (P-3).
3. The MCU self-tests: rails, sensor supplies, pedal inputs (or the front node's frames),
   SDC sense, the BSPD's state lines, the watchdog's trip. Only then does it run the car's
   state machine. It runs without any module: local control is today's car.
4. The MCU enables the network domain, then the CM5's (the hold-up charges first), then
   the Orin's, each after the previous domain's power-good, and releases each module's reset
   once its rail is good.
5. Each module starts its heartbeat. The MCU hands control to a module's requests only by
   the existing rules (500 ms healthy, a lift: `pi-supervisor.md`).
6. Power-down (LV switched off, or the MCU deciding): the MCU sets `CAN_STB`, asks each module to shut down
   (the CM5's and the Orin's shutdown request pins), waits a bounded time, then cuts the
   domains. On a sudden LV loss the CM5 runs from its hold-up for that time, then the MCU drops
   `HOLDUP_EN` and turns itself off (EV.8.9.2a above).

### Power budget

Each figure is marked **datasheet** (the vendor's published number) or **estimate**
(typical for the class, to be replaced when the part is chosen).

| Load | Domain | Typical | Peak | Basis |
|---|---|---|---|---|
| MCU (STM32H723ZG, 550 MHz) | MCU | 0.7 W | 1.4 W | datasheet: DS13313 Rev 5 Table 20, 215 mA typ, 430 mA max at TJ 105 °C, at 3.3 V |
| CAN transceivers x6 (MCU 4, CM5 1, Orin 1), DAQ SPI controller | MCU / modules | 0.6 W | 1.5 W | estimate (~50-70 mA each dominant at 5 V; the TCAN4550 draws its transceiver's current from `LV_PROT`) |
| IMU, watchdog, references | MCU | 0.1 W | 0.1 W | estimate |
| BSPD (logic, relay coil, comparators, its two sensors) | BSPD | 0.9 W | 2.5 W | ~45 mA through U201 and ~32 mA through U306 and `VCMP`, from LV (12 V typical, 32 V peak) |
| Pedal and pressure sensors (fallback group, via `SENS_5V_*`) | MCU | 0.3 W | 0.5 W | estimate (~10 mA a sensor); zero with the front node |
| Front node (its MCU, IMU, sensors) | MCU | 2 W | 3 W | estimate, until #459 |
| VectorNav (VN-300 class) | MCU | 1.5 W | 2 W | estimate |
| Ethernet switch, PHYs, its rails | network | 2.0 W | 2.9 W | datasheet: KSZ9477S Table 6-1 at full gigabit load: 1.47 W core, 0.88 W PHYs, 0.15 W I/O = 2.5 W, plus `1V2_NET` (~80 %) and `2V5_NET` LDO losses 0.4 W; typical with four of five PHYs linked an estimate |
| Ouster OS1 | network | 16 W | 28 W | datasheet: OS1 rev7, 14-20 W, 16 W nominal, 28 W peak at start-up at -40 °C |
| CM5 | CM5 | 4.5 W | 12 W | datasheet: RP-008180-DS 3.3, ~900 mA typical operating at 5 V (400 mA idle); peak an estimate (the carrier supply is specified for 5 A) |
| Logger NVMe | CM5 | 2 W | 5 W | estimate (an M.2 2242 Gen 2 x1 drive; through U802 at ~90 %) |
| Hold-up charging | CM5 | 0 W | 9 W | design: the LTC3350's charger input limit, 0.74 A (8.9 W at 12 V, 6.7 W at 9 V), for about 8 s after start-up |
| Orin NX 16GB | Orin | 25 W | 40 W | datasheet power modes: 10, 15, 25 W, and 40 W MAXN Super on JetPack 6.2 (verify for the module bought) |
| Orin NVMe | Orin | 3 W | 7 W | estimate (Gen 4 x4 2242; through U903) |
| Orin buck-boost losses (U902, ~93 %) | Orin | 2.5 W | 4.5 W | design: FET, inductor and sense-resistor losses below ([The Orin domain](#the-orin-domain-09_orin)); part of the conversion line below |
| GMSL2 deserializer | Orin | 0.6 W | 1.1 W | datasheet: MAX9296A p. 7, two 6 Gbps links, VDD 240/550 mA, VDD18 150/190 mA, VTERM 33/50 mA (typical/max) |
| Camera over coax (ZED X) | Orin | 1.5 W | 1.5 W | datasheet: Stereolabs, 1.46 W typical, 1.48 W max at 12 V |
| Conversion losses (~88%) | all | 7.8 W | 15 W | estimate |
| **Board and its sensors** | | **~69 W** | **~128 W** | |
| at 12 V | | ~5.8 A | ~10.7 A | |

The switched loads (pumps, buzzer, ASSI, DV relay, EBS valves) come on top, each through its
own high or low side; their currents are the loads' and set those drivers' ratings. The
hold-up's charging overlaps start-up, not the OS1's and the Orin's peaks, if the MCU
sequences it first (step 4).

Against what the car has: the ACU's GLV current signal tops out at 8.25 A, below this
board's peak at 12 V. The LV battery's capacity and the GLV fuse need checking
([Q12](#open-questions)).

## Ground speed

A 4WD car on hub motors has no free-rolling wheel, so true ground speed needs a sensor of its
own (R-22: the MCU's regen floor; traction control). Chosen (tq #558): **OmniPreSense
OPS243-A-CW-R2**, a 24 GHz Doppler radar with its processing on board, RS-232 out
(product brief OPS-PB-004-D: 5-24 V on rev C units, 1.7 W, -40 to +85 °C, 75 x 90 x 12 mm,
15 g, 20° x 24° beam, speed reporting to 348 mph, direction in/out).

| Option | Why not |
|---|---|
| Parker TGSS (0740051ECD), agricultural radar, frequency out | 0.5-70 km/h (MSG33-5005): an FS car is past 70 km/h in acceleration and on straights |
| PAS dual-beam radar | 1.8 kg, 457-1524 mm above the ground: neither fits a car with 30-50 mm of ground clearance |
| PMW3901 flow sensor + ToF | 7.4 rad/s maximum: 0.7 m/s at 100 mm height, 30 m/s needs 300 rad/s |
| Kistler Correvit class optical | slip angle too, but over ten times the cost |

Slip angle is not from one Doppler beam; the VN-300's dual-antenna heading and velocity give
it, and the radar gives a speed that doesn't depend on GNSS. Mounting: on the chassis floor
near the CG, looking forward and down at about 45° (speed = reported / cos 45°, calibrated
against the VN on a straight), clear of the tyres' spray. Data path: straight to the
motherboard (the MCU needs it itself, R-22; the front node isn't designed yet), on the
COCKPIT connector J1209: pin 6 `GSS_PWR` (`12V_AUX` through U104, 0.5 A), pin 7
`GSS_RS232_TX`, pin 8 `GSS_RS232_RX`, pin 5 ground; U1205's second channel to the MCU's
UART9 (PD14 RX, PG1 TX). Those pins came from moving `INV_EN_FR` (PD14) to PC0; `HOLDUP_EN`
took PC1, so PB0, PC4, PC14 and PC15 are spare. Firmware: set the radar's units and report
rate once, then read speed frames; a missing frame for 100 ms marks the speed invalid.

## Connectors

Drawn on `altium/12_Connectors` (tq #520). Every off-board net of sheets 01-11 ends on a
connector pin here or is marked unused below; ERC's "net with only one pin" list went from 97
to 39, and the 39 left were the switch's `SW_*` nets on 10, which waited for U1001 (Q20), not for
a connector; with U1001 placed (tq #522) the list is empty. Grouped by where the harness goes, for a board behind the firewall near the main
hoop (Q2). Sheet ports carry the other sheets' port names; nets that reach two connectors here
(`CAN_INV_*`, `CAN_DAQ_*`, `BSPD_SENS_5V`, `USB_TELEMETRY_VBUS`) have one port at each, no
net labels.

**Families.** Every harness connector is an Amphenol Sine **AT** (size 16, 13 A a contact) or
**ATM** (size 20, 7.5 A a contact) right-angle PCB receptacle: Deutsch DT/DTM compatible (the
harness side is ordinary DT06/DTM06 or AT06/ATM06 plugs, the FSAE norm), IP67 mated,
-55 to +125 °C, and their drawings and STEP models are on Amphenol's own site without a login.
TE (AMPSEAL, DTM PCB headers), Molex (MX150) and Phoenix Contact refuse scripted downloads, so
they could not be drawn from a datasheet. AT for power, the shutdown circuit and the actuator
loads; ATM, with flange and screw-down bodies, for signals. Identical housings never share a
key: ATM 12-pin keys A-D (FRONT-A, FRONT-B, REAR-A, REAR-B), ATM 8-pin keys A-D (ACC,
COCKPIT, SENSORS-A, SENSORS-B), the AT parts each a different size. **GLV and the shutdown
circuit are apart**: the SDC has its own 2-pin AT housing (J1202), which no GLV plug can mate.
No connector carries Tractive System (EV.7.5.3); the BSPD's current sensor is GLV-side.

**Ethernet**: the OS1 rev7 has a 12-pin sensor connector with power, sync and four pairs
(datasheet p. 6), and Ouster sells its sensor cable with flying leads, so the board splits it:
the four pairs on an **M12 X-coded** socket (1000BASE-T, IEC 61076-2-109, the industrial
standard), power and sync on SENSORS-A. HARTING **21 03 381 4804** (angled, rear panel,
Cat 6A, IP67, -40 to +85 °C) for both the LiDAR and the debug port: either plugged into the
other is harmless (both are switch ports). Its PCB drawing is not downloadable by script
(the data sheet has no drawing; the catalogue page is a 240 dpi picture), so J1212/J1213 have
no footprint yet (Q23). H-MTD was not used: one pair a port, and 1000BASE-T needs four.

**Camera**: Rosenberger **59S2AA-400A5-Z**, a twin FAKRA right-angle plug, code Z (the ZED
Link cards' coding), 50 Ω to 6 GHz, 1 A DC on the centre contact, -40 to +105 °C, lands from
Rosenberger's MB_187. Outer contact to GND: it is the PoC return. **Debug USB**: GCT
**USB4105-GF-A** (USB-C, USB 2.0 only, -40 to +85 °C) for the CM5's rpiboot and the Orin's
recovery port, each a sink (CC1/CC2 5.1k to GND), VBUS unused (both modules are
self-powered; DG-10931 3.2 needs no VBUS for recovery), bench only behind a cap. **Consoles**:
J1217, a second FTSH-105 (the SWD header's part): the three UARTs, `CM5_NRPIBOOT` and
`ORIN_FORCE_RECOVERY_N` (the bench adapter's buttons pull them to GND). The Orin's UART is
1.8 V on the module and 3.3 V at J1217 (U1203/U1204, tq #558). J4 (SWD) and J5 (BOOT0) stay on 04_MCU.

**Telemetry USB power**: U1201 TPS1H200A-Q1 from `5V_CM5`, on by the CM5's `VBUS_EN`
(`USB_TELEMETRY_VBUS_EN`, VIH 1.8 V), current limit R1205 4.02k (0.5 A, the part's ICL
table as on 01), DIAG_EN to GND: "diagnostics disabled, full protections" while on (SLVSEE0E
Table 6-3); FAULT and DELAY open; 10 µF + 100 nF on VBUS, 100 nF on VS. 200 mΩ (400 hot) drops
0.2 V at 0.5 A: VBUS ≥ 4.8 V. The radio's D+/D- run through an ATM connector: full speed only.

**Rules checked** (FSAE 2027, DV 2027): EV.7.6.3 (each parallel conductor its own overcurrent
protection) for the two `LV_IN` contacts; EV.7.6.2.b (fuse continuous rating ≤ the protected
component's) for the 10 A fuses against 13 A contacts; EV.7.5.3 (no TS in a GLV connector);
T.4.2.7 and T.4.3.2 (APPS and BSE checkable by a detachable connector): met by each sensor's
own connector at the pedal box, not by J1204, which carries all of them; DT.2.1 and DT.3.2.1b:
`ACT_IN` arrives on J1207 pin 1 straight from the GLVMS-DSMS-Remote Stop Relay-EBS relay chain
in the harness; DT.4.1-DT.4.3: the DV, Remote Stop and EBS relays stay in the harness (Q4),
the board drives the DV relay's coil (J1205-10).

**Current margins** (contact rating against the net's worst case):

| Net | Worst case | Contact | Margin |
|---|---|---|---|
| `LV_IN` (J1201-1, -2) | 15.9 A at 9 V (board 12.7 A + LV_PROT high-side loads 3.2 A), 13.9 A at 12 V | 2 x 13 A, each fed by its own 10 A fuse (EV.7.6.3) | 8.0 A a contact, 61 %; a fuse blowing at the peak drops the board (fail-safe: the BSPD relay opens) |
| `GND` (J1201-3, -4) | 15.9 A + low sides 3 A = 18.9 A | 2 x 13 A | 9.5 A a contact, 73 %; the load returns on J1207 share it |
| `SDC_BSPD_*` (J1202) | 5 A (K301's contact rating bounds the SDC) | 13 A | 2.6x |
| `ACT_IN` (J1207-1) | 3.1 A design (2 valves + steering enable); 8.6 A if all three U607 channels sit in current limit | 13 A | 4.2x design, 1.5x worst |
| EBS valves, DSSI lamps (J1207) | 1.5 A design, 2.85 A current limit | 13 A | 4.6x on the limit |
| `LOWSIDE_*` (J1207) | 1.5 A continuous, 9.5 A NCV8406B limit (25 °C) | 13 A | 1.4x on the limit |
| `LIDAR_PWR` (J1210-1) | 2.95 A (28 W at 9.5 V, -40 °C start), trip 4.1 A min | 7.5 A | 2.5x |
| `STEER_EN_EXT` | 2.85 A limit (U607) | 7.5 A | 2.6x |
| `FRONT_PWR` | 1.0 A limit | 7.5 A | 7.5x |
| `DV_RELAY_COIL_EXT`, `RTD_BUZZER_EXT`, `DV_ALERT_SOUND_EXT` | 0.2 / 0.5 / 1 A, 1.73 A limit (U608) | 7.5 A | 4.3x on the limit |
| `INV_EN_*_EXT` | mA, 0.6 A limit (≤ 12 V, `12V_AUX`) | 7.5 A | 12x |
| `GSS_PWR` | 0.14 A, 0.5 A limit (U104) | 7.5 A | 15x |
| `VN_PWR`, `USB_TELEMETRY_VBUS` | 0.6 A limits | 7.5 A | 12x |
| `SENS_5V_A/B`, `BSPD_SENS_5V` | 0.3 A limit (TPS7B4253-Q1) | 7.5 A | 25x |
| `GMSL2_CAM0/1` | 0.6 A PoC limit (0.12 A typical) | 1 A (FAKRA centre) | 1.7x |
| Ethernet pairs | signal only, no PoE | 0.5 A | n/a |

**Pinouts.** Face view of the AT/ATM receptacles: 12-pin top row 1-6, bottom 12-7; 8-pin top
1-4, bottom 8-5; 4-pin top 4, 1, bottom 3, 2 (Amphenol drawings, sheet 1). Destinations are
the harness branch.

J1201 PWR, ATF13-4P-BM01 (mates AT06-4S), to the GLV battery via the GLVMS and the fuse box:

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1 | `LV_IN` | ≤ 8.0 A (10 A fuse) | GLV feed A |
| 2 | `LV_IN` | ≤ 8.0 A (10 A fuse) | GLV feed B |
| 3 | `GND` | ≤ 9.5 A | GLV return |
| 4 | `GND` | ≤ 9.5 A | GLV return |

J1202 SDC, ATF13-2P-BM01 (mates AT06-2S), the shutdown circuit through the BSPD relay:

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1 | `SDC_BSPD_IN` | ≤ 5 A | SDC, upstream (ACU side) |
| 2 | `SDC_BSPD_OUT` | ≤ 5 A | SDC, downstream |

J1203 FRONT-A, ATM13-12PA-BM01 (key A), front node, front inverters, steering actuator; INV
and DAQ pass through to J1205 (the board sits mid-bus; the dash joins the front INV run in the
harness, not a stub on its own connector):

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1, 2 | `CAN_FRONT_H`, `CAN_FRONT_L` | signal | front node |
| 3, 4 | `CAN_INV_H`, `CAN_INV_L` | signal | front inverters, dash |
| 5, 6 | `CAN_DAQ_H`, `CAN_DAQ_L` | signal | front DAQ nodes |
| 7 | `FRONT_PWR` | 1.0 A limit | front node supply |
| 8 | `GND` | 1 A | front node return |
| 9 | `INV_EN_FL_EXT` | mA (0.6 A limit) | FL inverter enable |
| 10 | `INV_EN_FR_EXT` | mA (0.6 A limit) | FR inverter enable |
| 11 | `STEER_EN_EXT` | ≤ 2.85 A limit | steering actuator enable (from `ACT_PWR`) |
| 12 | `GND` | ≤ 3 A | enable returns |

J1204 FRONT-B, ATM13-12PB-BM01 (key B), the analog pedal fallback group (fitted only without
the front node):

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1 | `APPS1` | 0.14 mA | APPS 1 |
| 2 | `APPS2` | 0.14 mA | APPS 2 |
| 3 | `BSE` | 0.14 mA | BSE |
| 4 | `STEER_ANGLE` | 0.14 mA | steering angle sensor |
| 5 | `BRAKE_PRESS_F` | 0.14 mA | front brake pressure |
| 6, 7 | `AIN_SPARE_1`, `AIN_SPARE_2` | 0.14 mA | spare 0-5 V inputs |
| 8 | `SENS_5V_A` | 0.3 A limit | APPS1, BSE supply |
| 9 | `SENS_5V_B` | 0.3 A limit | APPS2, steering, pressure supply |
| 10, 11 | `GND` | 0.1 A | sensor returns |
| 12 | spare (No ERC) | | |

J1205 REAR-A, ATM13-12PC-BM01 (key C), rear inverters, RES, EBS state, DV relay:

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1, 2 | `CAN_INV_H`, `CAN_INV_L` | signal | rear inverters |
| 3, 4 | `CAN_DAQ_H`, `CAN_DAQ_L` | signal | rear DAQ nodes, the HIL's DAQ tap |
| 5 | `INV_EN_RL_EXT` | mA (0.6 A limit) | RL inverter enable |
| 6 | `INV_EN_RR_EXT` | mA (0.6 A limit) | RR inverter enable |
| 7 | `RES_GO_EXT` | 1 mA | RES receiver Go |
| 8 | `RES_STOP_SENSE_EXT` | 1 mA | Remote Stop Relay state |
| 9 | `EBS_STATE_EXT` | 1 mA | EBS armed/activated |
| 10 | `DV_RELAY_COIL_EXT` | ~0.2 A (1.73 A limit) | Driverless System Relay coil |
| 11, 12 | `GND` | ≤ 1 A | returns |

J1206 REAR-B, ATM13-12PD-BM01 (key D), rear sensors and the BSPD's brake sensor:

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1 | `BRAKE_PRESS_R` | 0.14 mA | rear brake pressure |
| 2, 3 | `EBS_PRESS_1`, `EBS_PRESS_2` | 0.14 mA | EBS tank pressures |
| 4-7 | `AIN_SPARE_3` to `AIN_SPARE_6` | 0.14 mA | spare 0-5 V inputs |
| 8 | `SENS_5V_B` | 0.3 A limit (shared with J1204-9) | rear sensor supply |
| 9 | `GND` | 0.1 A | sensor return |
| 10 | `BSPD_BRAKE_PRESS` | 0.14 mA | the BSPD's own pressure sensor (Q16) |
| 11 | `BSPD_SENS_5V` | ~10 mA | its supply (P-13) |
| 12 | `GND` | 10 mA | its return |

J1207 ACT, ATF13-12PA-BM01 (key A, mates AT06-12SA), actuator feed and switched loads, rear:

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1 | `ACT_IN` | ≤ 3.1 A (8.6 A worst) | GLVMS-DSMS-RES-EBS relay chain (DT.2.1, DT.3.2.1b) |
| 2 | `EBS_VALVE_1_EXT` | ≤ 1.5 A | EBS valve 1 |
| 3 | `EBS_VALVE_2_EXT` | ≤ 1.5 A | EBS valve 2 |
| 4 | `ASSI_YELLOW_EXT` | ≤ 1.5 A | DSSI yellow lamps |
| 5 | `ASSI_BLUE_EXT` | ≤ 1.5 A | DSSI blue lamps |
| 6 | `LOWSIDE_1_EXT` | ≤ 1.5 A | pump or fan 1 (low side) |
| 7 | `LOWSIDE_2_EXT` | ≤ 1.5 A | pump or fan 2 (low side) |
| 8-10 | `GND` | ≤ 4.5 A | valve and lamp returns |
| 11, 12 | spare (No ERC) | | |

J1208 ACC, ATM13-08PA-BM01 (key A), the accumulator:

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1, 2 | `CAN_ACC_H`, `CAN_ACC_L` | signal | ACU, BMS, charger |
| 3 | `TS_ACTIVE_SENSE_EXT` | 1 mA | ACU TS-active line |
| 4 | `GND` | 0.1 A | return |
| 5 | `BSPD_HALL` | signal | DHAB current sensor output |
| 6 | `BSPD_SENS_5V` | ~20 mA | DHAB supply |
| 7 | `GND` | ~20 mA | DHAB return |
| 8 | spare (No ERC) | | |

J1209 COCKPIT, ATM13-08PB-BM01 (key B), DSMS and sounders:

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1 | `DSMS_SENSE_EXT` | 1 mA | DSMS sense contact |
| 2 | `GND` | 1 mA | return |
| 3 | `RTD_BUZZER_EXT` | ≤ 0.5 A | RTD buzzer |
| 4 | `DV_ALERT_SOUND_EXT` | ≤ 1 A | Emergency alert sounder |
| 5 | `GND` | ≤ 1.5 A | sounder returns |
| 6-8 | spare (No ERC) | | |

J1210 SENSORS-A, ATM13-08PC-BM01 (key C), LiDAR power and sync, telemetry radio:

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1 | `LIDAR_PWR` | ≤ 2.95 A | OS1 power (sensor cable pin 1) |
| 2 | `GND` | ≤ 2.95 A | OS1 return (pin 7) |
| 3 | `LIDAR_SYNC_OS1` | signal, 5 V, ≤ 10 mA | OS1 SYNC_PULSE_IN (cable pin 2), from U1202 and R1208 (Q25) |
| 4 | `GND` | signal | sync return |
| 5 | `USB_TELEMETRY_VBUS` | 0.5 A limit | radio VBUS |
| 6, 7 | `USB_TELEMETRY_P`, `USB_TELEMETRY_N` | signal | radio D+/D- (full speed) |
| 8 | `GND` | 0.5 A | radio return |

J1211 SENSORS-B, ATM13-08PD-BM01 (key D), the VectorNav:

| Pin | Net | Current | Destination |
|---|---|---|---|
| 1 | `VN_PWR` | 0.5 A limit | VN supply |
| 2 | `GND` | 0.5 A | VN return |
| 3 | `VN_UART1_TX` | signal | VN UART1 RX (from the MCU) |
| 4 | `VN_UART1_RX` | signal | VN UART1 TX (to the MCU) |
| 5 | `VN_SYNC_OUT` | signal | VN time pulse (to the CM5) |
| 6 | `VN_UART2_RX` | signal | VN UART2 TX (to the CM5) |
| 7 | `VN_UART2_TX` | signal | VN UART2 RX (from the CM5) |
| 8 | `GND` | signal | signal return |

J1212 LiDAR Ethernet and J1213 debug Ethernet, HARTING 21 03 381 4804 (M12 X-coded female):

| Pin | J1212 net | J1213 net | Destination |
|---|---|---|---|
| 1, 2 | `ETH_LIDAR_TRD0_P/N` | `ETH_DEBUG_TRD0_P/N` | pair A |
| 3, 4 | `ETH_LIDAR_TRD1_P/N` | `ETH_DEBUG_TRD1_P/N` | pair B |
| 5, 6 | `ETH_LIDAR_TRD2_P/N` | `ETH_DEBUG_TRD2_P/N` | pair C |
| 7, 8 | `ETH_LIDAR_TRD3_P/N` | `ETH_DEBUG_TRD3_P/N` | pair D |
| S | `CHASSIS` | `CHASSIS` | cable shield (the Bob Smith terminations on 10) |

J1214 GMSL2, Rosenberger 59S2AA-400A5-Z: 1 `GMSL2_CAM0` (the ZED X), 2 `GMSL2_CAM1` (spare
camera), S `GND`. Pad 1 is the port on the right seen from the mating side.

J1215 (CM5 USB boot) and J1216 (Orin recovery), GCT USB4105-GF-A: A6/B6 D+
(`USB_CM5_BOOT_P`, `USB_ORIN_RECOVERY_P`), A7/B7 D-, A5/B5 CC1/CC2 to GND through 5.1k
(R1201-R1204), A1B12/B1A12 and the shell `GND`; A4B9/B4A9 (VBUS) and A8/B8 (SBU) unused.

J1217 consoles, Samtec FTSH-105-01-F-DV-K: 1 `MCU_CONSOLE_TX`, 2 `MCU_CONSOLE_RX`,
3 `UART_CM5_CONSOLE_TX`, 4 `UART_CM5_CONSOLE_RX`, 5 `UART_ORIN_CONSOLE_TX` (1.8 V),
6 `UART_ORIN_CONSOLE_RX` (1.8 V), 7 `CM5_NRPIBOOT`, 8 `GND`, 9 `ORIN_FORCE_RECOVERY_N`,
10 `GND`.

**Left unused on purpose** (No ERC on the pin): the spares J1204-12, J1207-11/12, J1208-8,
J1209-6/7/8; J1215/J1216 VBUS and SBU (self-powered device ports, no alternate modes);
U1201 FAULT and DELAY (diagnostics off). `POC_CAM0/1` reach the FAKRA centre pins through the PoC
filters drawn here (tq #522, [The camera](#the-camera-11_gmsl2)). Not on a connector: SWD and BOOT0 (J4, J5 on 04).

The footprints (`AMPHENOL_ATF13-2P/-4P/-12P`, `AMPHENOL_ATM13-08P/-12P`,
`ROSENBERGER_59S2AA_FAKRA2`, `GCT_USB4105`) were built from the vendors' recommended PCB
layouts and passed the drawing check (footprint_compare_drawing); 3D bodies are extruded boxes
of the drawings' outline, centred on the pads (the real bodies sit forward of the pins: place
from the STEP models at layout). The BSPD's reset button (IF-16) is dropped (Q17); the
CS+/CS- jacks (IF-67) are on the ACC harness by the current sensor, not on this board.

## Schematic sheets

B size (Tabloid 17 x 11 in, `altium/KSU_Sheet_B.SchDot`), re-flowed block by block (tq #571). A block with several pages keeps its number as a block sheet: sheet symbols for its pages, the block's ports to `00_Top` and the harnesses between its pages. Page N / M in the title block comes from each sheet's `SheetNumber` and `SheetTotal`, set in hierarchy order (block sheet before its pages) after every block re-flow. Page numbers stay free for the SPI GPIO expanders (#576), the USB hub with consoles and Tag-Connect (#574) and software CAN termination (#573).

| Sheet | Size | Content |
|---|---|---|
| `00_Top` | B | the twelve block symbols joined by 27 interface harnesses (one per bundle: `MCU_ADC`, `CM5_LINK`, `NET_MGMT`, `ETH_LIDAR` ...); only `WDT_CLR_N` and `SDC_BSPD_IN/OUT` are single wires; no rails (power ports). Each block sheet ends its bundles in harness connectors and harness ports; 04_MCU's page harnesses run straight to its harness ports |
| `01_Power_Input` | B | block sheet: three pages; `LV_IN` to 01_1 and 01_3 (the BSPD island's own feed); the block's 9 ports to `00_Top` |
| `01_1_Power_LV_Input` | B | LV input TVS, reverse block, surge stopper and breaker (Q101, Q102), U101 LM74930-Q1 and its settings |
| `01_2_Power_Offboard` | B | eFuses for off-board loads: U102 `FRONT_PWR`, U103 `VN_PWR`, U104 `GSS_PWR` |
| `01_3_Power_Feeds` | B | `ACT_PWR` (D104), U105 `12V_AUX` buck, `LV_BSPD` (F101, D105, R119, D106), U106 `LV_HU` and U107 `LV_ORIN` eFuses |
| `02_Rails` | B | block sheet: three pages, the block's 7 ports to `00_Top` |
| `02_1_Rails_MCU` | B | `VIN_MCU` OR-ing (U210, U211 LM74700-Q1), U201 `5V_BSPD`, U203 `3V3_MCU`, U202 `5V_MCU` buck, U208 hold-up leg switch |
| `02_2_Rails_Sensor_Net` | B | U204/U205 sensor supply trackers, U209 `LV_NET` eFuse, U206 `3V3_NET` buck |
| `02_3_Rails_CM5` | B | U207 `5V_CM5` buck (output capacitors on a second row) |
| `03_BSPD` | B | block sheet: three pages; harnesses `BSPD_THR` (VTH_I, VTH_P, VMID, VTH_HI, VTH_LO: 03_3 to 03_1), `BSPD_CMP` (I_HIGH, P_HIGH, SOK_RAW: all three pages), `BSPD_TMR` (TIMER, PRE_N, SOK_FILT: 03_1 and 03_2), single link `BSPD_TRIP` (03_2 drives, 03_3 reads); the block's 9 ports to `00_Top` |
| `03_1_BSPD_Sensing` | B | sensor inputs (DHAB current, brake pressure, TP301/TP302), comparators U301/U302, U306 `BSPD_SENS_5V` sensor supply |
| `03_2_BSPD_Timer_Latch` | B | U303 latch, Q301 relay driver, K301 SDC contact; the 0.5 s persistence timer and sensor-fault filter |
| `03_3_BSPD_Thresholds_Status` | B | threshold dividers (VTH_I, VTH_P, VMID, VTH_HI/LO), U304/U305 status buffers to the MCU |
| `04_MCU` | B | block sheet: `MCU core` and `MCU GPIO`; `MCU GPIO` carries one harness per interface: `MCU_ADC`, `SAFETY_IN` (DSMS, EBS state, RES, TS active), `BSPD_STATUS`, `INV_EN`, `SAFETY_OUT` (DV relay, EBS valves, STEER_EN, ASSI, buzzers, low sides, watchdog), `HS_CTRL`, `POWER_CTRL` (enables, power-goods, LV sense, hold-up), `MCU_CAN` (three buses and `CAN_STB`), `DAQ_SPI`, `CM5_LINK`, `ORIN_LINK`, `NET_MGMT`, `MCU_UART` (console, VN UART1, GSS), and `MCU_SWD`, `MCU_IMU` to `MCU core`. Until `00_Top` is re-flowed, a harness connector per interface breaks each harness out to the block's 101 single ports |
| `04_1_MCU_Core` | B | U1A supply and decoupling, U1B reset, boot and 25 MHz clock, U2 IMU, J4 SWD |
| `04_2_MCU_GPIO` | B | U1C to U1I (ports A to G) with a net label on every pin; below them the 15 interface harness connectors |
| `05_MCU_Analog` | B | block sheet: six pages, one per four input channels (the old sheet's channel rows); harness `DIN_SENSE` (DIN_DSMS_SENSE, DIN_RES_GO, DIN_RES_STOP_SENSE: 05_5 to the buffers on 05_6); the block's 42 ports to `00_Top` |
| `05_1_Analog_In_A`, `05_2_Analog_In_B` | B | APPS1/2, BSE, steering; front/rear brake and EBS pressure: divider, RC, BAT54S clamp, test point per channel |
| `05_3_Spare_Analog_A`, `05_4_Spare_Analog_B` | B | spare analog channels 1-6 and the SDC sense dividers (`ADC_SDC_IN`, `ADC_SDC_OUT`) |
| `05_5_Digital_In_A`, `05_6_Digital_In_B` | B | DSMS, RES go/stop, EBS state, TS active input conditioning; U501-U503 buffers to the MCU |
| `06_Safety_Outputs` | B | block sheet: six pages; harnesses `SAFETY_ARM` (SAFE_EN and the 10 MCU arming lines, 06_1 to the gates on 06_2), `GATED_INV_EN` (06_2 to U606), `GATED_EBS` (06_2 to U607), `HS_DIAG` (diagnostic enable, SEH, SEL, FAULT: 06_1 and all four high sides), single link `G_DV_RELAY` (06_2 drives U608); the block's 40 ports to `00_Top` |
| `06_1_Watchdog_Inputs` | B | U601 watchdog, U602 arming latch, MCU inputs (series R and pull-downs) |
| `06_2_Gating_Low_Sides` | B | U603-U605 AND gates on `SAFE_EN`, low-side drivers Q601/Q602 |
| `06_3_High_Side_U606` ... `06_6_High_Side_U609` | B | one TPS4H160B-Q1 each: U606 inverter enables, U607 EBS valves and `STEER_EN`, U608 DV relay, RTD buzzer, DV alert, U609 ASSI lamps |
| `07_CAN` | B | block: four page symbols; `CAN_STB` is one block port joined to the ACC, INV and FRONT pages; `DAQ_VSUP` runs from 07_3 to 07_4 |
| `07_1_CAN_ACC`, `07_2_CAN_INV` | B | TCAN1044AV-Q1 U701/U702, choke, split termination behind the DIP switch, ESD |
| `07_3_CAN_FRONT_DAQ_Supply` | B | U703 FRONT transceiver; TPS7B4253-Q1 U705 making `DAQ_VSUP` from `LV_PROT` |
| `07_4_CAN_DAQ_Controller` | B | TCAN4550-Q1 U704 on SPI2, 40 MHz crystal, DAQ termination and ESD |
| `08_CM5` | B | block sheet: four pages, harnesses `CM5_CAN` (TCAN4550 SPI, INT, RST), `CM5_PCIE` (PCIe lane, clock, CLKREQ, PERST, NVME_EN), `CM5_HOLDUP` (LTC3350 I2C, SMBALERT, PFO, CAPGD), `CM5_VN` (VN UART2 and SYNC_OUT buffer nets); the block's 30 ports to `00_Top` |
| `08_1_CM5_Module` | B | U801A/B/E power, ground and unused MIPI/HDMI, U801D GPIO, U801C Ethernet/PCIe/USB, MCU links (U805) |
| `08_2_CM5_NVMe_CAN` | B | J801 M.2 NVMe with the 3V3_NVME buck (U802), U803 TCAN4550 DAQ CAN controller |
| `08_3_CM5_Holdup` | B | U806 LTC3350 hold-up power stage, its dividers and timing, the step-up enable (Q805) |
| `08_4_CM5_VN_DAQ_Supply` | B | U807 VN UART2/SYNC_OUT buffers, U804 DAQ_VSUP LDO |
| `09_Orin` | B | block sheet: five pages; harnesses `ORIN_BB` (buck-boost enable and PGOOD between 09_1 and 09_2) and `ORIN_CAN_IO` (CAN TXD/RXD between 09_5 and 09_3), single links `ORIN_SYS_RST_N` (09_2 to 09_3, enables U903) and `ORIN_HB` (09_2 to 09_4); the block's 42 ports to `00_Top` |
| `09_1_Orin_BuckBoost` | B | U902 LM5176-Q1 `VIN_ORIN` buck-boost: power stage Q901-Q904, L901, R912, its timing and compensation, TP901, TP902 |
| `09_2_Orin_Module` | B | U901A power and control (`POWER_EN` diode AND, `MODULE_ID`), U901B ground, reset and sleep (Q905, Q906), force recovery, heartbeat |
| `09_3_Orin_Rails_CAN` | B | U903 `3V3_ORIN` buck, U904 `5V_ORIN` LDO, U905 DAQ CAN transceiver |
| `09_4_Orin_PCIe_NVMe` | B | U901C PCIe, Ethernet, USB with the PCIe TX AC caps; J902 M.2 NVMe |
| `09_5_Orin_IO_Cameras` | B | U901D GPIO, UART, I2C, CAN pins (room for #581's UART link); U901E CSI-2 and the unused display pins |
| `10_Ethernet` | B | block: four page symbols; `SW_STRAPS` and `SW_MDI_P1-4` harnesses and `SW_RESET_N` link the pages |
| `10_1_Ethernet_Switch` | B | KSZ9477S U1001, SPI level shift to the MCU U1005-U1007 |
| `10_2_Ethernet_Clock_ESD_LIDAR` | B | 25 MHz crystal, bias and straps, port ESD D1003-D1006, LIDAR power switch U1004, reset Q1002 |
| `10_3_Ethernet_Supplies` | B | `1V2_NET` buck U1002, `2V5_NET` LDO U1003, decoupling |
| `10_4_Ethernet_Magnetics` | B | magnetics T1001-T1004, Bob Smith terminations |
| `11_GMSL2` | B | block: three page symbols, no page-to-page links (every crossing net is a rail, a power port) |
| `11_1_GMSL2_Deserializer` | B | MAX9296A U1103, crystal, straps, link coupling and termination |
| `11_2_GMSL2_Decoupling_PoC` | B | deserializer decoupling; camera power-over-coax high sides U1101/U1102 |
| `11_3_GMSL2_Supplies` | B | `1V2_GMSL` buck U1104, `1V8_GMSL` LDO U1105 |
| `12_Connectors` | B | block sheet: five pages; `BSPD_SENS_5V` (12_1 and 12_2) and the telemetry USB pair (12_3 and 12_5) joined here, `USB_TELEMETRY_VBUS` and `LIDAR_SYNC_OS1` linked 12_3 to 12_5; the block's 94 ports to `00_Top` |
| `12_1_Conn_Power_ACC` | B | J1201 PWR, J1202 SDC, J1207 ACT, J1208 ACC |
| `12_2_Conn_Front_Rear` | B | J1203 FRONT-A, J1204 FRONT-B, J1205 REAR-A, J1206 REAR-B |
| `12_3_Conn_Sensors_Cockpit` | B | J1209 COCKPIT, J1210 SENSORS-A, J1211 SENSORS-B, U1205 RS-232, U1202 OS1 sync buffer |
| `12_4_Conn_Ethernet_Camera` | B | J1212/J1213 M12 X-coded, J1214 twin FAKRA, the GMSL2 PoC filters |
| `12_5_Conn_USB_Debug` | B | J1215/J1216 USB-C, J1217 consoles, ESD arrays, the Orin console shifters, U1201 telemetry VBUS and its LV-present gate (#574 reworks this page) |

## Layout setup

Decided 2026-12-26 (user); applies when the PCB is started.

- **Stack-up: 6 layers.** Needed for the KSZ9477S's thermal path (121 °C junction at 85 °C,
  Q20), the Orin's SO-DIMM and the controlled-impedance routes; build it from the chosen
  fab's standard 6-layer stack.
- **Controlled impedance:** PCIe (the NVMe links, 85 Ω differential), USB (90 Ω
  differential), Ethernet MDI and RGMII-side pairs (100 Ω differential), MIPI CSI-2 (100 Ω
  differential, matched within each lane group), the GMSL2 coax (50 Ω single-ended to the
  FAKRA). Widths and gaps from the fab's impedance calculator for the chosen stack.
- **Fab rules:** from JLCPCB's and/or PCBWay's published capabilities, set at layout time
  (track/gap, drill, annular ring, via-in-pad, solder-mask dam). Watch: the KSZ9477S's
  TQFP-128 at 0.4 mm pitch leaves a 0.15 mm solder-mask web between lands (1:1 mask); check
  it against the fab's minimum dam for the mask colour, and gang-relieve the rows if it is
  under it.
- **Board outline (provisional):** from the vehicle computer's enclosure envelope in
  `analysis/kmslap/chassis/packaging.py` (rev 2, seat-back pack: the box over the inverters
  in the rear box), 220 x 170 x 60 mm including the Orin heatsink, marked ESTIMATE there:
  start from about 210 x 160 mm inside the walls, and revisit with the enclosure design.

### 3D models (tq #572)

Every footprint in `Vehicle Computer.PcbLib` has a 3D body on Mechanical 11 ("3D Body Top"),
except `KEYSTONE_5019` (test points: bare pads, no body) and `SAMTEC_FTSH-105-01-XX-DV-K`
(removed by #574). The vendor STEP models are embedded in the library. Each one was checked
outside Altium: the STEP was meshed with FreeCAD and drawn turned and moved as linked over the
footprint's pads (top, front, side). Altium's body box after linking matched that box to 0.01 mm
on every part, which confirms Altium's X-then-Y-then-Z rotation order. The checks were the
terminals over the lands, the seating plane at z = 0 (the drawing's height above the board),
and the mating face. Footprint origins stay as built: mating faces point -Y except the FAKRA
(+Y, so pad 1 is the right-hand port seen from the mating side, as its description says) and
the M12 (-X, the board edge 2.0 mm past the shield pin).

| Footprint | Model | Rotation X/Y/Z (deg), offset X/Y/Z (mm) | Notes |
|---|---|---|---|
| `AMPHENOL_ATF13-2P` | ATF13-2P-BM01 | 180/0/0, 0/-4.70/7.30 | top 18.0 mm (drawing), pins 4.4 mm below the top surface |
| `AMPHENOL_ATF13-4P` | ATF13-4P-BM01 | 0/180/0, 0/-23.88/8.55 | 20.5 mm |
| `AMPHENOL_ATF13-12P` | ATF13-12PA-BM01 | 0/0/0, 0/-30.25/11.10 | 22.2 mm |
| `AMPHENOL_ATM13-08P` | ATM13-08PA-BM01 | 0/-90/-90, 0/-29.30/16.55 | 33.1 mm; Amphenol draws the mating axis on Z |
| `AMPHENOL_ATM13-12P` | ATM13-12PA-BM01 | 0/-90/-90, 0/-29.30/16.55 | 33.1 mm |
| `ROSENBERGER_59S2AA_FAKRA2` | 59S2AA-400A5-Z | 90/0/0, 0/10.14/4.35 | seated on the standoff ribs, 10.6 mm |
| `HARTING_21033814804_M12X_ANG` | HARTING 100561932MOD000A | -90/0/180, -18.15/0/5.80 | M12 axis 5.8 mm over the board (drawing); hex below the board top past the edge; height set to 16.3 mm (was 21) |
| `TE_M2_KEYM_4P2H` | TE 1-2199230-6 rev B3 | 90/0/0, 0/-2.50/2.21 | pegs on H1/H2, key gap over the pad gap, 4.1 mm |
| `TE_2309409_SODIMM260_H5.2` | TE 2309409-1 | 90/0/0, 0/-20.85/2.88 | replaces phase 1's unturned link (it sat 25.9 mm below the board) |
| `RPI_CM5_2xDF40C-100DS` | RPI_CM5R5 | 0/0/90, 20/-27.50/1.50 | module underside at the 1.5 mm stack; plugs over the pads, holes 33 x 48; the carrier's DF40 receptacles are not modelled |
| `TE_2340901_USBC_MID` (new) | TE 2340901-1 | 90/0/0, 0/-3.35/0.04 | mid-mount: the body hangs 1.54 mm below the board top, so it needs the **board cutout** outlined on Mechanical 1 (8.94 x 6.70 mm + 0.1); origin at the body centre, product edge at y = -3.35 |
| `TE_PCJ_1721531` (new) | TE 1721531-4 rev G | 180/0/0, 0/0/0 | 14.6 mm body |
| `TE_2337822_SMD24` (new) | TE 2337822-5 rev A | 0/0/0, 0/0/7.24 | pin-1 dimple over pad 1 |
| `CAPPRD750W80D1850H4200_TVA1840` | made here (FreeCAD) | 0 | D 18.5 x 42 mm cylinder, 0.5 mm standoff, a flat on the - side (pad 2); **check pad 1 = +** against the cell's marking |
| `CAPAE1030X1700N_CHEMICON_JH0G` | made here (FreeCAD) | 0 | 10.3 mm seat plate (chamfers on pad 1, +), D 10 can, 17.0 mm |

The other footprints keep extruded boxes (allowed for this library): the outline of their
assembly drawing at the datasheet's A max (the footprint height). 32 footprints that had no body
got one, and the header got a housing and two posts (8.5 mm). Vendor STEPs for the chips and
inductors were not downloaded (Bourns and Coilcraft return 403 to scripts; ST, TI, Microchip and
ADI need a login).

New footprints, from TE's customer drawings with the lands compared to the figure
(footprint_compare_drawing):

- **`TE_2340901_USBC_MID`**, the on-board hub's USB-C (#574 places it), from drawing 2340901
  rev A. It has 12 lands: GND ±3.20, VBUS ±2.40 (0.6 x 1.15 mm), and 8 signal lands 0.3 x 1.15
  mm at 0.5 mm pitch, 5.22 mm behind the front shell slots. There are four plated shell slots,
  0.6 x 1.8 mm (front, 2.2 mm from the product edge) and 0.6 x 1.4 mm (rear, 4.0 mm further back),
  on 11.24 mm centres. The pads are named as the GCT_USB4105 symbol's pins (A1B12 ... B1A12, S),
  so that symbol links without a pin change.
- **`TE_PCJ_1721531`**, the relay: PCJ-105D3MH,303 = **TE 1721531-4** (5 V coil, 5 A,
  confirmed in drawing 1721531 rev D2's part table, p. 2; 1721081-9 is the 3 A ",301"). The
  drilling diagram gives coil pins 1 and 2 4.7 mm apart (Ø1.1), COM 3 11.5 mm from pin 2 and
  NO 4 7.0 mm further (Ø1.0), all on 2.0 mm pads. The pin numbers differ from the G5Q symbol's
  (coil 1-5, COM 2, NO 3), so the relay needs its own symbol (tq #571).
- **`TE_2337822_SMD24`**, the Ethernet magnetics, from drawing 2337822 rev A2. It has 24 lands
  of 0.76 x 2.20 mm at 1.27 mm pitch, rows with a 13.1 mm gap (centres ±7.65). The pinout is
  the HALO TG111-E001J24 circuit A pinout pin for pin (TCT 1/4/7/10, TD± 2-3/5-6/8-9/11-12,
  MCT 24/21/18/15, MX± 23-22/20-19/17-16/14-13). OCL is 350 µH min (100 kHz, 0.1 V, 8 mA), the
  same as HALO's. Each channel has separate chip-side and line-side centre taps, as T1001-T1004
  already use. The rating is 1500 Vrms and -40 to +105 °C (HALO: +85 °C). The TG111 symbol links
  to it unchanged.

The symbol links (SchLib) are #571's; the library was not saved from here (tq #572 note).

## Bring-up and HIL tests

### Bring-up, one domain at a time

1. **Bare board**: LV from a current-limited supply. Input protection: reverse polarity,
   9 V and 32 V, a surge.
2. **BSPD alone** (MCU not fitted or held in reset, module domains off: P-13): `5V_BSPD`;
   the power-on clear; with a current source on the sensor input (or the CS+/CS- coil) and a
   pressure source on the brake input, measure the trip time at TP309/TP311 and at the
   contact (both conditions: 0.31 s nominal, 0.455 s worst case, never 0.5 s), the
   open/short trips on each input, the latch holding through the inputs returning to
   normal and clearing only at a power cycle, and that a fault present at power-on keeps
   the relay open. Check `VTH_I` (6.3 A, 2.656 V) and `VTH_P` (30 bar) at TP303/TP304.
3. **MCU domain alone** (modules not fitted): rails, the MCU over SWD (J4), BOOT0 (J5), the
   watchdog's trip (P-6), every safety output's default (P-5), the analog front ends against
   a calibrated source (R-1, R-2, R-4) and the ratiometric reading with the supply swept,
   each CAN bus in loopback and to a USB adapter, the DAQ bus through the SPI controller,
   the BSPD state lines.
4. **Front node link**: a USB CAN FD adapter (or #459's board) as the front node on FRONT:
   frames at rate, then bad CRC, a stuck counter, a gap: torque to 0 within the deadline
   (R-38). `FRONT_PWR`'s eFuse and power-cycle.
5. **Sequencing** (P-2, P-3): scope the start-up, then each domain's enable and PG, with
   dummy loads in the module sockets.
6. **Network domain**: the switch's ports, PTP between two bench hosts.
7. **CM5**: fit it, flash over `USB_CM5_BOOT`, boot NixOS (a new `software/os` host), its CAN
   on DAQ (the SPI CAN controller's driver), the logger's NVMe, PTP. The hold-up: cut LV
   mid-recording; the logger syncs and unmounts, the file is intact.
8. **Orin**: fit it, flash over `USB_ORIN_RECOVERY` (jetpack-nixos, a new carrier
   configuration in `software/os`), NVMe, its CAN, PTP, then the camera through the
   deserializer (the camera's driver and device tree).
9. **Partition checks**: P-1, P-8, P-10, P-11, P-12, P-13 on the assembled board.
10. **Netlist checks** (P-3, P-4, P-7, P-9, P-13): a script over the exported netlist (Altium now; KiCad's for the old sheets), run
   in CI once the schematic has parts. `tools/erc_check.py` already fails on any ERC error and
   on a dangling label or unconnected pin on the sheets that have parts.

### HIL: the big sim on the board's connectors (tq #458)

The big sim (`sim/`, `nix run .#big-sim`) runs the car with the VCU's firmware as a Linux
program. #458 bridges its virtual buses to real CAN so a real board takes the SIL's place;
this board is its second target after rev5.

- **CAN**: the sim's `vcan_acc`, `vcan_inv`, `vcan_daq` bridged to USB CAN FD adapters on
  the board's ACC, INV and DAQ pins, and a fourth adapter playing the front node on FRONT.
  The plant plays the inverters, BMS, ACU, sensor nodes and the front node, as it does for
  the SIL.
- **Analog and digital I/O**: a HIL I/O box (DACs and GPIO, driven by the sim) on REAR, ACC
  and COCKPIT (and FRONT's fallback group): brake and EBS pressures as voltages, the BSPD's
  current and brake inputs, the DSMS, Go, Stop, the EBS state; it reads back every safety
  output, lamp and the SDC through the BSPD. Faults are injected at the connector as
  `firmware/vcu/renode/test_pedals_hil.py` does today (open, short to ground, to the sensor
  supply, to GLV), and on the FRONT bus as E2E faults.
- **The modules run their real programs**: the CM5 `ksu_daq_control` and the logger, the
  Orin the autonomy stack. The camera and LiDAR are the sim's (Zenoh, over the debug
  Ethernet) until a sensor sim feeds the real inputs.
- **Real time**: the board's MCU runs on its own clock, so the run is real time (not
  `--fast`), unless the MCU's firmware takes the sim's clock as the SIL does
  (`sil_main.cpp --clock-fds`); #458 decides.
- **What it runs**: every mission, and every fault the sim has (`--fault stack-silent`
  and the rest), each ending in the expected status; plus the faults only real hardware
  has: kill a module's power, hang a module, hold the MCU in reset (P-5, P-8), drop or
  corrupt the front node's frames (R-38), trip the BSPD with the MCU halted (P-13).
  The pass criteria are the big sim's scorer and the requirement IDs above.

## Open questions

Each with a recommendation. These need the user. (Q1, Q2, Q3, Q4, Q6, Q7, Q8, Q12, Q13, Q14, Q16, Q17, Q22, Q23, Q24, Q25 and Q26 are decided:
[Decisions log](#decisions-log).)

- **Q4. The DV relay: on the board or in the harness?** Decided 2026-12-26 (user): **on the
   board**. The SDC already passes through the board for the BSPD (IF-13, IF-14). Drawn today
   in the harness with the board driving its coil (IF-28); moving the relay and its SDC
   contacts onto the board is a schematic change still to draw (relay rated for the SDC
   current, its contacts in series in the SDC path, the coil on the existing high side).
- **Q5. The PTP grandmaster and time source.** Recommend: the CM5 as grandmaster,
   disciplined by the VectorNav's GNSS time and pulse (IF-54); the switch a transparent
   clock; the Orin and the OS1 follow. Drawn that way on 10_Ethernet (the MCU sets up the
   transparent clock over SPI6); confirm.
- **Q6. The remote stop's interface.** Decided 2026-12-26 (user): as drawn, discrete Go and
   E-stop lines to the MCU (IF-24, IF-25), Stop wired into the SDC as the rules have it, plus
   the RES receiver's CANopen on the FRONT bus.
- **Q7. Inverter hard-wired enable.** Decided 2026-12-26 (user): hard-wired enables as drawn
   (IF-31 to IF-34 on the GLV-level high sides; the DTI F-SiC digital inputs take ≤ 28 V, low
   ≤ 1 V, high ≥ 2 V). Left: confirm against the DTI application manual which input is the
   drive enable, once it is in the repo.
- **Q9. The EBS's sensors and actuators.** Waits on the brake-system design (user,
   2026-12-26). Until then the board keeps its generic EBS interface: two pressure inputs, two
   valve outputs (06, ≤ 1.5 A a valve, inductive energy inside the TPS4H160's 40 mJ clamp; a
   bigger valve needs a Zener-clamped freewheel) and a state input.
- **Q10. The module-to-MCU path: CAN only, or SPI too?** Recommend: keep the DAQ bus
  frames (R-26: no firmware change, the HIL works unchanged) and route the CM5-MCU SPI
  link (SPI1, drawn) as a second, private path for later.
- **Q11. The fourth CAN bus.** User, 2026-12-26: **no 4th CAN**. As drawn the MCU has four
  buses: ACC (FDCAN1), INV (FDCAN2), FRONT (FDCAN3) and DAQ on the SPI controller U704
  (TCAN4550-Q1, 07_CAN). Open: whether that means no bus beyond these four (nothing to
  change), or dropping U704 and sharing FDCAN3 between FRONT and DAQ. Recommend the first:
  the front node's E2E frames keep a native FDCAN and DAQ stays the HIL's bus (R-26).
- **Q12. The LV budget.** Decided 2026-12-26 (user): accept about 69 W typical and 128 W
  peak for this board and its sensors (~10.7 A at 12 V). Left with the LV battery and GLV
  fuse design: the ACU's 8.25 A GLV current range is under the 12 V peak, so the battery,
  the fuse and the ACU's range follow this budget; the Orin runs at 25 W.
- **Q15. The front node: confirm the digital pedal rules.** FSAE 2027 T.4.2.8 and T.4.3.3
  allow APPS and BSE over "a digital data transmission bus such as CAN"; T.4.2.11b and
  T.4.3.5b-c require detecting sensor failure, out-of-range signals, message corruption,
  message loss and time-outs, and a sensor failure must stop motor power immediately;
  T.4.3.5a asks for the BSE's failure modes, detection and tests in writing (the ETC
  Systems Form). Recommend: build to it (R-38), write the failure-mode description with
  #459, and confirm with the FSAE rules committee or the tech inspectors before the car
  is built, keeping the analog fallback group drawn until then.
- **Q16. The BSPD's brake sensor.** Decided 2026-12-26 (tq #540): option (a), the BSPD's own
  sensor on a rear brake line near the board: **Honeywell MLH100BST06A**, MLH series heavy-duty
  transducer, 0-100 bar sealed gauge, 0.5-4.5 V ratiometric from 5 V (output A), integral
  Deutsch DTM04-3P (connector T), 1/8-27 NPT port (06); proof 200 bar, burst 1000 bar; total
  error band ±2 %FSS (±2 bar) from -40 to 125 °C (sealed gauge over 300 psi, connector T);
  response < 2 ms; IP65 or better (Honeywell datasheet 008118 issue 8). Industrial, not AEC:
  no AEC-Q100 0-100 bar ratiometric part with a public data sheet was found. Wiring as drawn:
  J1206 (REAR-B) pin 11 `BSPD_SENS_5V`, pin 10 `BSPD_BRAKE_PRESS`, pin 12 `GND`; the harness
  maps them to the DTM04's supply, output and ground. Transfer function: VOUT = VS (0.1 + 0.8
  P / 100 bar); `BSPD_SENS_5V` tracks `5V_BSPD`, the comparators' reference, so the threshold
  is ratiometric. Left: the rules question (does a second pressure sensor read only by the
  BSPD count as EV.4.6's hard-braking signal); if not, option (b).
- **Q17. How the BSPD resets.** Settled 2026-12-26 (tq #558): the latch clears only at
  power-on, and the island's supply `LV_BSPD` comes from `LV_IN` ahead of U101, with U101 in
  latch-off, so only a real GLV power cycle (the GLVMS, a manual act at the car) clears it;
  no U101 retry, UVLO dip or breaker trip does. The external button (IF-16) stays dropped.
  Left: Recommend: confirm
  with the rules committee or the inspectors that a GLVMS cycle is an acceptable reset (the
  GLVMS sits by the main hoop, out of the seated driver's reach, T.9.3); if not, add the
  button back on `CLR_N` by the main hoop, keeping the power-on clear.
- **Q27. U101's over-voltage clamp in latch-off.** With R120 100k across C110 the clamp's
  timer current (4.5-6.6 µA) can't charge TMR to the trip, so an input held above 34.2 V is
  clamped by Q101 indefinitely (dissipating (VIN - 34.2) x I) instead of being cut. No value
  of R gives both latch-off and the clamp timeout over the full spread (latch needs R < 297k,
  the clamp timeout R > 311k). Recommend: keep 100k (a 12 V GLV can't hold the input above
  34 V; surges are milliseconds and the TVS takes them), or move to a cut-off at OV (OVCLAMP
  off) if the GLV battery could be 24 V.
- **Q28. `VN_PWR` above the VN-300 Rugged's 14 V.** UM005 2.2.1 gives 3.3-14 V; `VN_PWR` is
  `LV_PROT` through U103 (up to 34.2 V). Recommend: move U103's VS to `12V_AUX` (0.1 A more on
  U105). Not changed in tq #558.
- **Q18. The BSPD's hard-braking threshold.** Drawn: R309/R310 38.3k/19.6k, `VTH_P` = 5 x
  19.6 / 57.9 = 1.693 V = 0.3385 VS. With the MLH100's transfer function that is (0.3385 - 0.1)
  / 0.8 x 100 bar = **29.8 bar**, ±2 bar from the sensor's error band (27.8-31.8 bar) plus
  the resistors' 1 %. The sensor-check window (`VTH_LO` 0.15 V, `VTH_HI` 4.85 V) sits outside
  the MLH's 0.5-4.5 V span, so an open or shorted sensor still trips it. Left (unchanged):
  set the number from the brake design, the line pressure of a firm stop below lock-up with
  margin over the 20 bar the VCU holds in driverless; R310 alone moves it.
- **Q19. The Orin's documents and socket.** Closed (tq #519): the user downloaded DS-10712
  v1.7, DG-10931 v1.5, DA-11434 v1.0, TE's 2309409 drawing and both STEP models. Every U901 pin
  matches v1.7; the socket footprint is built and checked; the changes (`MODULE_ID` pull-up and
  legacy-module interlock, `POWER_EN` 4.7 V, `5V_ORIN` after `3V3_ORIN`, `CAM0_PWDN` unused) are
  in [The Orin domain](#the-orin-domain-09_orin). Left for bring-up: the 1.5 ms fall of
  `3V3_ORIN`.
- **Q20. The switch's symbol and grade.** Closed (tq #522): the user agreed to switch the
  pin-table check off for the one build; U1001 is placed in four parts, wired to the `SW_*`
  nets (the single-pin list is now empty), its TQFP-128 EP footprint built from Figure 8-2 and
  audited, and the straps held by resistors ([The network](#the-network-10_ethernet)). Left:
  the 6-layer stack-up or heatsink pad for the 121 °C junction, at layout. The history: the KSZ9477S's symbol is correct against its pin
  table, but the eda-agent check refuses it: the PDF's text layer prints AVDDL/AVDDH at pins
  10, 22, 36 and 41 letter-spaced ("AV D D L"). The part is industrial (-40 to +85 °C), not
  AEC-Q100. Recommend: switch "Symbol vs pin table" off for that one build (the pin list is
  in the sheet's note and `SW_*` labels), place U1001 and build its TQFP-128 EP footprint;
  keep the industrial part (no AEC-Q100 switch has 1000BASE-T PHYs; the modules are not
  automotive either) and lay it out on 6 layers for its 121 °C junction at 85 °C.
  Tried again (tq #519, 2026-12-26) with the user's download `KSZ9477S_DS00002392C.pdf`: it
  is byte-identical to the copy in hand (MD5 face5da3...), and the check, with the full
  129-pin multi-part symbol (ports 1-4; port 5, port 7, clock, management; port 6 and LEDs;
  power), finds 125 pins and still refuses the same four: 10 and 22 AVDDH, 36 and 41 AVDDL
  (its rows read "10 AV D D H", "4 TXRX1P_B 36 AV D D L"). `pdftotext` reads those rows
  cleanly; the check's own reader does not. U1001 stays unplaced and its footprint unbuilt
  until the user switches the check off for this one part.
- **Q21. The GMSL2 deserializer's documents.** The user downloaded the MAX9296A data sheet
  (tq #519) and U1103 is drawn from it. The PoC filter is drawn (tq #522) without ADI's
  restricted PoC guide, at the user's OK: Murata's M-3L-800-0 Bias-T (listed as ADI
  GMSL3/GMSL2-approved), 800 mA against the 0.5 A limit ([The camera](#the-camera-11_gmsl2)).
  **Validate it on the bench (S-parameters / eye)** before the camera is trusted: insertion and
  return loss of the tap against the GMSL2 channel limits, and the eye with LOCK and ERRB at
  6 Gbps forward and 187.5 Mbps reverse with the camera powered; if it fails, ADI's PoC guide
  (under NDA) or the ZED Link's own network is the reference. One gap remains: the package
  outline 21-0144 / land pattern 90-0130 (analog.com refuses scripts), so U1103 has no
  footprint. Recommend: download the 48-TQFN outline in a browser into `datasheets/`, then
  build the footprint.
- **Q22. ESD on the external Ethernet ports.** Closed 2026-12-26 (tq #540): D1003-D1006
  TI TPD4E05U06-Q1 (4 channels, 0.5 pF, VRWM 5.5 V, IEC 61000-4-2 ±12 kV, AEC-Q101) on all
  16 chip-side lines of T1003 (OS1) and T1004 (debug), `SW_P3_*`/`SW_P4_*`, on 10_Ethernet.
  On the chip side because diodes to GND on the line side would bridge the transformers'
  1500 Vrms isolation (IEEE 802.3). The symbol passes the pin-table check with the PDF's
  en-dash names (D1–, D2–); footprint `TI_DQA0010A_USON10` from TI's DQA0010A example board
  layout. Found on the way: HARTING's drawing and IEC 61076-2-109 put D3- on pin 7 and D3+
  on pin 8, while J1212/J1213 carry `TRD3_P` on 7 and `TRD3_N` on 8 (auto-polarity in
  1000BASE-T corrects it; fix the ports' order with the next 12_Connectors edit).
- **Q23. The M12 X-coded footprint.** Closed 2026-12-26 (tq #540): the user downloaded
  HARTING's drawing 21033814804 rev J; `HARTING_21033814804_M12X_ANG` is built from its
  recommended PCB layout and linked to J1212/J1213. HARTING's STEP is in `datasheets/3D`, not
  linked yet (its axes need matching in the 3D view).
- **Q24. ESD on the USB and console ports.** Closed 2026-12-26 (tq #540): D1201-D1205
  TPD4E05U06-Q1 at the connectors on 12_Connectors: D1201 the MCU and CM5 consoles, D1202
  the Orin console and the two boot straps (J1217), D1203 the telemetry USB D+/D- and the
  OS1 sync line (J1210), D1204 J1215 D+/D-/CC1/CC2, D1205 J1216 D+/D-/CC1/CC2. The CC nets
  are named now (`CM5_CC1/2`, `ORIN_CC1/2`). 5.5 V stand-off over 3.3 V UARTs, USB 2.0 and
  CC (≤ 2.6 V into the 5.1k Rd); 0.5 pF is far under USB 2.0 HS's budget. The new parts
  reach the sheet's ports by second ports of the same name (ERC warns "duplicate ports",
  intended).
- **Q26. The hold-up cells (C854, C855). Closed 2026-12-26 (tq #540).** The user chose Eaton's
  TVA1840-3R0606-R (60 F, 3.0 V, AEC-Q200) after downloading ELX1087: 13 mΩ max new, ≤ 200 %
  at end of life (26 mΩ, under the 29.5 mΩ limit at 22 W), 2.5 V at +85 °C (the charge target),
  18.5 x 42 mm. Two in series = 30 F: 11.8 s of backup at 22 W new, 8.3 s at end of life; the
  stack fills from empty in about 49 s at 12 V. Unchanged: charge voltage, charge and input
  current limits, power-fail and backup thresholds, inductor, switches. Changed: CCAP to 6 x
  22 µF (C857, C858 added) for the lower ESR, and VSHUNT to 2.6 V in the CM5's start-up
  ([The CM5's hold-up](#the-cm5s-hold-up-q13)).
- **Q25. The OS1 cable.** Decided 2026-12-26 (tq #540) from Ouster's OS1 hardware user
  manual rev D (downloaded): the sensor cable's pin 1 VCC_24 (22 AWG) and pin 7 GROUND go to
  J1210-1 `LIDAR_PWR` and J1210-2 `GND` as drawn; pin 2 SYNC_PULSE_IN to J1210-3; pin 3
  MULTIPURPOSE_IO unused; the four pairs (cable pins 4-6, 8-12) to the M12 (J1212), all in
  the harness from the flying-lead cable. SYNC_PULSE_IN is optoisolated: high 3.3-15 V at 5 mA
  minimum (10 mA at full turn-on), low ≤ 1 V. The CM5 PHY's 3.3 V `SYNC_OUT` can't promise
  3.3 V at 5 mA, so `LIDAR_SYNC` now drives one gate of U1202 SN74AHCT08Q-Q1 (TTL inputs,
  5 V from `5V_CM5`, ±8 mA, AEC-Q100; spare gates' inputs to GND) through R1208 100R to the
  new net `LIDAR_SYNC_OS1` on J1210-3 (≥ 3.7 V at 5 mA), with D1203 on the cable side. The
  sensor's `sync_pulse_in_polarity` is ACTIVE_HIGH.