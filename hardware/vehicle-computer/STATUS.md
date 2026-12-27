# Status: vehicle computer (desktop session, 2026-12-27)

Running log; HANDOFF.md has the method and the laptop session's state.

## Step 1: re-flow (tq #571)

| Block | State | Commit |
|---|---|---|
| 03_BSPD | done: 3 pages + block | 9ede74c |
| 05_MCU_Analog | done: 6 pages + block | 1dc0ef5 |
| 06_Safety_Outputs | done: 6 pages + block | e3aa23b |
| 07_CAN | done: 4 pages + block (DAQ_VSUP ports set unspecified: power pins) | 65dffd5 |
| 10_Ethernet | first run failed the netlist check (reflow.py page carried on past batches with no reply); live project restored to 65dffd5, bad pages in scratchpad/bad10. Redo with the new rules | |
| 11_GMSL2 | done: 3 pages + block | see git log |
| 00_Top | next: block single ports -> interface harnesses | |

Every block: `nl` partition diffs 0 0 renamed 0, ERC 0 errors, no duplicate nets.

Tools (Windows, local eda-agent HTTP, no WSL): `tools/reflow/reflow.py` (objs, page, links, blk,
nl, erc, titles, number, png, sync), `pack.py` (plan + split + frames for cut groups), `block.py`
(page links and block sheet from plans/block_NN.json), `run_block.py NN SHEET`, `artifact.py`.
Work files per block in `work/NN` (`WORK=` env).

## Power-net sweep: done 1bad06c (merged 9703316)

sweep.py: 10 power nets became power ports (leaf) and lost their block ports/entries/00_Top wires.
Gotchas: obj_delete cannot remove sheet entries (select + Sch:Clear works); Altium re-splits a wire
after its neighbour goes (re-match by end points).

Cleanup pass also: rail net labels at pins -> power ports at the pins, and drop block.py's
label+wire+power-port rail stubs at the page edge (11, 07).

Order now (user: hurry to the PCB): 11, 10 (stub columns, proven), 00_Top, then one pass moving
harness connectors to their circuits on 03-07 and 10. Step-4 circuit specs being written by a
background agent into docs/step4_circuits.md (no Altium).

## Step 3: layout prep (#587, #585)

Merged 3437131 (+ adba0b8 wording). tq done blocked: claims held by laptop session 8ff9b0cb;
retry `tq done 587 --sha 3437131`, same for 585.

## Decisions asked of the user (2026-12-27, recommendations)

Outline D; 1 oz outer + stitched pours; 100-ohm pairs on L3; IMD/precharge/AIRs in the
accumulator; wheel speed from inverters + GSS; corner sensors on two DAQ nodes; cooling on a
CAN driver. No answers yet.

## Step 4 research (datasheets, 2026-12-27)

- USB2514B (DS00001692C): no AEC part; USB2514BT-I/M2 -40..85 C, SQFN-36 6x6. 3.3 V only (CRFILT,
  PLLFILT 0.1 uF), 24 MHz xtal, RBIAS 12.0k 1%, CFG_SEL[1:0]=00 self-powered default with no
  EEPROM, RESET_N low >= 1 us after supplies, ~45 mA HS.
- FT4232H: FTDI PDFs blocked (403); FT4232HA reportedly AEC grade 2. Re-check before drawing.
- PD sink: TPS25730 (standalone, ADCIN straps for 20 V, S pkg drives external N-FET, no AEC
  found); CYPD3177 (divider-set 20 V, PFET, -40..105 C); STUSB4500 (NVM PDOs, PMOS);
  TPS25763-Q1 is AEC-Q100 but DRP, not sink-only.
- LM74700-Q1: ideal diode, 65 V abs, 80 uA Iq, ext N-FET, reverse off < 0.75 us.
- TC2050-IDC-NL pad geometry: not in Tag-Connect's PDF (keep-out 0.02" around pads).

## Conventions adopted 2026-12-27 (user; refs VCU rev5, ACU, OXOS ES-10074 source in hardware/refs, untracked)

- Every power-carrying net is a power port on each sheet that uses it: never a sheet port, entry or
  harness member (DAQ_VSUP, LV_IN, ACT_IN, FRONT_PWR, VN_PWR, LIDAR_PWR, POC_CAM0/1, BSPD_SENS_5V,
  USB_TELEMETRY_VBUS, VTERM_GMSL, GMSL_CAP_VDD, ...). SDC_* stays as sheet ports (user, 2026-12-27): the shutdown loop is a signal path here.
- Harness connectors sit at the circuit (OXOS), not in a stub column at the page edge. 03-07 get
  reworked after 00_Top; new pages are drawn this way.
- Port cross-references on every sheet port; 00_Top a left-to-right block diagram.
- reflow.py page must stop on any batch with no reply or any unmatched move (10's failure).

## 2026-12-27 05:30, 10 Ethernet
- Altium raised a licence notification popup that blocked the bridge. reflow.call() now closes TThemedNotificationPopup windows by WM_CLOSE and retries; any other dialog still stops.
- 200-item obj_delete batches ran past the bridge's 10 s heartbeat and stalled the script loop. page() batches are now 50, and call() force-restarts a stalled loop once.
- Run 2: magnetics cut at x 22300 split T1003 from its line-side wiring (12 LIDAR nets). Cut moved to x 19100.
- Run 3: the mg stub column at x 9200 (from 6300 down) crossed T1004's wiring and merged 9 nets. mg stubs are now only at x 13100. Check stub columns against the page frames before running.
- `reflow.py restore NN` undoes a failed block run (drops the pages, restores the block sheet from the repo).

## 2026-12-27 06:30, re-flow blocks done; 00_Top
- 10 Ethernet: 9ed7df8. 00_Top harnesses: 1d3d729; entries ordered by partners, shared lanes: 028650d. Every step: netlist 0 0 0, ERC 0 errors.
- 00_Top tooling: topnets.py (grouping), topprep.py (block ports + stub columns), topgen.py (plans), topapply.py (applies; `topapply.py TOP` rebuilds 00_Top only). 04_MCU is "direct" (page harnesses straight to vertical harness ports).
- Open: cosmetic cleanup pass (harness connectors next to circuits on 03-07/10/11 pages, rail labels at pins to power ports, 12_Connectors ORIN_EXT entry text vs harness port, label crowding near the SDC ports on 12_Connectors). 00_Top could become a left-to-right flow if the user wants.
- Next: step-4 circuits once the user answers the decisions.

## Step-4 decisions (user, 2026-12-27)
- Accepted as recommended: #573 NC PhotoMOS termination; #584 LM74800-Q1 at `LV_PROT` + bench jumper J1219 (DNP on car);
  #581 UART5 PC12/PD2 + `ORIN_ATTN` on PC14 (LSE crystal dropped); #574 TUSB4041I-Q1 + FT4232HAQ; #583 as specified
  (0-100 bar sensor, check FSAE brake-light rule before drawing).
- `5V_MCU` gets more headroom: U202 LMR36015-Q1 (1.5 A) -> LM61460-Q1 (6 A), the same 5 V/400 kHz design as `5V_CM5`
  (4.7 uH SRP1265A, 6 x 22 uF). Fifth LM61460 on the BOM; 3V3_DBG can then come off `5V_MCU` with no separate buck.
- Status LEDs everywhere (spec section 9, 6b78ce7). Extras approved (user, all 10): FRAM fault log; keep LSE + RTC backup
  (move ORIN_ATTN off PC14 if the pin budget allows); board temperature sensors; read existing current-sense outputs;
  bench buttons; board ID; test points per rail; enclosure humidity/water sensor (rain test); MCU update over CAN (firmware,
  tq note only); spare-pin header. To be specced as step-4 sections 10-19.
- Power sequencing: stays MCU domain-level + hardware PG chains inside each domain; no PMIC (see reply 2026-12-27).
- Analog inputs move to external SPI ADCs on a dedicated SPI5 (user); APPS1/APPS2 on different chips. Spec section 11.
- Telemetry: Bullet AC on switch P5 with 24 V passive PoE (pins 4,5+ / 7,8-), MCU-switched eFuse; spec section 12.

## Step 4 drawing (2026-12-27)
- 02_1: U202 -> LM61460-Q1, the 5V_CM5 design (43da06b). ERC 0 errors; netlist diff only the U202 section; baseline
  updated to work/after_u202.csv. Drawn with sch_draw_template (old section cleared first, unique ids kept).
  Artifact 1798398336-201f.
- Running (background agents): part-choice verification (ADCs, FRAM, temp/humidity, LED driver, one-shot, LVC125,
  KSZ9477 P6/P7, PoE magnetics, 24 V buck-boost, LSE crystal); library build of the settled step-4 parts (MCP23S17,
  INA229-Q1, AXC4T774, LM2903B, TUSB4041I, FT4232HAQ, 93LC46B, TPS25730, LM74800, USB-C, PhotoMOS, TS3USB221A, LEDs,
  tactile switch). Next: draw #576 expanders, then the rest block by block.
- Pedal ADC: ADS7038-Q1 x2, powered from SENS_5V_A/B (ratiometric in hardware), user-approved.

## 2026-12-27: input protection decisions (user)
- 60 V / -60 V survival on the power inputs; FMEA in docs/fmea_inputs.md.
- Front end: real fuse (~30 A time-lag, >= 63 VDC, first on LV_IN) -> bidirectional TVS (SMBJ60CA class) -> LTC4367HDD#W + back-to-back 100 V N-FETs (OV cut-off ~31 V, UV 8 V; user asked 28 V, agreed 31 V because a charged 8S LiFePO4 is 29.2 V) -> LM74930 breaker (eFuse) -> LV_PROT. eFuse trips before the fuse.
- LTspice XVII batch: `XVIIx64.exe -Run -b file.asc` (plain -b opens the GUI). Sims S1-S10 listed in the FMEA.
- 02_1 VIN_MCU OR-ing now U210/U211 LM74700-Q1 + Q201/Q202 NVMFS6H836NL (drawn, cramped, tidy pending; not committed).
