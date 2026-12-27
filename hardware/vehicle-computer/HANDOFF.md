# Handoff: vehicle computer board (Altium), 2026-12-27 (second session)

For the next session, which runs on the desktop (where Altium is). Read this, then `DESIGN.md`
(binding spec, decisions log, "Schematic sheets" table) and `tq board`.

## State

- Branch `autonomy/step-0-1`, pushed through `913a7b5` plus the 07_CAN commit below.
- Schematic re-flow (tq #571, claimed by session 8ff9b0cb, released at handoff): B-size pages
  (`KSU_Sheet_B.SchDot`), hierarchical, signal harnesses between pages, 10 pt minimum text.
  Every block so far: netlist identical to `tools/reflow/plans/baseline_netlist.csv` (1173 nets,
  3958 pins, same names) and ERC 0 errors.
  - Done: 01 (3 pages), 02 (3), 04 MCU (2, per-interface harnesses), 08 CM5 (4), 09 Orin (5),
    12 Connectors (5). 35 sheets.
  - 07_CAN prep done: the CAN_STB trunk is replaced by net labels at each STB branch (so the
    three transceivers can go on separate pages); netlist identical.
  - Left: 03_BSPD, 05_MCU_Analog, 06_Safety_Outputs, 07_CAN, 10_Ethernet, 11_GMSL2, then
    00_Top (turn every block's single ports into the interface harnesses, e.g. `CM5_LINK`,
    `ORIN_LINK`, `NET_MGMT`, named as on 04_MCU).
- Artifacts: pages https://claude.ai/artifact/Hq2S9ucSpHQc5xXktYXwyw ; board overview
  https://claude.ai/artifact/8H1PVnsPM5qBvtAhK5vAw3 ; placement study
  https://claude.ai/artifact/VtHbmUh3ANty5DdGSXUYzQ (envelope predates the location decision).
- Background agent (this machine, worktree) on #587 layout prep (stackup, impedance, rules,
  net classes, `hardware/vehicle-computer/layout/`) and #585 (packaging.py envelope behind the
  firewall). It pushes its own branch and notes branch + SHA on #587/#585; merge it after a look.

## Plan for the remaining sheets (page layouts already worked out)

Boxes are the old sheets' group boxes `[x1,y1,x2,y2]` (mil). Pack each page's boxes in rows
from (500, 10500), 300 gap; keep clear of the title block (x > 13000, y < 1300).

- 03: `03_1` sensor inputs [2400,12300,8000,19000] + comparators [9600,12500,15300,19000], row 2
  supply [10500,6000,17000,8600]. `03_2` latch [24500,9000,29700,19000] (10000 tall, top 10500)
  + timer [16800,11800,23000,19100]. `03_3` thresholds [1600,2600,9700,8700], row 2 status
  buffers [17800,4900,26500,8700] (start at top 10600).
- 05 (channels repeat every 1950 mil; clean cuts at y 9960 and 11910): `05_1` analog top
  [1200,9960,10400,18400], `05_2` analog bottom [1200,1800,10400,9959], `05_3` spare top
  [11000,9960,20400,18400], `05_4` spare bottom [11000,1800,20400,9959], `05_5` digital top
  [21000,11910,29800,18400], `05_6` digital bottom [21000,7600,29800,11909] + buffers
  [21000,1800,27500,7400].
- 06: `06_1` watchdog [1400,13400,9400,19200] + MCU inputs [19400,12800,24200,19100]; `06_2`
  gating [10200,13000,18600,19200] + low sides [25000,15000,30400,19200]; `06_3`..`06_6` one
  high side each: U606 [2200,6600,13800,12600], U607 [15400,6600,29600,12600], U608
  [700,400,13700,6400], U609 [13900,400,27300,6400].
- 07 (cuts now clean at about 8100 and 13100; check with `cuts.py`): `07_1` ACC strip, `07_2`
  INV strip, `07_3` FRONT strip + DAQ_VSUP LDO [17000,6200,25700,9700], `07_4` TCAN4550
  [17000,10000,31000,18600]. CAN_STB: port on the FRONT page already; add a CAN_STB port on the
  ACC and INV pages and join all three on the block sheet.
- 10: `10_1` KSZ9477 [1400,1400,10200,8000] + SPI shift [21000,2700,26600,8000], row 2 reset
  [26400,16200,30400,18600]; `10_2` clock/straps [10800,3400,20400,8000] + ESD
  [27200,3200,29400,8850], row 2 LIDAR power [1400,8700,9400,12800]; `10_3` 1V2
  [1600,13500,12600,18600], row 2 2V5 [13500,15000,25700,18600]; `10_4` magnetics in two strips
  (vertical cut near x 22350, check with `cuts.py ... x`).
- 11: `11_1` deserializer [10600,8600,21700,17200]; `11_2` decoupling [7400,2900,20600,6400],
  row 2 PoC switches [1600,11400,9800,17200]; `11_3` 1V2 buck [22500,12300,30300,17200] + 1V8
  LDO [22500,8400,27600,12000].

## Method (tools in `tools/reflow/`; edit `env.sh` for the machine; `bin/eda.sh` reads the
eda-agent bearer token from `~/.claude.json`; the scripts use `nix shell` for jq/python/gawk,
change that if the desktop has them natively)

1. Fetch the sheet's objects (`obj_query` with items for eSchComponent, eWire, eNetLabel,
   ePort, ePowerObject, eNoERC, eLabel, eRectangle, eJunction, eTextFrame; see the 09 query
   shape in `split.py`'s type order).
2. `cuts.py SHEET y|x x1 y1 x2 y2` finds clean cut lines (no wire or IC body crosses them).
3. Write `plan.json` (boxes with offsets `d` and a page key) and `scopes.json`; run
   `bin/split.py objs.json plan.json scopes.json ops.json`. It prints the page-crossing names and
   the ports per page. List smaller boxes FIRST where old boxes overlap.
4. `bin/dopage.sh WORKDIR PAGEKEY NEWNAME SOURCESHEET` per page (copies, B template,
   delete/move, re-places wires).
5. Page-crossing nets: a label + stub + port per page (`xpage_09.py`), harnesses where there
   are several (`ORIN_BB` style). Label-only rails need their global power port on the new page.
6. Old sheet becomes the block sheet: `blk.sh SHEET blk.json objs.json` with a blockgen
   (`blockgen2.py`, `blockgen_09.py`, `blockgen_12.py`). One join lane (x) per net.
7. Titles (`proj_set_document_parameter` Title), `number.sh` (SheetNumber/SheetTotal), save
   every sheet, `bin/nl.sh NAME` (must print `partition diffs: 0 0 renamed: 0`), ERC
   (`proj_run_erc`): 0 errors. `nl.sh` compares by net name, so two nets with one name pass it;
   ERC's "Duplicate nets" is the guard.
8. `altium/sync.sh mathewos@100.103.248.89` (from Linux; on the desktop, commit from the
   working copy), restore `KSU_Sheet.SchDot` / `KSU_Sheet_D.SchDot` (Altium re-saves them),
   update DESIGN.md's sheet table, commit, push, add the PNGs to the pages artifact.

Gotchas: harness entries always on the left; wire vertices not writable (delete and re-place);
`app_save_all` is banned (save per document); power objects/orientation codes 0-3; label and
port of one name do not connect in this project; zsh does not word-split (`set -- $a`): run
loops in bash; `png.sh` saves the sheet it exports.

## Decisions made this session (in DESIGN.md's log or on tq)

- Harness types named by interface (MCU block); until 00_Top is re-flowed each block breaks
  harnesses out to single ports.
- Orin <-> MCU on-board link: UART + attention GPIO + spare (#581, required, after #576).
  Command frames move to on-board links, DAQ CAN stays on all three (#582, coordinator owns the
  protocol/firmware/software side).
- Board location: behind the firewall by the main hoop, own GLV enclosure (#585).
- USB-C PD bench input on the debug USB-C with the hub (#584); SWD over the FT4232H (#574 note).
- Brake light: board high-side, hardware pressure comparator OR MCU command (#583).
- System facts (GLVMS, TSMS, e-stops, TSMP, TSAL, BMS over CAN): tq #554 note #688.
- Fixed: `GSS_PWR` never reached J1209-6 (95988d1).

## Open questions for the user (with recommendations)

1. IMD, precharge and AIRs in the accumulator with the ACU, over ACC CAN: yes.
2. Wheel speed from the inverters over INV CAN plus the GSS, no wheel sensors: yes.
3. Corner sensors on two DAQ nodes (front node + one rear): yes.
4. Cooling pumps/fans on a small CAN-commanded driver in the rear box: yes.
5. Board outline (placement study C 250x220 or D 240x200 two-sided): after #585's envelope.
