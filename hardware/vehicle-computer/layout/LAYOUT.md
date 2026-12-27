# Vehicle computer: layout rules (tq #587)

Prepared without Altium, for a later script to apply in the PCB (`rules.json`). Sources:
`../DESIGN.md` (Layout setup, Power budget, Connectors' current margins, the CM5/Orin/network/
camera sections, Partitioning rules), the netlist `netlist.csv` (Altium export, 2026-12-27),
JLCPCB's published capabilities. Board location: behind the firewall by the main hoop in its
own GLV enclosure (user, 2026-12-27; envelope in tq #585 / `analysis/kmslap/chassis/packaging.py`).

Files here:

| File | What |
|---|---|
| `impedance.py` | 2D quasi-static finite-difference field solver for the stack below; writes `impedance.json` |
| `nets.py` | net classes, diff pairs, IPC-2152 widths, rooms from `netlist.csv`; writes `rules.json`, prints `nets_report.md` |
| `nets_report.md` | `nets.py`'s output (the full class / pair / room tables) |
| `rules.json` | the rules, machine-readable |

Re-run: `python3 impedance.py && python3 nets.py > nets_report.md` (numpy, scipy).

## Fab and stack-up

**JLCPCB, JLC06161H-1080**, 6 layers, 1.6 mm, FR-4, ENIG (HASL is not offered on 6+ layers),
from https://jlcpcb.com/impedance (read 2026-12-27). PCBWay is the fallback; its normal
6-layer process is coarser (5/6 mil outer, https://www.pcbway.com/capabilities.html), so the
0.09-0.10 mm diff-pair traces below would need its advanced tier.

| Layer | Copper | Dielectric below | Use | Why |
|---|---|---|---|---|
| L1 Top | 1 oz (35 um) | prepreg 1080, 0.0764 mm, Er 3.91 | parts; high-speed (microstrip over L2), short power pours | thin prepreg: narrow 85-100 ohm pairs that fit the DF40 (0.4 mm) and SO-DIMM (0.5 mm) escapes |
| L2 | 0.5 oz (15.2 um) | core 0.55 mm, Er 4.6 | **GND**, solid | L1's reference |
| L3 | 0.5 oz | prepreg 7628, 0.2028 mm, Er 4.4 | high-speed stripline, other signals | references L4 at 0.20 mm (and L2 at 0.55 mm) |
| L4 | 0.5 oz | core 0.55 mm, Er 4.6 | **GND**, solid | L3's near reference; the KSZ9477S's thermal spreading (11.3 C/W on 6 layers, DESIGN Q20) |
| L5 | 0.5 oz | prepreg 1080, 0.0764 mm, Er 3.91 | power planes / pours (`LV_PROT`, `VIN_ORIN`, `HOLDUP_CM5`, `5V_CM5`, `3V3_*`) | split power; L6 and L5 tightly coupled for decoupling |
| L6 Bottom | 1 oz | | low-speed signals, power pours, second-side parts | **no high-speed on L6** (its reference is the split L5) |

Why not SIG/GND/SIG/PWR/GND/SIG: in every JLCPCB 6-layer stack L3 sits 0.2 mm from L4 and
0.55 mm from L2, so L4 must be GND for L3 to carry high-speed lines. Why not 2 oz outer: the
impedance stacks are 1 oz outer and 2 oz raises the minimum track to 0.15 mm, which kills the
pairs; DESIGN's "2 oz pour" for Q101/Q102 becomes 1 oz pours on L1 + L6 + L5 stitched with
thermal vias (**decision for the user**, see below).

## Controlled impedance

Tool: `impedance.py`, a 2D quasi-static finite-difference Laplace solver (the method of atlc
and the fabs' field solvers): capacitance per length from the field energy with and without
dielectric, Z0 = 1/(c sqrt(C C_air)), pairs in odd mode, Zdiff = 2 Zodd. Assumptions:
rectangular traces (no etch trapezoid), finished copper as JLCPCB lists, solder mask on L1
(20 um on laminate, 15 um on copper, Er 3.8), Dk as JLCPCB lists with no dispersion or loss,
ideal planes. Checks: grid halving moves Z by 0.8 % (L1) and 0.3 % (L3); a 3 mm-wide L3 trace
gives 10 % over the parallel-plate capacitance (edge fringing); a hand Hammerstad-Jensen check
of 0.13 mm on L1 with no mask and zero thickness gives 57 ohm against the solver's 51 ohm with
35 um copper and mask, the expected direction and size. **Confirm every width in JLCPCB's
impedance calculator when ordering** (tolerance +-10 %); widths are on a 5 um grid.

The table is `impedance.json` (copy below as of the commit; re-run to refresh):

| Class | Target | L1 width / gap mm | L3 width / gap mm | Er_eff L1 / L3 |
|---|---|---|---|---|
| PCIe (CM5 Gen 2 x1, Orin Gen 4 x4, REFCLK) | 85 ohm diff | 0.130 / 0.150 | 0.185 / 0.150 | 2.92 / 4.48 |
| USB 2.0 | 90 ohm diff | 0.115 / 0.150 | 0.160 / 0.150 | 2.90 / 4.49 |
| Ethernet MDI + KSZ9477 pairs, MIPI CSI-2 | 100 ohm diff | 0.090 / 0.150 | 0.140 / 0.200 | 2.87 / 4.49 |
| GMSL2 coax trace | 50 ohm SE | 0.125 | 0.230 | 3.17 / 4.47 |

The 100 ohm L1 width (0.09 mm) is at JLCPCB's
0.09 mm minimum: prefer L3 for MDI/CSI-2 runs, or widen the L1 gap to 0.20 mm and re-solve.

GMSL2: 50 ohm on L1 from the FAKRA (J1214) through L1201/L1204 (on the trace, no stub) and
C1118/C1120 to the MAX9296A; void L2 under the FAKRA lands and the 0805/1210 pads and keep L3
clear there, so they reference L4 (pad widths otherwise drop the impedance).

## Fab rules (JLCPCB, https://jlcpcb.com/capabilities/pcb-capabilities)

| Rule | JLCPCB minimum | Board rule |
|---|---|---|
| Track / space, 1 oz outer | 0.09 / 0.09 mm | 0.10 / 0.10 mm (impedance widths as above) |
| Via drill / pad | 0.15 / 0.25 mm | 0.20 / 0.40 mm; 0.15 / 0.30 mm only in the DF40 and SO-DIMM fan-outs |
| PTH annular ring | 0.15 mm (0.20 recommended) | 0.20 mm |
| Via-in-pad | epoxy or copper-paste filled and capped, default on 6+ layers, 0.15-0.55 mm | allowed (switch EP, QFNs, the LM5176's FETs) |
| Solder-mask dam | 0.10 mm (green, 1 oz), 0.13 mm (black/white) | 0.10 mm: green mask. KSZ9477S TQFP-128 0.4 mm pitch with 0.25 mm lands leaves 0.15 mm, over 0.10: OK in green; in black use Microchip's 0.20 mm lands |
| Via hole to hole | 0.20 mm (pad holes 0.45 mm) | 0.25 mm |
| Via hole to track | 0.20 mm (inner hole to copper 0.20, PTH to track 0.28) | 0.20 mm |
| Copper to routed edge | 0.20 mm | 0.30 mm; holes 0.50 mm |
| NPTH min | 0.50 mm | |
| Silkscreen | 0.15 mm line, 1.0 mm text | same |
| Impedance tolerance | +-10 % | |

## High voltage

None: GLV only (9-32 V, clamped 34.2 V); no TS on any connector (EV.7.5.3). No creepage
rules beyond IPC-2221 B2 for < 50 V (0.1 mm), covered by the 0.10 mm default. `CHASSIS` (the
M12 shells and the Bob Smith 2 kV caps) keeps 2 mm to GND.

## Current widths (IPC-2152)

IPC-2152 Figure 5-2 (generic chart, still air, no planes: conservative for this board),
fitted by A[mil2] = (117.555 dT^-0.913 + 1.15) I^(0.84 dT^-0.108 + 1.159)
(https://smps.us/pcb-calculator.html, within 3 % of the chart). Currents from DESIGN.md's
current-margins table, The LV input and Rails. Width = max(design current at dT 20 C (85 C
ambient + 20 = 105 C copper), a current limit a driver can sit in at dT 30 C); full table and
the member nets in `nets_report.md`:

| Class | Design / limit A | 1 oz outer | L1+L6+L5 stitched |
|---|---|---|---|
| `LV_IN`, `LV_A`, `LV_C`, `LV_PROT` | 17.6 / trip | 25.7 mm | 10.6 mm (pour) |
| U902 stage: `LV_ORIN`, `VIN_ORIN`, `ORIN_SW1/2`, `ORIN_BB_ISEN` | 10 / trip | 9.5 mm | 3.9 mm (pour) |
| `ACT_IN`, `ACT_PWR` | 3.1 / 8.6 | 5.0 mm | 2.1 mm |
| `LOWSIDE_x_EXT` | 1.5 / 9.5 | 6.0 mm | 2.5 mm |
| `SDC_BSPD_IN/OUT` | 5 / trip | 2.8 mm | 1.2 mm |
| `LIDAR_PWR` | 2.95 / trip | 1.1 mm | |
| HS outputs (EBS valves, `STEER_EN_EXT`, ASSI) | 1.5 / 2.85 | 0.74 mm | |
| CM5 path, `3V3_ORIN` | 3.4 / 4.1 | 1.41 mm | |
| 1-1.5 A rails and U608 loads | 1.5 / 1.73 | 0.60 mm | |
| <= 0.6 A rails and outputs | 0.6 | 0.25 mm | |

The input path and the Orin stage are short: pour them on L1 and L6 (and L5 under them) with
via arrays between, as wide as the connector-to-U101-to-distribution path allows.

## Net classes and differential pairs

From `nets.py` (regexes in `rules.json`): PCIE_CM5 (3 pairs), PCIE_ORIN (13 pairs: TX both
sides of the 220 nF caps, RX, REFCLK), USB2 (3), ETH_MDI (16: `ETH_*_TRDn`), ETH_SW (16:
`SW_Pn_[A-D]`), CSI2 (10: 6 data lanes... 8 data + 2 clocks), GMSL_COAX (6 SE nets): **61
differential pairs**, 1173 nets, 191 in a high-speed or current class. Pair list and
members: `nets_report.md`.

## Rooms

By designator (hundreds = schematic sheet; parts on 01/02 go to the domain whose nets they
touch); full lists in `nets_report.md` and `rules.json`:

| Room | Parts | Main parts |
|---|---|---|
| POWER_IN | 72 | U101-U105, Q101-Q102, D101-D104, L101 (by J1201) |
| MCU | 357 | U1, U2, U202-U205, U501-U503, U601-U609, U701-U705, Y1, Y701, J4, J5 |
| BSPD | 80 | U201, U301-U306, K301, F101, D105-D106, Q301: an island, by J1202 (P-13) |
| CM5 | 156 | U801-U807, J801, U106, U207-U208, Q103, Q801-Q805, C854/C855 |
| ORIN | 112 | U901-U905, J902, U107, Q104, Q901-Q906, L901 |
| NETWORK | 169 | U1001-U1007, T1001-T1004, U206, U209, Q1001, Y1001 |
| GMSL2 | 66 | U1101-U1105, Y1101 |
| CONNECTORS | 63 | J1201-J1217 (edges), U1201-U1205, PoC filters L1201-L1206 by J1214 |

## Length matching

| Interface | Intra-pair | Between pairs | Source |
|---|---|---|---|
| PCIe (Gen 2 x1, Gen 4 x4, REFCLK) | <= 0.127 mm (5 mil) | none needed per lane (lane deskew); keep TX lanes within 1.5 ns and RX within 6 ns total | TI SPRAAR7J Tables A-5, A-6. Confirm against NVIDIA DG-10931 ch. 7 (user's copy) |
| USB 2.0 | <= 1.27 mm (50 mil); <= 4 vias, no stubs | n/a | SPRAAR7J Table A-1 |
| MIPI CSI-2 | mode conversion (UI/50: 8 ps at 2.5 Gb/s, ~1.1 mm on L3) | lane to clock <= 40 ps (0.1 UI): <= 2.5 mm on the board | SPRAAR7J Table A-7 notes 1, 3 (MIPI D-PHY) |
| Ethernet MDI, KSZ9477 pairs | <= 1.27 mm (50 mil) | none: 1000BASE-T tolerates 50 ns pair skew in the link | IEEE 802.3 clause 40 |
| GMSL2 coax | SE | short as possible, no stubs | ADI GMSL2 channel spec (DESIGN 11_GMSL2) |

## Decisions for the user

1. Q101/Q102 "2 oz pour" (DESIGN, The LV input): keep 1 oz outer (the impedance stacks need
   it) and stitch L1 + L6 + L5 pours with thermal vias. Recommend: yes.
2. 100 ohm pairs on L1 come out at JLCPCB's 0.09 mm minimum: route MDI/CSI-2 on L3 or widen
   the L1 gap. Recommend: L3, with L1 only for escapes.
