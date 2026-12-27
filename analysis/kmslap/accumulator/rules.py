"""FSAE 2027 (V1.0) rules on the tractive battery and its container, as checks over a
`design.Design`.

Each check is a function `(Design) -> Result` registered with `@rule(number, summary)`;
the summary is a one-line paraphrase (the rules are SAE copyright, so no verbatim text).
A check returns PASS or FAIL when the design says enough to decide, REVIEW when it
doesn't (an input is unspecified, or the rule needs an engineer's judgement such as
"Equivalent" composite) and says why. Rules that can't be checked from a design
description at all (SES documentation, inspection items) are in MANUAL.

RULES.md is the digest: every rule here and in MANUAL, with its check function.
"""
from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Callable

from kmslap.accumulator.design import METALS, Design

PASS, FAIL, REVIEW, MANUAL_ = "pass", "fail", "review", "manual"

# limits (rule number in the comment)
PACK_V_MAX = 600.0              # EV.3.3.2
POWER_MAX_KW = 80.0             # EV.3.3.1
MODULE_V_MAX = 120.0            # EV.5.1.1
MODULE_E_MAX = 6e6              # EV.5.1.1, J
MODULE_MASS_MAX = 12.0          # EV.5.1.1, kg
COMPARTMENT_MASS_MAX = 12.0     # F.10.2.3.c, kg on each side of an internal wall
FLOOR_MIN_MM = {"steel": 1.25, "aluminum": 3.2}       # F.10.2.1
WALL_MIN_MM = {"steel": 0.9, "aluminum": 2.3}         # F.10.2.2 (walls, covers, lids)
CRUSH_G = (40.0, 40.0, 20.0)    # F.10.3.1 longitudinal, lateral, vertical
HOLE_FACE_MAX = 0.25            # F.10.4.2.b
HOLE_AIRFLOW_DIA_MM = 10.0      # F.10.4.3.b (a "should")
TEMP_FRACTION_MIN = 0.20        # EV.8.5.5.a
TEMP_ABS_MAX_C = 60.0           # EV.8.5.2
MSD_HEIGHT_MIN = 0.350          # EV.5.5.1.b, m
PRECHARGE_MIN_PCT = 90.0        # EV.5.6.1.a
DISCHARGE_MIN_S = 15.0          # EV.5.6.3.d
FUSIBLE_LINK_FACTOR = 1 / 3     # EV.7.6.5
LOAD_BASED_POINT_N = 15e3       # F.10.5.7.b
CORNER_MIN_POINTS = 8           # F.10.5.6.a
G = 9.81


def tsmp_resistor(v_max: float) -> float | None:
    """EV.5.8.4.a: the TSMP current-limiting resistor for a max TS voltage, ohm."""
    for limit, ohm in ((200, 5e3), (400, 10e3), (600, 15e3)):
        if v_max <= limit:
            return ohm
    return None


def ts_glv_spacing(v: float) -> float:
    """EV.7.5.5.b through-air / over-surface spacing, mm. The table leaves exactly 100 V and
    200 V unassigned; they take the larger spacing here."""
    return 10.0 if v < 100 else 20.0 if v < 200 else 30.0


# EV.7.5.7.b: (upper voltage, clearance, creepage general, creepage under conformal coat), mm
PCB_SPACING = ((50, 1.0, 4.0, 1.0), (150, 1.0, 5.0, 1.0), (300, 1.5, 10.0, 2.0), (600, 3.0, 20.0, 4.0))


def pcb_spacing(v: float) -> tuple[float, float, float] | None:
    """(clearance, creepage, creepage under conformal coating), mm. A voltage on a band edge
    takes the higher band."""
    for upper, c, cg, cc in PCB_SPACING:
        if v < upper or (upper == 600 and v <= upper):
            return c, cg, cc
    return None                     # over 600 V: off the table (and EV.3.3.2 fails)


def load_based_points(pack_mass: float) -> int:
    """F.10.5.7.a minimum attachment points for a pack mass."""
    return 4 if pack_mass < 20 else 6 if pack_mass <= 30 else 8 if pack_mass <= 40 else 10


@dataclass(frozen=True)
class Result:
    rule: str
    status: str
    reason: str
    check: str = ""

    def __str__(self):
        return f"{self.status.upper():7s} {self.rule:12s} {self.reason}"


@dataclass(frozen=True)
class Rule:
    number: str
    summary: str
    fn: Callable


CHECKS: list[Rule] = []


def rule(number: str, summary: str):
    def wrap(fn):
        CHECKS.append(Rule(number, summary, fn))
        return fn
    return wrap


def _r(status, reason):
    return status, reason


def _given(*values) -> bool:
    return all(v is not None for v in values)


def _flag(value, what: str, fail_why: str | None = None):
    """Presence check on a yes/no design input."""
    if value is None:
        return REVIEW, f"not specified: {what}"
    return (PASS, what) if value else (FAIL, fail_why or f"missing: {what}")


def _bad_modules(d: Design, test, fmt) -> list[str]:
    return [fmt(m) for m in d.modules if test(m)]


# ---- EV.3 electrical limits ----------------------------------------------------------

@rule("EV.3.3.2", "No two points may exceed 600 V DC (pack at the cells' max voltage)")
def pack_voltage(d: Design):
    v = d.v_max
    s = f"{d.series}s x {d.cell.v_max:.2f} V = {v:.1f} V"
    return (PASS, f"{s} <= 600 V") if v <= PACK_V_MAX else (FAIL, f"{s} > 600 V")


@rule("EV.3.3.1", "Energy Meter power must not exceed 80 kW")
def power_limit(d: Design):
    lim = d.electrical.power_limit_kw
    if lim is not None:
        return (PASS, f"power limit set to {lim:.0f} kW") if lim <= POWER_MAX_KW else \
            (FAIL, f"power limit {lim:.0f} kW > 80 kW")
    if d.peak_power_kw is not None and d.peak_power_kw <= POWER_MAX_KW:
        return PASS, f"cells can only deliver {d.peak_power_kw:.0f} kW"
    can = f" (cells can deliver {d.peak_power_kw:.0f} kW)" if d.peak_power_kw else ""
    return REVIEW, f"no power limit specified{can}; the VCU/inverter must hold 80 kW"


# ---- EV.5 energy storage -------------------------------------------------------------

@rule("EV.5.1.1/V", "Each Module: static voltage 120 V DC max")
def module_voltage(d: Design):
    bad = _bad_modules(d, lambda m: m.v_max > MODULE_V_MAX, lambda m: f"{m.name} {m.v_max:.1f} V")
    worst = max(m.v_max for m in d.modules)
    return (FAIL, "over 120 V: " + ", ".join(bad)) if bad else (PASS, f"max module {worst:.1f} V <= 120 V")


@rule("EV.5.1.1/E", "Each Module: 6 MJ max (max stack voltage x nominal capacity)")
def module_energy(d: Design):
    bad = _bad_modules(d, lambda m: m.energy_j > MODULE_E_MAX, lambda m: f"{m.name} {m.energy_j / 1e6:.2f} MJ")
    worst = max(m.energy_j for m in d.modules)
    return (FAIL, "over 6 MJ: " + ", ".join(bad)) if bad else (PASS, f"max module {worst / 1e6:.2f} MJ <= 6 MJ")


@rule("EV.5.1.1/m", "Each Module: 12 kg max")
def module_mass(d: Design):
    bad = _bad_modules(d, lambda m: m.mass > MODULE_MASS_MAX, lambda m: f"{m.name} {m.mass:.2f} kg")
    worst = max(m.mass for m in d.modules)
    return (FAIL, "over 12 kg: " + ", ".join(bad)) if bad else (PASS, f"max module {worst:.2f} kg <= 12 kg")


@rule("EV.5.2.2", "Conductive container: Module/cell poles insulated from its walls, rated for max TS voltage")
def pole_insulation(d: Design):
    if not d.container.conductive:
        return PASS, "container not conductive"
    v = d.container.pole_insulation_rating_v
    if v is None:
        return REVIEW, f"not specified: pole-to-wall insulation rating (needs >= {d.v_max:.0f} V)"
    return (PASS, f"insulation {v:.0f} V >= {d.v_max:.0f} V") if v >= d.v_max else \
        (FAIL, f"insulation {v:.0f} V < {d.v_max:.0f} V")


@rule("EV.5.2.3", "Each Module insulated (nonflammable, not air) from the others and on top")
def module_insulation(d: Design):
    return _flag(d.container.module_insulation, "insulation between Modules and on top")


@rule("EV.5.3.1", "Maintenance Plugs split the pack into sections within the Module limits, both poles")
def maintenance_plugs(d: Design):
    e = d.electrical
    need = len(d.modules) - 1
    if e.maintenance_plugs is None:
        return REVIEW, f"not specified: maintenance plugs (needs >= {need} between {len(d.modules)} Modules)"
    if e.maintenance_plugs < need:
        return FAIL, f"{e.maintenance_plugs} plugs < {need} needed to separate every Module"
    if e.plugs_break_both_poles is False:
        return FAIL, "plugs must separate both poles of each Module"
    if e.plugs_break_both_poles is None:
        return REVIEW, f"{e.maintenance_plugs} plugs; not specified: break both Module poles"
    return PASS, f"{e.maintenance_plugs} plugs, both poles"


@rule("EV.5.4.1", "At least one fuse and two Isolation Relays in the pack")
def ir_and_fuse(d: Design):
    e = d.electrical
    if e.ir_count is None or e.fuse_count is None:
        return REVIEW, "not specified: IR count / fuse count"
    if e.ir_count < 2 or e.fuse_count < 1:
        return FAIL, f"{e.ir_count} IRs, {e.fuse_count} fuses (needs >= 2 and >= 1)"
    return PASS, f"{e.ir_count} IRs, {e.fuse_count} fuse(s)"


@rule("EV.5.4.2", "Isolation Relays normally open and opening both poles")
def ir_type(d: Design):
    e = d.electrical
    for v, what in ((e.ir_normally_open, "normally open IRs"), (e.ir_both_poles, "IRs on both poles")):
        st, why = _flag(v, what)
        if st != PASS:
            return st, why
    return PASS, "normally open, both poles"


@rule("EV.5.4.4", "IRs and fuses separated from the cells by an insulating nonflammable barrier")
def ir_compartment(d: Design):
    return _flag(d.electrical.ir_fuse_separated, "IR/fuse compartment separated from the cells")


@rule("EV.5.5.1", "MSD present, more than 350 mm above the ground")
def msd(d: Design):
    e = d.electrical
    st, why = _flag(e.msd, "MSD")
    if st != PASS:
        return st, why
    if e.msd_height_m is None:
        return REVIEW, "MSD present; not specified: height above ground (> 350 mm)"
    return (PASS, f"MSD at {e.msd_height_m * 1e3:.0f} mm") if e.msd_height_m > MSD_HEIGHT_MIN else \
        (FAIL, f"MSD at {e.msd_height_m * 1e3:.0f} mm, must be > 350 mm")


@rule("EV.5.6.1", "Precharge to >= 90% of TS voltage before the second IR closes, ended by voltage feedback")
def precharge(d: Design):
    e = d.electrical
    st, why = _flag(e.precharge, "precharge circuit")
    if st != PASS:
        return st, why
    if e.precharge_relay_mechanical is False:
        return FAIL, "precharge relay must be mechanical (EV.5.6.5)"
    if e.ptc_used:
        return FAIL, "PTC current limiting not allowed (EV.5.6.4)"
    if e.precharge_feedback is False:
        return FAIL, "precharge end must be by intermediate-circuit voltage feedback (EV.5.6.2)"
    if e.precharge_pct is None or e.precharge_feedback is None:
        return REVIEW, "precharge present; not specified: end threshold / voltage feedback"
    return (PASS, f"precharge to {e.precharge_pct:.0f}%, voltage feedback") if e.precharge_pct >= PRECHARGE_MIN_PCT \
        else (FAIL, f"precharge to {e.precharge_pct:.0f}% < 90%")


@rule("EV.5.6.3", "Discharge circuit always active with the SDC open, unfused, rated for max TS voltage >= 15 s")
def discharge(d: Design):
    e = d.electrical
    st, why = _flag(e.discharge, "discharge circuit")
    if st != PASS:
        return st, why
    if e.discharge_fused:
        return FAIL, "discharge circuit must not be fused"
    if e.discharge_rated_s is None:
        return REVIEW, f"discharge present; not specified: rating at {d.v_max:.0f} V (>= 15 s)"
    return (PASS, f"rated {e.discharge_rated_s:.0f} s at max TS voltage") if e.discharge_rated_s >= DISCHARGE_MIN_S \
        else (FAIL, f"rated {e.discharge_rated_s:.0f} s < 15 s")


@rule("EV.5.7", "Voltage Indicator on the vehicle side of the IRs, hard-wired (no software)")
def voltage_indicator(d: Design):
    e = d.electrical
    st, why = _flag(e.voltage_indicator, "voltage indicator")
    if st != PASS:
        return st, why
    return _flag(e.voltage_indicator_hardwired, "voltage indicator powered by the TS voltage, no software")


@rule("EV.5.8.4", "TSMPs present, current-limit resistor by max TS voltage (5/10/15 kOhm)")
def tsmp(d: Design):
    e = d.electrical
    st, why = _flag(e.tsmp, "TSMPs")
    if st != PASS:
        return st, why
    need = tsmp_resistor(d.v_max)
    if need is None:
        return FAIL, f"{d.v_max:.0f} V is over the TSMP table"
    if e.tsmp_resistor_ohm is None:
        return REVIEW, f"TSMPs present; not specified: resistor ({need / 1e3:.0f} kOhm at {d.v_max:.0f} V)"
    return (PASS, f"{e.tsmp_resistor_ohm / 1e3:.0f} kOhm") if math.isclose(e.tsmp_resistor_ohm, need, rel_tol=0.05) \
        else (FAIL, f"{e.tsmp_resistor_ohm / 1e3:.1f} kOhm, the table says {need / 1e3:.0f} kOhm at {d.v_max:.0f} V")


# ---- EV.7 voltage separation, overcurrent ---------------------------------------------

@rule("EV.7.5.5", "TS and GLV in one enclosure: insulating barrier, or spacing 10/20/30 mm by voltage")
def ts_glv_enclosure(d: Design):
    e = d.electrical
    need = ts_glv_spacing(d.v_max)
    if e.ts_glv_barrier:
        return PASS, "insulating barrier between TS and GLV"
    if e.ts_glv_spacing_mm is None:
        return REVIEW, f"not specified: TS-GLV barrier or spacing (>= {need:.0f} mm at {d.v_max:.0f} V)"
    return (PASS, f"{e.ts_glv_spacing_mm:.0f} mm >= {need:.0f} mm") if e.ts_glv_spacing_mm >= need else \
        (FAIL, f"{e.ts_glv_spacing_mm:.0f} mm < {need:.0f} mm at {d.v_max:.0f} V")


@rule("EV.7.5.7", "TS and GLV on one board: clearance and creepage by voltage (table)")
def pcb_separation(d: Design):
    e = d.electrical
    v = e.pcb_voltage_v if e.pcb_voltage_v is not None else d.v_max
    if pcb_spacing(v) is None:
        return FAIL, f"{v:.0f} V is over the table's 600 V"
    c, cg, cc = pcb_spacing(v)
    creep = cc if e.pcb_conformal else cg
    if e.pcb_clearance_mm is None or e.pcb_creepage_mm is None:
        return REVIEW, (f"not specified: BMS board TS-GLV spacing (at {v:.0f} V: clearance {c} mm, creepage "
                        f"{cg} mm, {cc} mm under conformal coat)")
    bad = []
    if e.pcb_clearance_mm < c:
        bad.append(f"clearance {e.pcb_clearance_mm} < {c} mm")
    if e.pcb_creepage_mm < creep:
        bad.append(f"creepage {e.pcb_creepage_mm} < {creep} mm")
    return (FAIL, "; ".join(bad) + f" at {v:.0f} V") if bad else (PASS, f"clearance/creepage meet {v:.0f} V")


@rule("EV.7.6.2", "Main fuse: DC voltage >= TS max, continuous <= what it protects, interrupt > short-circuit current")
def main_fuse(d: Design):
    e = d.electrical
    i_sc = d.v_max / d.resistance
    if not _given(e.fuse_rating_a, e.fuse_voltage_v):
        return REVIEW, "not specified: fuse rating / DC voltage rating"
    if e.fuse_voltage_v < d.v_max:
        return FAIL, f"fuse rated {e.fuse_voltage_v:.0f} V DC < {d.v_max:.0f} V"
    protected = e.protected_rating_a if e.protected_rating_a is not None else d.parallel * d.cell.i_cont
    if e.fuse_rating_a > protected:
        return FAIL, f"fuse {e.fuse_rating_a:.0f} A > {protected:.0f} A continuous rating it protects"
    if e.fuse_interrupt_a is None:
        return REVIEW, f"fuse {e.fuse_rating_a:.0f} A; not specified: interrupt rating (needs > {i_sc / 1e3:.1f} kA " \
                       "short circuit, cell DCIR only)"
    if e.fuse_interrupt_a <= i_sc:
        return FAIL, f"interrupt {e.fuse_interrupt_a / 1e3:.1f} kA <= {i_sc / 1e3:.1f} kA short circuit"
    return PASS, f"fuse {e.fuse_rating_a:.0f} A, {e.fuse_voltage_v:.0f} V DC, interrupt > {i_sc / 1e3:.1f} kA"


@rule("EV.7.6.3", "Each parallel cell (or string) individually overcurrent-protected")
def parallel_protection(d: Design):
    e = d.electrical
    if d.parallel == 1:
        return PASS, "no parallel cells"
    p = e.parallel_protection
    if p is None:
        return REVIEW, f"not specified: per-cell protection for {d.parallel}p (fuse, fusible link, cell-internal)"
    if p == "none":
        return FAIL, f"{d.parallel}p with no per-cell overcurrent protection"
    if p == "fuse":
        return PASS, "each parallel cell fused"
    # fusible links / cell-internal devices aren't voltage rated: EV.7.6.5 (EV.7.6.7)
    if not _given(e.link_rating_a, e.fuse_rating_a):
        return REVIEW, f"{p}: not specified: link rating / series fuse (EV.7.6.5)"
    limit = FUSIBLE_LINK_FACTOR * d.parallel * e.link_rating_a
    if e.fuse_rating_a > limit + 1e-6:
        return FAIL, (f"EV.7.6.5: series fuse {e.fuse_rating_a:.0f} A > 1/3 of {d.parallel} x {e.link_rating_a:.0f} A "
                      f"links = {limit:.0f} A")
    for v, what in ((e.bms_detects_open_link, "BMS detects an open link"),
                    (e.link_rating_documented, "link rating from manufacturer data or tests")):
        st, why = _flag(v, what)
        if st != PASS:
            return st, f"EV.7.6.5: {why}"
    return PASS, f"{p}, series fuse {e.fuse_rating_a:.0f} A <= {limit:.0f} A"


@rule("EV.7.6.4", "Whole-pack conductors sized for what the individual protection can pass, or separately fused")
def pack_conductors(d: Design):
    e = d.electrical
    if not _given(e.pack_conductor_ampacity_a, e.fuse_rating_a):
        return REVIEW, "not specified: pack conductor ampacity / fuse"
    return (PASS, f"conductors {e.pack_conductor_ampacity_a:.0f} A >= fuse {e.fuse_rating_a:.0f} A") \
        if e.pack_conductor_ampacity_a >= e.fuse_rating_a else \
        (FAIL, f"conductors {e.pack_conductor_ampacity_a:.0f} A < fuse {e.fuse_rating_a:.0f} A")


# ---- EV.8 BMS ------------------------------------------------------------------------

@rule("EV.8.3.2", "BMS galvanically isolated at each Module-to-Module boundary")
def bms_isolation(d: Design):
    return _flag(d.electrical.bms_isolated_at_module_boundaries, "BMS isolation at Module boundaries")


@rule("EV.8.4.1", "BMS measures every cell's voltage (one per directly-paralleled group)")
def voltage_taps(d: Design):
    bad = _bad_modules(d, lambda m: m.voltage_taps < m.series, lambda m: f"{m.name} {m.voltage_taps}/{m.series}")
    return (FAIL, "too few voltage taps: " + ", ".join(bad)) if bad else \
        (PASS, f"{sum(m.voltage_taps for m in d.modules)} taps for {d.series} series groups")


@rule("EV.8.4.2", "Cell voltage kept inside the datasheet window, measurement accuracy included")
def voltage_window(d: Design):
    e, c = d.electrical, d.cell
    if not _given(e.bms_v_max, e.bms_v_min, e.bms_v_accuracy):
        return REVIEW, f"not specified: BMS voltage limits / accuracy (cell window {c.v_min}-{c.v_max} V)"
    hi, lo = e.bms_v_max + e.bms_v_accuracy, e.bms_v_min - e.bms_v_accuracy
    bad = []
    if hi > c.v_max + 1e-9:
        bad.append(f"OV trip {e.bms_v_max} + {e.bms_v_accuracy} V > {c.v_max} V")
    if lo < c.v_min - 1e-9:
        bad.append(f"UV trip {e.bms_v_min} - {e.bms_v_accuracy} V < {c.v_min} V")
    return (FAIL, "; ".join(bad)) if bad else (PASS, f"{lo:.3f}-{hi:.3f} V within {c.v_min}-{c.v_max} V")


@rule("EV.8.4.3", "Voltage sense wires fused at the cell tab, fuse rated >= max Module voltage")
def sense_ocp(d: Design):
    e = d.electrical
    st, why = _flag(e.sense_ocp, "sense-wire overcurrent protection at the cell tab")
    if st != PASS:
        return st, why
    vm = max(m.v_max for m in d.modules)
    if e.sense_ocp_rating_v is None:
        return REVIEW, f"sense fuses present; not specified: voltage rating (>= {vm:.0f} V)"
    return (PASS, f"sense fuses {e.sense_ocp_rating_v:.0f} V >= {vm:.0f} V") if e.sense_ocp_rating_v >= vm else \
        (FAIL, f"sense fuses {e.sense_ocp_rating_v:.0f} V < module {vm:.0f} V")


@rule("EV.8.5.2", "Cell temperature kept below min(datasheet max, 60 C), accuracy included")
def temp_limit(d: Design):
    e = d.electrical
    limit = min(d.cell.t_max_discharge, TEMP_ABS_MAX_C)
    if not _given(e.bms_t_max, e.bms_t_accuracy):
        return REVIEW, f"not specified: BMS overtemperature trip / accuracy (limit {limit:.0f} C)"
    t = e.bms_t_max + e.bms_t_accuracy
    return (PASS, f"{t:.1f} C <= {limit:.0f} C") if t <= limit else (FAIL, f"trip + accuracy {t:.1f} C > {limit:.0f} C")


@rule("EV.8.5.4", "Temperature measured at (or <= 10 mm along the busbar from) the cell's negative terminal")
def temp_location(d: Design):
    return _flag(d.electrical.temp_at_negative_terminal, "temperature sensors at the negative terminal")


@rule("EV.8.5.5", "Lithium cells: >= 20% of cells temperature-monitored, evenly distributed")
def temp_coverage(d: Design):
    total = sum(m.cells_temp_monitored for m in d.modules)
    frac = total / d.n_cells
    # even distribution: read as each Module meeting 20% on its own
    bad = _bad_modules(d, lambda m: m.cells_temp_monitored < TEMP_FRACTION_MIN * m.series * m.parallel,
                       lambda m: f"{m.name} {m.cells_temp_monitored}/{m.series * m.parallel}")
    if frac < TEMP_FRACTION_MIN:
        return FAIL, f"{total}/{d.n_cells} cells ({frac:.0%}) < 20%"
    if bad:
        return FAIL, "not evenly distributed, Modules under 20%: " + ", ".join(bad)
    return PASS, f"{total}/{d.n_cells} cells ({frac:.0%}), every Module >= 20%"


# ---- F.10 container --------------------------------------------------------------------

def _material(mat: str, mm: float, table: dict, what: str, rule_: str):
    if mat in table:
        need = table[mat]
        return (PASS, f"{what} {mat} {mm} mm >= {need} mm") if mm >= need - 1e-9 else \
            (FAIL, f"{what} {mat} {mm} mm < {need} mm")
    return REVIEW, f"{what} {mat}: Equivalent alternate material, needs F.4.1/F.4.2 evidence ({rule_})"


@rule("F.10.1.1", "Container nonflammable (metal, or UL94-V0/FAR25) and built for deceleration in every direction")
def nonflammable(d: Design):
    c = d.container
    mats = {c.floor_material, c.wall_material, c.internal_wall_material, c.lid_material}
    if mats <= set(METALS):
        return PASS, "metal container"
    if c.nonflammable is None:
        return REVIEW, f"not specified: {', '.join(sorted(mats - set(METALS)))} meets F.1.18 (UL94-V0 / FAR25)"
    return (PASS, "non-metal parts rated nonflammable") if c.nonflammable else (FAIL, "non-metal parts not nonflammable")


@rule("F.10.1.4", "Non-steel/aluminum container or Module structure: properties established at 60 C")
def props_at_60c(d: Design):
    c = d.container
    mats = {c.floor_material, c.wall_material, c.internal_wall_material, c.lid_material}
    if mats <= set(METALS):
        return PASS, "steel/aluminum only"
    return _flag(c.properties_at_60c, "material properties at 60 C")


@rule("F.10.2.1", "Floor: steel >= 1.25 mm, aluminum >= 3.2 mm, or Equivalent")
def floor(d: Design):
    c = d.container
    return _material(c.floor_material, c.floor_mm, FLOOR_MIN_MM, "floor", "F.10.2.1.c")


@rule("F.10.2.2", "Walls (internal and external), covers, lids: steel >= 0.9 mm, aluminum >= 2.3 mm, or Equivalent")
def walls(d: Design):
    c = d.container
    worst = None
    for mat, mm, what in ((c.wall_material, c.wall_mm, "external wall"),
                          (c.internal_wall_material, c.internal_wall_mm, "internal wall"),
                          (c.lid_material, c.lid_mm, "lid")):
        st, why = _material(mat, mm, WALL_MIN_MM, what, "F.10.2.2.c")
        if st == FAIL:
            return st, why
        if st == REVIEW:
            worst = (st, why)
    return worst or (PASS, "walls and lid meet the minimum thickness")


@rule("F.10.2.3", "Internal walls surround each Module, reach the lid, and enclose <= 12 kg on each side")
def internal_walls(d: Design):
    c = d.container
    bad = _bad_modules(d, lambda m: m.compartment_mass > COMPARTMENT_MASS_MAX,
                       lambda m: f"{m.name} {m.compartment_mass:.2f} kg")
    if bad:
        return FAIL, "over 12 kg inside a compartment: " + ", ".join(bad)
    for v, what in ((c.walls_surround_each_module, "internal walls around each Module"),
                    (c.internal_walls_to_lid, "internal walls up to a lid")):
        st, why = _flag(v, what)
        if st != PASS:
            return st, why
    worst = max(m.compartment_mass for m in d.modules)
    return PASS, f"each Module in its own box, max {worst:.2f} kg per compartment"


@rule("F.10.2.4", "Stacked Modules: each layer has a load path to the chassis not through another layer")
def layer_load_path(d: Design):
    c = d.container
    if c.layers <= 1:
        return PASS, "one layer"
    return _flag(c.layer_load_path, f"{c.layers} layers with independent load paths")


@rule("F.10.2.5", "Wall/floor joints: welds (interrupted >= 1:1, each > 25 mm) or Equivalent fasteners/bonds")
def joints(d: Design):
    c = d.container
    if c.joint is None:
        return REVIEW, "not specified: wall/floor joint method"
    if c.joint == "weld":
        if c.weld_ratio is None:
            return PASS, "continuous welds"
        if c.weld_ratio < 1.0:
            return FAIL, f"interrupted weld ratio {c.weld_ratio} < 1:1"
        if c.weld_length_mm is None or c.weld_length_mm <= 25:
            return FAIL if c.weld_length_mm is not None else REVIEW, f"weld length {c.weld_length_mm} mm (must be > 25 mm)"
        return PASS, f"interrupted welds {c.weld_ratio}:1, {c.weld_length_mm} mm"
    if c.joint in ("fastener", "bond"):
        return _flag(c.joint_equivalent, f"{c.joint} joints Equivalent to the welded joint")
    return FAIL, f"joint method {c.joint!r} isn't one the rule accepts"


@rule("F.10.2.6", "Covers and lids mechanically attached with Positive Locking")
def lid_locking(d: Design):
    return _flag(d.container.lid_positive_locking, "lid Positive Locking Mechanisms")


@rule("F.10.3.1", "Module structure keeps cells from being crushed at 40 g long., 40 g lat., 20 g vert.")
def module_crush(d: Design):
    missing = [m.name for m in d.modules if m.rated_g is None]
    worst = max(d.modules, key=lambda m: m.mass)
    loads = ", ".join(f"{g:.0f} g -> {worst.mass * g * G / 1e3:.1f} kN" for g in CRUSH_G)
    if missing:
        return REVIEW, f"not specified: module structure capability (heaviest {worst.mass:.2f} kg: {loads})"
    bad = [m.name for m in d.modules if any(r < need for r, need in zip(m.rated_g, CRUSH_G))]
    return (FAIL, "under 40/40/20 g: " + ", ".join(bad)) if bad else (PASS, f"every Module rated >= 40/40/20 g ({loads})")


@rule("F.10.3.2", "Modules mechanically attached to the container (not by the lid), for 40/40/20 g, Positive Locking")
def module_attachment(d: Design):
    for m in d.modules:
        if m.attachment_positive_locking is False:
            return FAIL, f"{m.name} attachment without Positive Locking (F.10.3.3)"
        if m.attachment_rated_g is not None and any(r < n for r, n in zip(m.attachment_rated_g, CRUSH_G)):
            return FAIL, f"{m.name} attachment rated under 40/40/20 g"
    if any(m.attachment_rated_g is None or m.attachment_positive_locking is None for m in d.modules):
        return REVIEW, "not specified: Module attachment rating / Positive Locking"
    return PASS, "Modules attached for 40/40/20 g with Positive Locking"


@rule("F.10.4", "Holes: minimum area, <= 25% of each Module face; airflow holes round (no slots), <= 10 mm")
def holes(d: Design):
    c = d.container
    for m in d.modules:
        for face, frac in m.face_open_fraction.items():
            if frac > HOLE_FACE_MAX:
                return FAIL, f"{m.name} {face} face {frac:.0%} open > 25%"
    for h in c.holes:
        if h.airflow and h.shape != "round":
            return FAIL, f"airflow opening shaped {h.shape!r}: must be round"
    big = [h for h in c.holes if h.airflow and h.diameter_mm > HOLE_AIRFLOW_DIA_MM]
    if big:
        return REVIEW, f"airflow hole {big[0].diameter_mm} mm > 10 mm (a 'should': justify it)"
    return PASS, f"{len(c.holes)} holes, every Module face <= 25% open"


@rule("F.10.5.6/7", "Container attachment: corners (>= 8, 1/4 pack mass at 40 g each) or load-based count, 15 kN each")
def container_attachment(d: Design):
    c = d.container
    if d.pack_mass is None:
        return REVIEW, "pack mass unknown"
    corner_load = d.pack_mass * 40 * G / 4
    n_load = load_based_points(d.pack_mass)
    hint = f"(corner method: >= 8 points at {corner_load / 1e3:.1f} kN; load-based: >= {n_load} points at 15 kN)"
    if c.attachment_method is None or c.attachment_points is None:
        return REVIEW, f"not specified: attachment method / points {hint}"
    need_n, need_pts = (corner_load, CORNER_MIN_POINTS) if c.attachment_method == "corner" else \
        (LOAD_BASED_POINT_N, n_load)
    if c.attachment_points < need_pts:
        return FAIL, f"{c.attachment_points} points < {need_pts} ({c.attachment_method}) {hint}"
    if c.attachment_rating_n is None:
        return REVIEW, f"{c.attachment_points} points; not specified: rating each (>= {need_n / 1e3:.1f} kN)"
    return (PASS, f"{c.attachment_points} points rated {c.attachment_rating_n / 1e3:.1f} kN") \
        if c.attachment_rating_n >= need_n else \
        (FAIL, f"points rated {c.attachment_rating_n / 1e3:.1f} kN < {need_n / 1e3:.1f} kN")


@rule("EV.4.3.1", "Container removable, completely closed at all times")
def closed(d: Design):
    return _flag(d.container.closed, "container fully closed")


@rule("EV.4.3.3", "Container that may vent gas has a vent or pressure relief (no line of sight to the driver)")
def vent(d: Design):
    return _flag(d.container.vent, "vent / pressure relief valve")


# ---- not checkable from a design description -----------------------------------------

MANUAL = [
    ("F.10.1.2", "Container design documented in the SES (materials, drawings, fasteners, Module masses and positions)"),
    ("F.10.1.3", "Container and mounts approved at SES review and Technical Inspection"),
    ("F.10.1.5", "Credited adhesive bonds characterised at 60 C (a 'should')"),
    ("F.10.1.6", "No pop rivets in the container (a 'should')"),
    ("F.10.3.4-6", "Module structure properties by testing a spare structure or by cross-section properties in the SES"),
    ("F.10.4.3.c", "Airflow holes: no line of sight to the driver, firewall on or off"),
    ("F.10.5.1-4", "Container attachment documented, to Major Structure between triangulated nodes; Critical Fasteners; "
                   "2 mm steel backing plates on composite"),
    ("F.10.5.8", "Attachment fasteners/brackets checked in shear, bending, tearout, pullout; >= 50 mm apart; "
                 "brackets with no gap to a Module"),
    ("F.11.1.1", "Pack inside the Primary Structure, mounted below the upper Side Impact member"),
    ("F.11.2", "Pack protected by side-impact-Equivalent structure that isn't the container"),
    ("F.11.4.2", "25 mm clearance around the pack to non-crushable items (a 'should')"),
    ("EV.4.3.5", "Pressure relief valves: no line of sight to the driver"),
    ("EV.5.1.3", "Every container and pack component (spares too) identical to the ESF/SES design"),
    ("EV.5.2.4", "No soldered joints in the high current path (BMS sense wires excepted)"),
    ("EV.5.2.5", "Every wire in the container rated for max TS voltage"),
    ("EV.5.3.2", "Maintenance plug features: tool-less, positive locking, keyed, reachable without moving parts"),
    ("EV.5.4.3", "IRs open: no HV outside the container, full galvanic isolation"),
    ("EV.5.5.1.c-g", "MSD visible from behind, operable in 10 s without tools or bodywork, marked 'MSD'; interlocked"),
    ("EV.5.7.3-4", "Voltage Indicator on at >= 60 V, off below 50 V, visible, labelled"),
    ("EV.5.8.1-3", "TSMP location, housing, 4 mm shrouded red jacks marked HV+/HV-"),
    ("EV.7.1", "Covers: no TS contact with the 100 mm x 6 mm probe; moisture protection (IP65 recommended)"),
    ("EV.7.3-7.4", "TS wiring ratings and marking, strain relief, connections and positive locking"),
    ("EV.7.5.1-5.4", "TS/GLV galvanic separation; only the allowed GLV parts in the container"),
    ("EV.7.5.6, 7.5.8", "Spacing clearly defined, restrained, shown on team-built boards"),
    ("EV.7.6.6", "Reduced-ampacity conductors over 150 mm fused within 150 mm of the source"),
    ("EV.8.3.4-7", "BMS fault detection, SDC opening, BMS light"),
    ("EV.8.5.7", "Temperature sensor isolation (sensor-cell or in the sensing circuit)"),
]


def check(design: Design) -> list[Result]:
    """Run every check; MANUAL rules are not included."""
    out = []
    for r in CHECKS:
        status, reason = r.fn(design)
        out.append(Result(r.number, status, reason, r.fn.__name__))
    return out


def legal(results: list[Result]) -> bool:
    """No check failed (reviews are open questions, not violations)."""
    return not any(r.status == FAIL for r in results)


def summary(results: list[Result]) -> str:
    n = {s: sum(r.status == s for r in results) for s in (PASS, FAIL, REVIEW)}
    return f"{n[PASS]} pass, {n[FAIL]} fail, {n[REVIEW]} review, {len(MANUAL)} manual"


def digest() -> str:
    """The RULES.md table; `python -m kmslap.accumulator.rules` rewrites it below the marker."""
    rows = ["| Rule | Requirement (paraphrased) | Check |", "|---|---|---|"]
    rows += [f"| {r.number} | {r.summary} | `{r.fn.__name__}` |" for r in CHECKS]
    rows += [f"| {n} | {s} | manual |" for n, s in MANUAL]
    return "\n".join(rows)


if __name__ == "__main__":
    from pathlib import Path
    path = Path(__file__).with_name("RULES.md")
    head, sep, _ = path.read_text().partition("<!-- digest -->")
    path.write_text(head + sep + "\n" + digest() + "\n")
