#!/usr/bin/env python3
"""Net classes, differential pairs, current widths and rooms for the vehicle
computer's layout, from the schematic netlist; writes rules.json.

Inputs (next to this file):
  netlist.csv     component,pin,pin_name,net (exported from the Altium project)
  impedance.json  impedance.py's widths and gaps for the JLC06161H-1080 stack
Output:
  rules.json      for a later script that applies the rules in Altium
  stdout          the Markdown tables pasted into LAYOUT.md

Usage: python3 nets.py [netlist.csv]
"""
import csv
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).parent

# ---- fab rules: JLCPCB 6-layer FR-4 (https://jlcpcb.com/capabilities/pcb-capabilities,
# read 2026-12-27). Board rules sit one step above the fab's minimum. mm.
FAB = {
    "fab": "JLCPCB",
    "stackup": "JLC06161H-1080",
    "source": "https://jlcpcb.com/capabilities/pcb-capabilities",
    "fab_min": {"track": 0.09, "space": 0.09, "via_drill": 0.15, "via_pad": 0.25,
                "pth_annular_ring": 0.15, "mask_dam_green": 0.10, "mask_dam_black_white": 0.13,
                "via_hole_to_hole": 0.20, "pad_hole_to_hole": 0.45, "copper_to_edge": 0.20,
                "via_hole_to_track": 0.20, "pth_to_track": 0.28, "smd_pad_to_pad": 0.15,
                "npth_min": 0.50, "bga_pad_min": 0.20},
    "board": {"track": 0.10, "space": 0.10, "via_drill": 0.20, "via_pad": 0.40,
              "via_drill_dense": 0.15, "via_pad_dense": 0.30,
              "hole_to_hole": 0.25, "copper_to_edge": 0.30, "hole_to_edge": 0.50,
              "mask_expansion": 0.05, "mask_dam": 0.10, "silk_width": 0.15, "silk_height": 1.0,
              "via_in_pad": "epoxy- or copper-filled and capped (JLCPCB default on 6+ layers)"},
}

# ---- copper and IPC-2152 ------------------------------------------------------------
CU_MM = {"outer_1oz": 0.035, "inner_0.5oz": 0.0152}


def ipc2152_area_mil2(i_amp: float, dt_c: float) -> float:
    """IPC-2152 Figure 5-2 (generic chart: 0.070 in polyimide, 3 oz, still air), the
    least-squares fit published at https://smps.us/pcb-calculator.html:
    A = (117.555 dT^-0.913 + 1.15) * I^(0.84 dT^-0.108 + 1.159), A in mil^2.
    No modifiers: the generic chart is the conservative case for FR-4 with planes."""
    return (117.555 * dt_c ** -0.913 + 1.15) * i_amp ** (0.84 * dt_c ** -0.108 + 1.159)


def width_mm(i_amp: float, dt_c: float, cu_mm: float) -> float:
    t_mil = cu_mm / 0.0254
    return ipc2152_area_mil2(i_amp, dt_c) / t_mil * 0.0254


# deg C rise: design current (85 C ambient + 20 = 105 C copper, under the parts' 125 C and
# the laminate's Tg) / a current limit a driver can sit in until its thermal shutdown
DT_DESIGN, DT_LIMIT = 20.0, 30.0

# ---- high-speed classes: regex on net names --------------------------------------------
HS = [
    # name, regex, impedance.json class, what
    ("PCIE_CM5", r"^CM5_PCIE_(TX|RX|CLK)_[PN]$", "PCIE_85", "CM5 Gen 2 x1 to J801 (REFCLK included)"),
    ("PCIE_ORIN", r"^ORIN_PCIE_(TX\d|RX\d|CLK)_[PN]C?$", "PCIE_85",
     "Orin Gen 4 x4 to J902; TXn_P/N module-side of the 220 nF caps, TXn_PC/NC connector-side"),
    ("USB2", r"^USB_(CM5_BOOT|ORIN_RECOVERY|TELEMETRY)_[PN]$", "USB_90", "USB 2.0 (rpiboot, recovery, telemetry radio)"),
    ("ETH_MDI", r"^ETH_(CM5|ORIN|LIDAR|DEBUG)_TRD\d_[PN]$", "DIFF_100",
     "MDI, magnetics line side: module PHYs to T1001/T1002, T1003/T1004 to the M12 sockets"),
    ("ETH_SW", r"^SW_P\d_[A-D]_[PN]$", "DIFF_100", "KSZ9477 PHY pairs to the magnetics' chip side"),
    ("CSI2", r"^ORIN_CSI\d_(D\d|CLK)_[PN]$", "DIFF_100", "MIPI CSI-2 D-PHY, MAX9296A to the Orin"),
    ("GMSL_COAX", r"^(GMSL2_CAM\d|GMSL_SIO[AB]_[PN])$", "SE_50",
     "GMSL2 coax: FAKRA J1214 to C1118/C1120 to the MAX9296A, and the 50 R AC terminations"),
]

# ---- current classes (amps from DESIGN.md "Current margins", "The LV input", "Rails") --
# name, regex, design A, limit A (sustained; None: transient trip), note
PWR = [
    ("PWR_LV_IN", r"^(LV_IN|LV_A|LV_C|LV_PROT)$", 17.6, None,
     "board input, 17.6 A worst case at 9 V; breaker trips 19-33 A in 1-1.7 ms. Pours, both outer layers, plus L5"),
    ("PWR_ORIN_STAGE", r"^(LV_ORIN|VIN_ORIN|ORIN_SW[12]|ORIN_BB_ISEN)$", 10.0, None,
     "U902 buck-boost: 6.8 A in at 9 V, 6 A out, inductor 10.0 A (10.9 A peak); eFuse 8.2 A min, latch-off 12 ms. Pours"),
    ("PWR_ACT", r"^(ACT_IN|ACT_PWR)$", 3.1, 8.6, "EBS valves + steering enable; 8.6 A if all three U607 channels sit in current limit"),
    ("PWR_LOWSIDE", r"^LOWSIDE_\d_EXT$", 1.5, 9.5, "NCV8406B low sides; 9.5 A limit at 25 C, thermal shutdown above"),
    ("PWR_SDC", r"^SDC_BSPD_(IN|OUT)$", 5.0, None, "shutdown circuit through K301; 5 A (K301's contact rating bounds the SDC)"),
    ("PWR_LIDAR", r"^LIDAR_PWR$", 2.95, None, "OS1: 2.95 A at 9.5 V, -40 C start; trip 4.1 A min, latch-off"),
    ("PWR_HS_OUT", r"^(EBS_VALVE_\d_EXT|STEER_EN_EXT|ASSI_(BLUE|YELLOW)_EXT)$", 1.5, 2.85,
     "TPS4H160B-Q1 outputs (U607, U609), 2.85 A limit"),
    ("PWR_CM5", r"^(LV_HU|HOLDUP_CM5|5V_CM5|3V3_NVME_CM5|3V3_ORIN)$", 3.4, 4.1,
     "CM5 domain and the Orin's 3.3 V: 5V_CM5 3.4 A peak, hold-up 3.1 A at 7 V backup, LV_HU trips 4.1 A min"),
    ("PWR_2A", r"^(FRONT_PWR|DV_RELAY_COIL_EXT|RTD_BUZZER_EXT|DV_ALERT_SOUND_EXT|5V_MCU|3V3_NET|1V2_NET|LV_NET|"
     r"12V_AUX|VIN_MCU|HOLDUP_MCU|1V2_GMSL|3V3_MCU)$", 1.5, 1.73,
     "1.0-1.5 A rails and switched loads (U608 1.73 A limit, FRONT_PWR 1.0 A, 1.5 A bucks)"),
    ("PWR_1A", r"^(INV_EN_(FL|FR|RL|RR)_EXT|GSS_PWR|GSS_PWR_IN|VN_PWR|USB_TELEMETRY_VBUS|SENS_5V_[AB]|BSPD_SENS_5V|"
     r"POC_CAM\d|2V5_NET|1V8_GMSL|5V_ORIN|5V_BSPD|LV_BSPD|VCMP|DAQ_VSUP|CM5_DAQ_VSUP|3V3_CM5|VDDA|VTERM_GMSL)$", 0.6, 0.6,
     "small rails and limited outputs, <= 0.6 A"),
]
SW_NODE = r"^(U\d+_SW|GMSL_SW|HU_SW|ORIN_SW[12])$"   # switch nodes: short, no wider than the pads need
GND_NETS = ("GND", "CHASSIS")

# ---- rooms: designator hundreds = schematic sheet ---------------------------------------
# A part on 01 (power input) or 02 (rails) goes to the domain whose nets it touches.
DOMAIN_KEYS = [
    ("BSPD", r"^(LV_BSPD|5V_BSPD|U201_|NetU201_|NetD105_)"),
    ("NETWORK", r"^(LV_NET|3V3_NET|EN_NET|PG_NET|U206_|U209_|NetU209_)"),
    ("CM5", r"^(LV_HU|HOLDUP_CM5|5V_CM5|U207_|U106_|NetU106_|NetQ103_|NetR126_|HOLDUP_EN|HOLDUP_MCU|U208_|NetU208_)"),
    ("ORIN", r"^(LV_ORIN|U107_|NetU107_|NetQ104_|NetR127_)"),
]


def load(path):
    nets = defaultdict(list)
    comp_nets = defaultdict(set)
    with open(path) as fh:
        for row in csv.DictReader(fh):
            nets[row["net"]].append((row["component"], row["pin"]))
            comp_nets[row["component"]].add(row["net"])
    return nets, comp_nets


def pairs_of(names):
    """P/N pairs: *_P / *_N and *_PC / *_NC; returns sorted [(p, n)] and the leftovers."""
    s = set(names)
    out, used = [], set()
    for n in sorted(s):
        m = re.match(r"^(.*)_P(C?)$", n)
        if m and f"{m.group(1)}_N{m.group(2)}" in s:
            out.append((n, f"{m.group(1)}_N{m.group(2)}"))
            used |= {n, f"{m.group(1)}_N{m.group(2)}"}
    return out, sorted(s - used)


def sheet_of(ref):
    m = re.match(r"^[A-Z]+(\d+)$", ref)
    if not m:
        return None
    num = int(m.group(1))
    return num // 100 if num >= 100 else 4          # unnumbered-hundreds parts are the MCU sheet's


SHEET_ROOM = {1: "POWER_IN", 2: "MCU", 3: "BSPD", 4: "MCU", 5: "MCU", 6: "MCU", 7: "MCU",
              8: "CM5", 9: "ORIN", 10: "NETWORK", 11: "GMSL2", 12: "CONNECTORS"}


def room_of(ref, comp_nets):
    sh = sheet_of(ref)
    if sh in (1, 2):
        for dom, rx in DOMAIN_KEYS:
            if any(re.match(rx, n) for n in comp_nets[ref]):
                return dom
    if ref == "U803" or ref == "U804":       # module CAN parts stay in their module's room (P-11)
        return "CM5"
    return SHEET_ROOM.get(sh, "UNASSIGNED")


def ranges(refs):
    """Compress designators: C801-C812, R805 ..."""
    by = defaultdict(list)
    for r in refs:
        m = re.match(r"^([A-Z]+)(\d+)$", r)
        by[m.group(1)].append(int(m.group(2)))
    parts = []
    for pre in sorted(by):
        nums = sorted(by[pre])
        a = b = nums[0]
        for x in nums[1:] + [None]:
            if x is not None and x == b + 1:
                b = x
                continue
            parts.append(f"{pre}{a}" if a == b else f"{pre}{a}-{pre}{b}")
            if x is not None:
                a = b = x
    return ", ".join(parts)


def main():
    netlist = Path(sys.argv[1]) if len(sys.argv) > 1 else HERE / "netlist.csv"
    nets, comp_nets = load(netlist)
    imp = {(r["cls"], r["layer"]): r for r in json.loads((HERE / "impedance.json").read_text())}
    names = sorted(nets)
    rules = {"units": "mm", "generated_by": "layout/nets.py", "netlist": netlist.name,
             "fab": FAB, "copper_mm": CU_MM, "classes": [], "diff_pairs": [], "rooms": {}}

    # ---- high-speed classes and diff pairs
    print("### High-speed classes (from the netlist)\n")
    print("| Class | Net-name regex | Nets | Pairs | Target | L1 w / gap | L3 w / gap |")
    print("|---|---|---|---|---|---|---|")
    claimed = set()
    for cls, rx, icls, what in HS:
        members = [n for n in names if re.match(rx, n)]
        claimed |= set(members)
        l1, l3 = imp[(icls, "L1")], imp[(icls, "L3")]
        diff = l1["diff"]
        prs, single = pairs_of(members) if diff else ([], members)
        tgt = f"{l1['target_ohm']:.0f} ohm {'diff' if diff else 'SE'}"
        fmt = lambda r: f"{r['width_mm']:.3f}" + (f" / {r['gap_mm']:.3f}" if diff else "")
        print(f"| {cls} | `{rx}` | {len(members)} | {len(prs)} | {tgt} | {fmt(l1)} | {fmt(l3)} |")
        rules["classes"].append({
            "name": cls, "kind": "diff" if diff else "se", "regex": rx, "what": what,
            "nets": members, "impedance_ohm": l1["target_ohm"], "layers": ["L1", "L3"],
            "width_mm": {"L1": l1["width_mm"], "L3": l3["width_mm"]},
            "gap_mm": {"L1": l1["gap_mm"], "L3": l3["gap_mm"]} if diff else None,
            "clearance_mm": 0.30 if diff else 0.40,   # 3w-ish to other nets; SE coax keeps 3h+
        })
        for p, n in prs:
            rules["diff_pairs"].append({"class": cls, "p": p, "n": n,
                                        "name": re.sub(r"_P(C?)$", r"\1", p),
                                        "impedance_ohm": l1["target_ohm"],
                                        "width_mm": {"L1": l1["width_mm"], "L3": l3["width_mm"]},
                                        "gap_mm": {"L1": l1["gap_mm"], "L3": l3["gap_mm"]}})
        if diff and single:
            print(f"\nUnpaired in {cls}: {', '.join(single)}\n")
    n_pairs = len(rules["diff_pairs"])
    print(f"\n{n_pairs} differential pairs.\n")
    print("### Differential pairs\n")
    print("| Class | Pairs (P net; N is the same name with _N / _NC) |")
    print("|---|---|")
    by = defaultdict(list)
    for d in rules["diff_pairs"]:
        by[d["class"]].append(d["p"])
    for cls, ps in by.items():
        print(f"| {cls} | {', '.join(ps)} |")

    # ---- current classes
    print("\n### Current classes (IPC-2152)\n")
    print(f"Width = max(design current at dT {DT_DESIGN:.0f} C, sustained current limit at dT "
          f"{DT_LIMIT:.0f} C), floor 0.25 mm. Outer 1 oz (35 um), inner 0.5 oz (15.2 um); "
          "'L1+L6+L5' is the width of a pour repeated on both outer layers and L5, "
          "stitched (the cross-sections add).\n")
    print("| Class | Nets | Design A | Limit A | Outer w mm | Inner w mm | L1+L6+L5 w mm | Note |")
    print("|---|---|---|---|---|---|---|---|")
    three = 2 * CU_MM["outer_1oz"] + CU_MM["inner_0.5oz"]
    for cls, rx, i_d, i_l, note in PWR:
        members = [n for n in names if re.match(rx, n)]
        claimed |= set(members)
        ws = {}
        for k, t in (("outer", CU_MM["outer_1oz"]), ("inner", CU_MM["inner_0.5oz"]), ("three", three)):
            w = max(width_mm(i_d, DT_DESIGN, t), width_mm(i_l, DT_LIMIT, t) if i_l else 0)
            ws[k] = max(0.25, round(w + 0.0049, 2))
        pour = ws["outer"] > 3.0
        print(f"| {cls} | {', '.join(members)} | {i_d} | {i_l if i_l else 'trip'} | "
              f"{ws['outer']:.2f} | {ws['inner']:.2f} | {ws['three']:.2f}{' (pour)' if pour else ''} | {note} |")
        rules["classes"].append({"name": cls, "kind": "power", "regex": rx, "nets": members,
                                 "current_design_a": i_d, "current_limit_a": i_l,
                                 "min_width_mm": {"outer": ws["outer"], "inner": ws["inner"],
                                                  "pour_L1_L6_L5": ws["three"]},
                                 "pour": pour, "clearance_mm": 0.20, "note": note})
    sw = [n for n in names if re.match(SW_NODE, n)]
    rules["classes"].append({"name": "SW_NODE", "kind": "power", "regex": SW_NODE, "nets": sw,
                             "note": "switch nodes: smallest copper that carries the inductor current; "
                                     "nothing sensitive under them on L2-L6 except the GND plane"})
    rules["classes"].append({"name": "GND", "kind": "plane", "regex": r"^(GND|CHASSIS)$",
                             "nets": [n for n in GND_NETS if n in nets],
                             "note": "GND: L2 and L4 solid; CHASSIS: the connector shells and Bob Smith caps only, "
                                     "an island along the M12 edge with 2 mm to GND"})
    print(f"\nSwitch nodes ({len(sw)}): {', '.join(sw)}.\n")

    # ---- default
    rules["classes"].append({"name": "DEFAULT", "kind": "signal", "regex": ".*",
                             "width_mm": {"min": 0.10, "preferred": 0.15}, "clearance_mm": 0.10})

    # ---- rooms
    print("### Rooms\n")
    print("| Room | Parts | Designators |")
    print("|---|---|---|")
    rooms = defaultdict(list)
    for ref in comp_nets:
        if ref == "component":
            continue
        rooms[room_of(ref, comp_nets)].append(ref)
    order = ["POWER_IN", "MCU", "BSPD", "CM5", "ORIN", "NETWORK", "GMSL2", "CONNECTORS", "UNASSIGNED"]
    for r in order:
        if rooms.get(r):
            print(f"| {r} | {len(rooms[r])} | {ranges(rooms[r])} |")
            rules["rooms"][r] = sorted(rooms[r])
    unclassified = len([n for n in names if n not in claimed])
    print(f"\n{len(names)} nets; {len(claimed)} in a high-speed or current class, "
          f"{unclassified} default.")
    (HERE / "rules.json").write_text(json.dumps(rules, indent=1) + "\n")


if __name__ == "__main__":
    main()
