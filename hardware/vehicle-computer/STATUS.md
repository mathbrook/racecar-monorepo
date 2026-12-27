# Status: vehicle computer (desktop session, 2026-12-27)

Running log; HANDOFF.md has the method and the laptop session's state.

## Step 1: re-flow (tq #571)

| Block | State | Commit |
|---|---|---|
| 03_BSPD | done: 3 pages + block | 9ede74c |
| 05_MCU_Analog | done: 6 pages + block | 1dc0ef5 |
| 06_Safety_Outputs | done: 6 pages + block | e3aa23b |
| 07_CAN | running (run_block.py 07) | |
| 10_Ethernet | planned: work/10, plans/*_10.json (MDI harness per port) | |
| 11_GMSL2 | planned: work/11 (power-port stubs for 1V8/1V2_GMSL) | |
| 00_Top | next: block single ports -> interface harnesses | |

Every block: `nl` partition diffs 0 0 renamed 0, ERC 0 errors, no duplicate nets.

Tools (Windows, local eda-agent HTTP, no WSL): `tools/reflow/reflow.py` (objs, page, links, blk,
nl, erc, titles, number, png, sync), `pack.py` (plan + split + frames for cut groups), `block.py`
(page links and block sheet from plans/block_NN.json), `run_block.py NN SHEET`, `artifact.py`.
Work files per block in `work/NN` (`WORK=` env).

## Step 3: layout prep (#587, #585)

Merged 3437131 (+ adba0b8 wording). tq done blocked: claims held by laptop session 8ff9b0cb;
retry `tq done 587 --sha 3437131`, same for 585.

## Decisions asked of the user (2026-12-27, recommendations)

Outline D; 1 oz outer + stitched pours; 100-ohm pairs on L3; IMD/precharge/AIRs in the
accumulator; wheel speed from inverters + GSS; corner sensors on two DAQ nodes; cooling on a
CAN driver. No answers yet.
