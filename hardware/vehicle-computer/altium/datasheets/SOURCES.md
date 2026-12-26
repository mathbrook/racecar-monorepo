# Datasheets used for the vehicle computer's Altium libraries

The PDFs live next to this file on the desktop working copy and stay out of Git
(`.gitignore`); download them again from these URLs. Fetched 2026-12-25 (tq #507, #510) and 2026-12-26 (tq #514, the BSPD; tq #515, CAN; tq #516, MCU analog and safety outputs). The 40 MHz ABM8 crystal (Y701) is from the Abracon_ABM8.pdf above.

| File | Part / topic | Document, revision | URL |
|---|---|---|---|
| DS13313_STM32H723.pdf | STM32H723ZGT6 (MCU), pin table (Table 7, p. 57-71), alternate functions (Table 8, p. 72-), LQFP144 package (section 7.4, p. 222-225) | ST DS13313 Rev 5, May 2025 | https://www.st.com/resource/en/datasheet/stm32h723zg.pdf |
| AN5419_STM32H72x_hardware.pdf | STM32H72x/73x hardware getting started: supply decoupling, VCAP, VREF+, NRST, BOOT0 (the H72x/H73x hardware AN; AN5293 doesn't cover this line) | ST AN5419 Rev 3, January 2026 | https://www.st.com/resource/en/application_note/an5419-getting-started-with-stm32h723733-stm32h725735-and-stm32h730-hardware-development-stmicroelectronics.pdf |
| AN2867_oscillator_design.pdf | HSE crystal selection: gm margin, load capacitors, stray capacitance | ST AN2867 Rev 25 | https://www.st.com/resource/en/application_note/an2867-guidelines-for-oscillator-design-on-stm8afals-and-stm32-mcusmpus-stmicroelectronics.pdf |
| Abracon_ABM8.pdf | 25 MHz HSE crystal, 3.2 x 2.5 mm ceramic SMD (ABM8 family, ordering code built from the datasheet's options) | Abracon ABM8, revised 07-29-20 | https://abracon.com/Resonators/abm8.pdf |
| ASM330LHHX.pdf | the board IMU, 6-axis, automotive grade (AEC-Q100), LGA-14 2.5 x 3 mm | ST DS13197 Rev 9, November 2023 | https://www.st.com/resource/en/datasheet/asm330lhhx.pdf |
| Samtec_FTSH_SMT.pdf | SWD connector: 10-pin 1.27 mm Cortex debug header, FTSH-105-01-F-DV-K (ordering options, ratings) | Samtec FTSH SMT catalog page | https://suddendocs.samtec.com/catalog_english/ftsh_smt.pdf |
| Samtec_FTSH_DV_footprint.pdf | the FTSH-1XX-XX-XXX-DV-XXX recommended PCB layout (land pattern, Fig 1) | Samtec drawing, Revision H | https://suddendocs.samtec.com/prints/ftsh-1xx-xx-xxx-dv-xxx-footprint.pdf |
| Murata_GRM155R71C104KA88.pdf | 0402 chip outline (CAPC1005X55N; 0402 resistors share it), 100 nF X7R 16 V | Murata GRM155R71C104KA88-01A | https://search.murata.co.jp/Ceramy/image/img/A01X/G101/ENG/GRM155R71C104KA88-01A.pdf |
| Murata_GRM188R61A475KE15.pdf | 0603 chip outline (CAPC1608X90N; 0603 ferrite beads share it), 4.7 uF X5R 10 V | Murata GRM188R61A475KE15-01 | https://search.murata.co.jp/Ceramy/image/img/A01X/G101/ENG/GRM188R61A475KE15-01.pdf |
| Samtec_TSW_TH.pdf | BOOT0 jumper J5: 1x2 2.54 mm header, 0.64 mm square post, recommended hole 1.02 mm | Samtec TSW catalog page | https://suddendocs.samtec.com/catalog_english/tsw_th.pdf |
| LM74930-Q1.pdf | LV input: ideal diode, surge stopper, circuit breaker, OV/UV (U101); RGE0024H land pattern p. 40 | TI SNOSDF6, October 2023 | https://www.ti.com/lit/ds/symlink/lm74930-q1.pdf |
| LMR36015-Q1.pdf | 60 V 1.5 A buck, 5V_MCU and 3V3_NET (U202, U206); RNX0012A land pattern p. 48; component table p. 21 | TI SNVSAY8D, May 2020 | https://www.ti.com/lit/ds/symlink/lmr36015-q1.pdf |
| TLV767-Q1.pdf | 1 A LDO, 3V3_MCU (U203); DRB0008J land pattern p. 32 | TI SBVS381A, December 2020 | https://www.ti.com/lit/ds/symlink/tlv767-q1.pdf |
| TPS7B4253-Q1.pdf | 40 V tracking LDO, SENS_5V_A/B (U204, U205); DDA0008J land pattern p. 25 | TI SLVSCP3D, November 2025 | https://www.ti.com/lit/ds/symlink/tps7b4253-q1.pdf |
| TPS7B81-Q1.pdf | 40 V 150 mA LDO, 5V_BSPD (U201, TPS7B8150-Q1); DGN0008G land pattern p. 28 | TI SBVS370F, September 2025 | https://www.ti.com/lit/ds/symlink/tps7b81-q1.pdf |
| TPS1H200A-Q1.pdf | 40 V smart high-side switch, FRONT_PWR and VN_PWR (U102, U103); DGN0008K land pattern p. 28 | TI SLVSEE0E, May 2026 | https://www.ti.com/lit/ds/symlink/tps1h200a-q1.pdf |
| TPS1663.pdf | 60 V 6 A eFuse considered for LIDAR_PWR (not used yet: its symbol is held by the pin-table check) | TI SLVSET9G, April 2026 | https://www.ti.com/lit/ds/symlink/tps1663.pdf |
| LM61460-Q1.pdf | 36 V 6 A buck, 5V_CM5 (U207); RJR0014A land pattern p. 56; component table p. 31 | TI SNVSB70F, June 2021 | https://www.ti.com/lit/ds/symlink/lm61460-q1.pdf |
| LM5176-Q1.pdf | 55 V 4-switch buck-boost controller for VIN_ORIN (footprint built, PWP0028V p. 39; symbol held by the pin-table check) | TI SNVSB46B, August 2021 | https://www.ti.com/lit/ds/symlink/lm5176-q1.pdf |
| NVMFS6H836NL.pdf | 80 V N-MOSFET, AEC-Q101, DFN5 5x6 (Q101, Q102; LM5176 power stage); soldering footprint p. 6 | onsemi NVMFS6H836NL/D Rev. 1, May 2022 (case 488AA issue N) | https://www.onsemi.com/download/data-sheet/pdf/nvmfs6h836nl-d.pdf |
| Bourns_SMBJ.pdf | TVS SMBJ40A, SMBJ28A (input, back to back), SMBJ36A (ACT_IN); recommended footprint p. 3 | Bourns SMBJ, REV. 09/20 | https://www.bourns.com/docs/Product-Datasheets/smbj.pdf |
| MBRS3100.pdf | NRVBS3100T3G Schottky 100 V 3 A, AEC-Q101 (D104, D201, D202); SMC footprint p. 4 | onsemi MBRS3100T3/D Rev. 8, July 2023 | https://www.onsemi.com/download/data-sheet/pdf/mbrs3100t3-d.pdf |
| Bourns_SRP6060FA.pdf | inductors 15 uH (L201), 10 uH (L202), AEC-Q200; recommended layout p. 1 | Bourns SRP6060FA, REV. 06/24 | https://www.bourns.com/docs/Product-Datasheets/SRP6060FA.pdf |
| Bourns_SRP1265A.pdf | inductor 4.7 uH (L203), AEC-Q200; recommended layout p. 1 | Bourns SRP1265A, REV. 06/24 | https://www.bourns.com/docs/Product-Datasheets/SRP1265A.pdf |
| Vishay_WSL.pdf | WSL2512 1 mOhm current sense (R101); solder pads p. 2 | Vishay document 30100, revision 20-Nov-2026 | https://www.vishay.com/docs/30100/wsl.pdf |
| Keystone_TP.pdf | test points, Cat. No. 5019 (TP1xx, TP2xx); pad layout | Keystone catalog p. 55 | https://www.keyelco.com/userAssets/file/M65p55.pdf |
| Murata_GRM21BR71H105KA12.pdf | 0805 chip outline and reflow land (CAPC2012_MURATA), p. 26 | Murata GRM21BR71H105KA12-01 | https://search.murata.co.jp/Ceramy/image/img/A01X/G101/ENG/GRM21BR71H105KA12-01.pdf |
| Murata_GRM31CR71C106KAC7.pdf | 1206 10 uF 16 V X7R; 1206 land (CAPC3216_MURATA), p. 27 | Murata GRM31CR71C106KAC7-01A | https://search.murata.co.jp/Ceramy/image/img/A01X/G101/ENG/GRM31CR71C106KAC7-01A.pdf |
| Murata_GRM32ER71H475KA88.pdf | 1210 4.7 uF 50 V X7R; 1210 land (CAPC3225_MURATA), p. 27 | Murata GRM32ER71H475KA88-01A | https://search.murata.co.jp/Ceramy/image/img/A01X/G101/ENG/GRM32ER71H475KA88-01A.pdf |
| Murata_GRM32ER71A226KE20.pdf | 1210 22 uF 10 V X7R, buck output caps | Murata GRM32ER71A226KE20-01A | https://search.murata.co.jp/Ceramy/image/img/A01X/G101/ENG/GRM32ER71A226KE20-01A.pdf |
| LM2901B-Q1.pdf | LM2901B-Q1 quad comparator (U301, U302): pin table (Table 4-1, p. 4), B-version characteristics (5.7: Vos, Ib, input range to VCC - 2 V), D0014A SOIC-14 land pattern p. 34 (also used for the SN74HCS74-Q1) | TI SLCS142H, May 2025 | https://www.ti.com/lit/ds/symlink/lm2901b-q1.pdf |
| SN74HCS74-Q1.pdf | dual D flip-flop with Schmitt inputs, the BSPD latch (U303): pin table p. 3, function table (Table 8-1), VT+/VT- | TI SCES894E, December 2021 | https://www.ti.com/lit/ds/symlink/sn74hcs74-q1.pdf |
| SN74LVC2G17-Q1.pdf | dual Schmitt buffer, Ioff, 5.5 V-tolerant inputs: the BSPD state lines (U304, U305); pin table p. 3; DCK0006A land pattern p. 24 | TI SCES618C, November 2026 | https://www.ti.com/lit/ds/symlink/sn74lvc2g17-q1.pdf |
| BAT54H.pdf | NSVBAT54HT1G Schottky 30 V 200 mA, AEC-Q101 (D301-D304); SOD-323 recommended footprint p. 4 (pin 1 cathode) | onsemi BAT54HT1/D (case 477 issue L) | https://www.onsemi.com/download/data-sheet/pdf/bat54ht1-d.pdf |
| NTR4101P.pdf | NTRV4101PT1G P-MOSFET -20 V, AEC-Q101, the BSPD relay driver (Q301); SOT-23 case 318 recommended footprint p. 6 | onsemi NTR4101P/D Rev. 13, January 2026 | https://www.onsemi.com/download/data-sheet/pdf/ntr4101p-d.pdf |
| Omron_G5Q.pdf | G5Q-1A4 DC5 sealed SPST-NO relay, the BSPD's SDC contact (K301): coil 40 mA, contacts 5 A 30 VDC, release 5 ms; PCB mounting holes p. 4 | Omron G5Q catalogue (en-g5q) | https://omronfs.omron.com/en_US/ecb/products/pdf/en-g5q.pdf |
| LEM_DHAB_S133.pdf | the BSPD's TS current sensor (off the board, IF-15): channel 1 ±75 A, 26.7 mV/A ratiometric, clamps 0.2-0.3 V / 4.7-4.8 V, error table p. 5 | LEM DHAB S/133 Version 4, 25 June 2026 | https://www.lem.com/sites/default/files/products_datasheets/dhab_s133_v4.pdf |
| SN74LVC125A-Q1.pdf | considered for the BSPD state lines, not used: its datasheet gives no Ioff (the LVC3G34/1G34-Q1 of round 2 were dropped too: 10 ns/V input-edge limit) | TI SCAS762E, December 2024 | https://www.ti.com/lit/ds/symlink/sn74lvc125a-q1.pdf |
| TCAN1044A-Q1.pdf | CAN FD transceiver TCAN1044AV-Q1 (U701-U703, 07_CAN): pin table p. 3, D0008A SOIC-8 land pattern p. 36 | TI SLLSFJ3D, October 2024 | https://www.ti.com/lit/ds/symlink/tcan1044a-q1.pdf |
| TCAN4550-Q1.pdf | SPI CAN FD controller with transceiver (U704, the DAQ bus): pin table p. 4, supplies and pins 8.3, crystal 9.1.1, layout 11 | TI SLLSEZ5D, June 2022 | https://www.ti.com/lit/ds/symlink/tcan4550-q1.pdf |
| TI_RGY0020A_4225320.pdf | VQFN-20 3.5 x 4.5 RGY0020A drawing and land pattern (p. 3) for the TCAN4550-Q1 (its datasheet lists VQFN RGY without the drawing; RGY0020D has the same land pattern) | TI 4225320/A, 09/2019 | https://e2e.ti.com/cfs-file/__key/communityserver-discussions-components-files/138/4225320.pdf |
| TCAN455x_clock_SLLA549.pdf | TCAN455x crystal design: load capacitance, drive level, damping resistor (R709) | TI SLLA549, July 2021 | https://www.ti.com/lit/pdf/slla549 |
| ESD2CANFD36-Q1.pdf | CAN FD ESD diode, 36 V, 2.6 pF (D701-D704): pin table p. 3, DBZ0003A SOT-23 land pattern p. 18 | TI SLVSH16B, June 2025 | https://www.ti.com/lit/ds/symlink/esd2canfd36-q1.pdf |
| Coilcraft_1210CAN.pdf | CAN/CAN FD common mode choke 1210CAN-513 (L701, L702): ratings and recommended land pattern p. 1 | Coilcraft Document 1524-1, revised 03/22/24 | https://www.coilcraft.com/getmedia/eb20d553-4081-4a6e-98fb-8c044d2292b2/1210can.pdf |
| CTS_219.pdf | 2-position SMD DIP switch 219-2MST, the bus terminators' switches (SW701-SW704): ratings p. 2, gull wing pad layout p. 4 | CTS Series 219, Rev. D, 2025-11-20 | https://www.ctscorp.com/wp-content/uploads/219.pdf |
| TPS4H160-Q1.pdf | TPS4H160B-Q1 quad 160 mΩ smart high-side switch, current sense (U606-U609, 06_Safety_Outputs): pin table p. 4-5 (Table 5-1, version B column), current limit and sense (6.5), fault table (Table 7-2), PWP0028V land pattern p. 39 | TI SLVSCV8E, June 2025 | https://www.ti.com/lit/ds/symlink/tps4h160-q1.pdf |
| TPS3430-Q1.pdf | TPS3430-Q1 standalone window watchdog, the P-6 watchdog (U601): pin table p. 3, window and tRST settings (6.6), DRC0010R/U land pattern p. 37/40 | TI SBVS367A, September 2021 | https://www.ti.com/lit/ds/symlink/tps3430-q1.pdf |
| SN74AHCT08Q-Q1.pdf | quad AND, TTL inputs on 5 V, the safety-enable gates and low-side buffers (U603-U605): pin table p. 3; D (SOIC-14) uses the D0014A land pattern from LM2901B-Q1.pdf p. 34 | TI SGDS021D, February 2024 | https://www.ti.com/lit/ds/symlink/sn74ahct08q-q1.pdf |
| BAT54SL.pdf | SBAT54SLT1G dual series Schottky, AEC-Q101, the ADC and digital-input clamps (D5xx, D6xx): pins p. 1, VF and IR p. 2, IR vs temperature (Fig. 3); SOT-23 case 318 land pattern from NTR4101P.pdf p. 6 | onsemi BAT54SLT1/D Rev. 18, May 2021 | https://www.onsemi.com/download/data-sheet/pdf/bat54slt1-d.pdf |
| NCV8406.pdf | NCV8406B self-protected low-side MOSFET, AEC-Q101 (Q601, Q602): ratings and thermal p. 2, current limit p. 3, DPAK case 369C recommended footprint p. 13 | onsemi NCV8406/D Rev. 11, September 2024 | https://www.onsemi.com/download/data-sheet/pdf/ncv8406-d.pdf |

Not fetched: Microchip's MCP2518FD datasheet (HTTP 403 to scripts, here and from the desktop, 2026-12-26), so the DAQ controller is the TCAN4550-Q1; TDK's ACT45B choke datasheet (403 too), so the chokes are Coilcraft's.
Not fetched: the LTC3350 (hold-up controller class named in DESIGN.md, Q13). analog.com timed out from
here and from the desktop (2026-12-25); the hold-up block waits for its datasheet.
