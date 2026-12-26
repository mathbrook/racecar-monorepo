"""FSAE 2027 (V1.0) chassis, cockpit and driver rules as checks over a
`packaging.Design` (the frame, the driver template, the components).

Same shape as kmslap.accumulator.rules: each check is `(Design) -> (status, reason)`,
registered with `@rule(number, summary)`, the summary a one-line paraphrase (SAE
copyright: no verbatim text). PASS / FAIL when the design decides it, REVIEW when an input
is missing or the rule needs judgement; MANUAL lists what can't be checked from geometry
(SES documentation, fasteners, inspection). RULES.md is the digest and the readings taken.

Frame-agnostic where the rules are: the hoop, driver, cockpit, attenuator, wheel and
packaging checks read features (hoop tops, side impact heights, named chains and bays)
that a monocoque description can fill as well; the tube-size and triangulation checks
(F.3, F.5.2, F.6) apply to `construction == "tube_frame"` and return REVIEW otherwise
(monocoque Equivalence goes through F.7 and the SES, #497).
"""
from __future__ import annotations

import math
from dataclasses import dataclass
from typing import Callable

import numpy as np

from kmslap.chassis import driver as drv
from kmslap.chassis import frame as fr
from kmslap.chassis.geom import (
    angle_deg,
    convex_poly_sweep_dist,
    hull_contains,
    line_point_dist_2d,
    polygon_seg_dist,
    seg_box_dist,
)

PASS, FAIL, REVIEW = "pass", "fail", "review"

# F.3.4.1 minimums: (I mm^4, A mm^2, OD or square side mm, wall mm)
SIZES = {"A": (11320, 173, 25.0, 2.0), "B": (8509, 114, 25.0, 1.2), "C": (6695, 91, 25.0, 1.2),
         "D": (18015, 126, 35.0, 1.2)}
WHEELBASE_MIN = 1525.0          # V.1.2
TRACK_RATIO_MIN = 0.75          # V.1.3.2
LOWER_SIS_GROUND_MAX = 90.0     # V.1.4.2 (should: 75)
LOWER_SIS_GROUND_SHOULD = 75.0
WHEEL_DIA_MIN = 203.2           # V.4.1
TILT_DEG = 60.0                 # IN.11.2.2
KEEPOUT = 75.0                  # V.1.1.c
SIS_ZONE = (290.0, 345.0)       # F.6.4.4.b, F.11.3.2
HELMET_CLEAR = 50.0             # F.5.6.4
FH_TO_WHEEL_MAX = 250.0         # F.5.7.5
MH_BRACE_DROP_MAX = 160.0       # F.5.9.4
MH_BRACE_ANGLE_MIN = 30.0       # F.5.9.5
FH_BRACE_DROP_MAX = 50.0        # F.6.3.4
MH_INNER_WIDTH_MIN = 380.0      # F.5.8.4
BEND_RADIUS_OD = 3.0            # F.5.2.1
PEDAL_CLEAR = 25.0              # F.8.6.3
IA_BOTTOM_MAX = 175.0           # F.8.5.6
FB_PROFILE_MAX = (400.0, 350.0) # F.8.4.3
OPENING_DROP = 25.0             # T.1.1.2.a
OPENING_ABOVE_FLOOR = 320.0     # T.1.1.2.b
PEDAL_TEMPLATE_BEHIND = 100.0   # T.1.2.2.b
SHOULDER_BELT = (-20.0, 10.0)   # T.2.6.1, deg (negative: below horizontal)
SHOULDER_SPACING = (175.0, 235.0)   # T.2.6.2
LAP_ANGLE = {False: (45.0, 65.0), True: (60.0, 80.0)}   # T.2.5.4.a / T.2.5.5 by reclined
HEAD_RESTRAINT_GAP = 25.0       # T.2.8.6.a, T.2.8.4.b
FIREWALL_LOS_ABOVE_HELMET_BOTTOM = 100.0   # T.1.8.2
TS_SIDE_PROTECTION_Z = 350.0    # F.11.2.4
REAR_BULKHEAD_NEAR = 100.0      # F.11.3.1
PACK_CLEARANCE = 25.0           # F.11.4.2 (should)
STEERING_FH_MAX_DEG = 20.0      # F.5.7.6
FH_LEAN_BRACE_DEG = 10.0        # F.6.3.5
MH_LEAN_DEG = 10.0              # F.5.8.3

# T.1.1 cockpit opening template (plan view; front edge at x = 0, extending aft): 600 long,
# 400 wide at the front, 550 at 100 mm from the rear, 350 at the rear.
OPENING_TEMPLATE = [(0, 200), (-500, 275), (-600, 175), (-600, -175), (-500, -275), (0, -200)]
# T.1.2 internal cross section template (y, z about its centre): 350 x 350, 50 mm chamfers
# (the R50 notches at top and bottom centre only remove material, so the octagon is what
# must pass), 7 mm thick.
SECTION_TEMPLATE = [(125, 175), (175, 125), (175, -125), (125, -175), (-125, -175), (-175, -125),
                    (-175, 125), (-125, 175)]
SECTION_THICKNESS = 7.0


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


def _tube(d) -> bool:
    return d.construction == "tube_frame"


def _not_tube(what):
    return REVIEW, f"not a tube frame: {what} by F.7 / SES Equivalence (#497)"


def _f(x):
    return f"{x:.0f}"


def _sides():
    return ("L", "R")


def _collinear(f: fr.Frame, chain, tol=1.0) -> bool:
    a, b = f.p(chain[0]), f.p(chain[-1])
    from kmslap.chassis.geom import seg_point_dist
    return all(seg_point_dist(a, b, f.p(n)) <= tol for n in chain[1:-1])


def _chain_members(f: fr.Frame, chain):
    out = []
    for a, b in zip(chain, chain[1:]):
        m = f.between(a, b)
        if m is None:
            return None
        out.append(m)
    return out


def _side_view_angle_from_vertical(p, q) -> float:
    dx, dz = q[0] - p[0], q[2] - p[2]
    return math.degrees(math.atan2(abs(dx), abs(dz)))


def tube_shortfalls(tube: fr.Tube, size: str) -> list[str]:
    I, A, od, wall = SIZES[size]
    out = []
    if tube.inertia < I - 0.5:
        out.append(f"I {tube.inertia:.0f} < {I}")
    if tube.area < A - 0.5:
        out.append(f"A {tube.area:.0f} < {A}")
    if tube.od < od - 1e-6:
        out.append(f"OD {tube.od:g} < {od:g}")
    if tube.wall < wall - 1e-6:
        out.append(f"wall {tube.wall:g} < {wall:g}")
    return out


def _required_size(d, m: fr.Member) -> str:
    roles = list(m.roles)
    if "rear_impact" in roles and not _pack_near_rear_bulkhead(d):
        roles = [r for r in roles if r != "rear_impact"] or ["component_protection"]
    return fr.size_for(roles)


def _pack_near_rear_bulkhead(d) -> bool:
    pk = d.comp("accumulator")
    return pk.lo[0] - (d.lay.x_rb + d.params.tubes["B"].r) <= REAR_BULKHEAD_NEAR


# ---- V: vehicle configuration --------------------------------------------------------------

@rule("V.1.2", "Wheelbase at least 1525 mm")
def wheelbase(d):
    wb = d.params.wheelbase
    return (PASS if wb >= WHEELBASE_MIN else FAIL), f"wheelbase {wb:.0f} mm (min 1525)"


@rule("V.1.3.2", "Smaller track at least 75% of the larger")
def track_ratio(d):
    tf, tr = d.params.track_front, d.params.track_rear
    r = min(tf, tr) / max(tf, tr)
    return (PASS if r >= TRACK_RATIO_MIN else FAIL), f"tracks {tf:.0f}/{tr:.0f} mm, ratio {r:.3f} (min 0.75)"


@rule("V.1.3.1/IN.11.2.2", "Track and CG keep the car from rolling on the 60 deg tilt table (tallest driver)")
def tilt(d):
    from kmslap.chassis.packaging import mass_properties
    mp = mass_properties(d)
    p = d.params
    fwt = mp["front_weight"]
    half = (fwt * p.track_front + (1 - fwt) * p.track_rear) / 2
    h = mp["cg"][2]
    ang = math.degrees(math.atan2(half, h))
    s = PASS if ang > TILT_DEG else FAIL
    return s, f"CG {h:.0f} mm high, effective half track {half:.0f} mm: rolls at {ang:.1f} deg (> 60; rigid, " \
              "tire and spring compliance ignored)"


@rule("V.1.4.2", "Lowest point of the lower Side Impact Structure at most 90 mm above the ground (should 75)")
def ground_clearance(d):
    z = d.params.ground_clearance
    if z > LOWER_SIS_GROUND_MAX:
        return FAIL, f"{z:.0f} mm > 90"
    note = " (above the 75 mm 'should')" if z > LOWER_SIS_GROUND_SHOULD else ""
    return PASS, f"{z:.0f} mm{note}"


@rule("V.4.1", "Wheels at least 203.2 mm (8 in) diameter")
def wheel_size(d):
    r = d.params.rim_diameter
    return (PASS if r >= WHEEL_DIA_MIN else FAIL), f"rim {r:.0f} mm ({r / 25.4:.0f} in)"


@rule("V.1.1.c", "Nothing in the keep-out zones 75 mm ahead of and behind each tire, between its planes")
def keepout(d):
    bad = []
    f = d.frame
    pts = list(f.nodes.items())
    for m in f.members:                     # sample the tubes too
        for t in np.linspace(0, 1, 9):
            pts.append((m.name, f.p(m.a) + t * (f.p(m.b) - f.p(m.a))))
    comps = [c for c in d.components if c.kind not in ("wheel",) and c.name not in
             ("suspension_links", "bodywork_floor_firewall", "aero", "wiring")]
    for w in d.wheels():
        x0, x1 = w.lo[0] - KEEPOUT, w.hi[0] + KEEPOUT
        y0, y1 = w.lo[1], w.hi[1]
        for name, q in pts:
            if x0 <= q[0] <= x1 and y0 <= q[1] <= y1 and not (w.lo[0] <= q[0] <= w.hi[0]):
                bad.append(f"{name} at {w.name}")
        for c in comps:
            if c.hi[1] >= y0 and c.lo[1] <= y1 and c.hi[0] >= x0 and c.lo[0] <= x1:
                bad.append(f"{c.name} at {w.name}")
    if bad:
        return FAIL, "in a keep-out zone: " + ", ".join(sorted(set(bad))[:6])
    return PASS, "frame and packaged parts clear of the four keep-out zones (suspension links: #495)"


# ---- F.3 tubes -----------------------------------------------------------------------------

@rule("F.3.2.1/F.3.4.1", "Each Primary Structure tube meets the size its role requires (I, A, OD, wall)")
def tube_sizes(d):
    if not _tube(d):
        return _not_tube("tube sizes")
    bad = []
    for m in d.frame.primary():
        size = _required_size(d, m)
        short = tube_shortfalls(m.tube, size)
        if short:
            bad.append(f"{m.name} ({'/'.join(m.roles)}, size {size}): {', '.join(short)}")
    if bad:
        return FAIL, "; ".join(bad[:4]) + (f" (+{len(bad) - 4})" if len(bad) > 4 else "")
    n = len(d.frame.primary())
    return PASS, f"{n} primary members meet their F.3.4.1 sizes"


@rule("F.3.2.1/F.3.5", "Aluminium tubing only where the table permits (never main hoop, its bracing, shoulder bar)")
def aluminium(d):
    bad = [m.name for m in d.frame.members if m.tube.material == "aluminum"
           and not all(fr.ROLES[r][2] for r in m.roles)]
    al = [m for m in d.frame.members if m.tube.material == "aluminum"]
    if bad:
        return FAIL, "aluminium where steel is required: " + ", ".join(bad[:5])
    if al:
        return REVIEW, f"{len(al)} aluminium members: F.3.5.2 SES documentation and >= 2/3 mm walls (F.3.5.3)"
    return PASS, "all steel"


# ---- F.5 chassis -------------------------------------------------------------------------

@rule("F.5.2.1", "Bend radius at the centreline at least 3 x tube OD")
def bend_radius(d):
    if not _tube(d):
        return _not_tube("bends")
    r = d.params.hoop_bend_radius
    od = max(m.tube.od for m in d.frame.with_role("main_hoop") + d.frame.with_role("front_hoop"))
    return (PASS if r >= BEND_RADIUS_OD * od else FAIL), f"hoop bend radius {r:.0f} mm vs 3 x {od:g} = {3 * od:.0f}"


@rule("F.5.2.3", "Bent primary tubes (other than the hoops) supported at the bend by a same-size tube to a node, "
                 "within 30 deg of the bend's plane")
def bent_support(d):
    if not _tube(d):
        return _not_tube("bent members")
    f = d.frame
    bad, seen = [], 0
    skip = ("front_hoop", "main_hoop", "front_bulkhead")
    for name, chain in f.chains.items():
        if name in skip or len(chain) < 3 or _collinear(f, chain):
            continue
        ms = _chain_members(f, chain)
        if ms is None:
            continue
        for i in range(1, len(chain) - 1):
            a, b, c = f.p(chain[i - 1]), f.p(chain[i]), f.p(chain[i + 1])
            if angle_deg(b - a, c - b) < 1.0:
                continue
            seen += 1
            normal = np.cross(b - a, c - b)
            ok = False
            for m in f.at(chain[i]):
                if m in ms:
                    continue
                other = f.p(m.b if m.a == chain[i] else m.a)
                tilt = 90 - angle_deg(other - b, normal) if np.linalg.norm(normal) > 0 else 0
                big = max(ms, key=lambda q: q.tube.inertia).tube
                if abs(tilt) <= 30 and m.tube.od >= big.od - 1e-6 and m.tube.wall >= big.wall - 1e-6:
                    ok = True
            if not ok:
                bad.append(f"{name} at {chain[i]}")
    if bad:
        return FAIL, "bend without a qualifying support: " + ", ".join(bad)
    return PASS, f"{seen} bends in non-hoop chains, each supported" if seen else "no bent non-hoop members"


@rule("F.5.6.1", "A Main Hoop and a Front Hoop")
def hoops_exist(d):
    f = d.frame
    ok = bool(f.with_role("main_hoop")) and bool(f.with_role("front_hoop"))
    return (PASS if ok else FAIL), "both hoops present" if ok else "a hoop is missing"


@rule("F.5.6.3", "Roll hoop bends below the braces (front and side view) triangulated at a side-view node")
def hoop_bends(d):
    if not _tube(d):
        return _not_tube("hoop bends")
    f = d.frame
    bad = []
    for hoop, brace in (("front_hoop", "fh_brace"), ("main_hoop", "mh_brace")):
        chain = f.chains[hoop]
        for side in _sides():
            z_brace = f.p(f.chains[f"{brace}_{side}"][0])[2]
            for i in range(1, len(chain) - 1):
                n = chain[i]
                if not n.endswith(side) or f.p(n)[2] >= z_brace - 1:
                    continue
                a, b, c = f.p(chain[i - 1]), f.p(n), f.p(chain[i + 1])
                if angle_deg(b - a, c - b) < 1.0:
                    continue
                others = [m for m in f.at(n) if m.piece != hoop]
                if not others:
                    bad.append(n)
    return (FAIL, "untriangulated bends: " + ", ".join(bad)) if bad else \
        (PASS, "every hoop bend below its braces has a frame member at the node")


@rule("F.5.6.4.a", "Helmet of the 95th-percentile template >= 50 mm below the main hoop top - front hoop top line")
def helmet_hoops(d):
    L, t = d.lay, d.template
    dist = -line_point_dist_2d((L.x_mh, L.mh_top), (L.x_fh, L.fh_top), t.head) - drv.HEAD_D / 2
    return (PASS if dist >= HELMET_CLEAR else FAIL), f"helmet {dist:.0f} mm from the hoop line (min 50)"


@rule("F.5.6.4.b-c", "Helmet >= 50 mm from the main hoop top - rear brace foot line; not behind the main hoop if "
                     "the braces go forward")
def helmet_braces(d):
    f, L, t = d.frame, d.lay, d.template
    foot = f.p(f.chains["mh_brace_L"][-1])
    top = (L.x_mh, L.mh_top)
    if foot[0] < L.x_mh:            # rearward braces
        dist = abs(line_point_dist_2d(top, (foot[0], foot[2]), t.head)) - drv.HEAD_D / 2
        return (PASS if dist >= HELMET_CLEAR else FAIL), f"braces rearward; helmet {dist:.0f} mm from the brace line"
    rear = L.x_mh - d.params.tubes["A"].r
    ok = t.helmet_back_x >= rear
    return (PASS if ok else FAIL), f"braces forward; helmet back {t.helmet_back_x:.0f} vs hoop rear face {rear:.0f}"


@rule("F.5.6.6", "Template: hip circle centre >= 915 mm from the rearmost pedal face (pedals forward, seat back)")
def hip_to_pedal(d):
    dist = d.lay.pedal_x - d.template.hip[0]
    return (PASS if dist >= drv.HIP_TO_PEDAL_MIN else FAIL), f"{dist:.0f} mm (min 915)"


@rule("F.5.7.3/F.5.8.2", "Each hoop runs from the lowest frame member on one side, up, over and down the other")
def hoops_to_bottom(d):
    f = d.frame
    bad = []
    for hoop in ("front_hoop", "main_hoop"):
        ch = f.chains[hoop]
        x = f.p(ch[0])[0]
        local_low = min(f.p(n)[2] for n in f.nodes if abs(f.p(n)[0] - x) < 30)
        for end in (ch[0], ch[-1]):
            if f.p(end)[2] > local_low + 1:
                bad.append(end)
    return (FAIL, "hoop ends above the lowest member: " + ", ".join(bad)) if bad else \
        (PASS, "both hoops start and end at the bottom rails")


@rule("F.5.7.4/T.1.4.4", "Front hoop top no lower than the steering wheel top (and every control) in any position")
def fh_above_wheel(d):
    sw = d.comp("steering_wheel")
    tops = {c.name: c.hi[2] for c in d.components if c.kind == "control"}
    worst = max(tops, key=tops.get)
    ok = d.lay.fh_top >= tops[worst]
    return (PASS if ok else FAIL), f"front hoop top {d.lay.fh_top:.0f}, highest control {worst} {tops[worst]:.0f} " \
                                   f"(wheel {sw.hi[2]:.0f})"


@rule("F.5.7.5", "Front hoop rear surface at most 250 mm ahead of the steering wheel rim's front (straight ahead)")
def fh_to_wheel(d):
    gap = d.lay.x_fh - d.params.tubes["A"].r - d.lay.sw_front
    return (PASS if 0 <= gap <= FH_TO_WHEEL_MAX else FAIL), f"{gap:.0f} mm (max 250)"


@rule("F.5.7.6/F.6.3.5", "Front hoop above the upper SIS < 20 deg from vertical; > 10 deg rearward needs rear braces")
def fh_incline(d):
    f = d.frame
    ch = f.chains["front_hoop"]
    sis = f.p("fh_sis_L")
    worst = max(_side_view_angle_from_vertical(sis, f.p(n)) for n in ch if f.p(n)[2] > sis[2] + 1 and n.endswith("L"))
    lean_back = f.p("fh_top_L")[0] < sis[0] - 1
    if worst >= STEERING_FH_MAX_DEG:
        return FAIL, f"{worst:.1f} deg from vertical (max 20)"
    if lean_back and worst > FH_LEAN_BRACE_DEG:
        return REVIEW, f"leans back {worst:.1f} deg > 10: rearward front hoop braces to a triangulated node required"
    return PASS, f"{worst:.1f} deg from vertical"


@rule("F.5.8.1", "Main hoop: one uncut, continuous, closed-section steel tube of size A")
def mh_single(d):
    if not _tube(d):
        return _not_tube("main hoop")
    ms = d.frame.with_role("main_hoop")
    pieces = {m.piece for m in ms}
    steel = all(m.tube.material == "steel" for m in ms)
    specs = {str(m.tube) for m in ms}
    ok = len(pieces) == 1 and steel and len(specs) == 1
    return (PASS if ok else FAIL), f"{len(pieces)} piece(s), {', '.join(specs)}"


@rule("F.5.8.3", "Main hoop in side view: < 10 deg from vertical above the upper SIS; below, not rearward > 10 deg")
def mh_incline(d):
    f = d.frame
    sis = f.p("mh_sis_L")
    above = max(_side_view_angle_from_vertical(sis, f.p(n)) for n in ("mh_sb_L", "mh_br_L", "mh_top_L"))
    bot = f.p("mh_bot_L")
    below = math.degrees(math.atan2(bot[0] - sis[0], sis[2] - bot[2]))    # + : bottom ahead (top leans back)
    rear_below = max(0.0, -below)
    ok = above < MH_LEAN_DEG and rear_below <= MH_LEAN_DEG
    return (PASS if ok else FAIL), f"above SIS {above:.1f} deg, below SIS {rear_below:.1f} deg rearward"


@rule("F.5.8.4", "Main hoop legs >= 380 mm apart (inside) where they meet the bottom tubes")
def mh_width(d):
    f = d.frame
    w = f.p("mh_bot_L")[1] - f.p("mh_bot_R")[1] - 2 * f.member("main_hoop_0").tube.r
    return (PASS if w >= MH_INNER_WIDTH_MIN else FAIL), f"{w:.0f} mm inside (min 380)"


@rule("F.5.9.2-3", "Two main hoop braces, one per side, on the side the hoop leans toward (either if vertical)")
def mh_braces_dir(d):
    f, L = d.frame, d.lay
    braces = f.with_role("main_hoop_bracing")
    sides = {s for s in _sides() if f"mh_brace_{s}" in f.chains}
    if len(sides) < 2:
        return FAIL, "a brace is missing"
    lean = f.p("mh_top_L")[0] - f.p("mh_bot_L")[0]
    rear = all(f.p(f.chains[f"mh_brace_{s}"][-1])[0] < L.x_mh for s in _sides())
    if abs(lean) > 1 and (lean < 0) != rear:
        return FAIL, f"hoop leans {'back' if lean < 0 else 'forward'} but braces go {'rear' if rear else 'forward'}"
    return PASS, f"{len(braces)} brace member(s), {'rearward' if rear else 'forward'}"


@rule("F.5.9.4", "Main hoop braces attached at most 160 mm below the main hoop's top surface")
def mh_brace_height(d):
    f = d.frame
    drop = max(d.lay.mh_top - f.p(f.chains[f"mh_brace_{s}"][0])[2] for s in _sides())
    return (PASS if drop <= MH_BRACE_DROP_MAX else FAIL), f"{drop:.0f} mm below the top (max 160)"


@rule("F.5.9.5", "Included angle between the main hoop and its braces at least 30 deg")
def mh_brace_angle(d):
    f = d.frame
    angs = []
    for s in _sides():
        a, b = f.chains[f"mh_brace_{s}"][0], f.chains[f"mh_brace_{s}"][-1]
        hoop_dir = f.p(f"mh_top_{s}") - f.p(f"mh_sis_{s}")
        angs.append(angle_deg(hoop_dir, f.p(b) - f.p(a)))
    a = min(min(angs), 180 - max(angs))
    return (PASS if a >= MH_BRACE_ANGLE_MIN else FAIL), f"{a:.1f} deg (min 30)"


@rule("F.5.9.6/F.6.3.6", "Main and front hoop braces straight, without bends")
def braces_straight(d):
    f = d.frame
    bad = [c for c in f.chains if c.startswith(("mh_brace_", "fh_brace_")) and "support" not in c
           and not _collinear(f, f.chains[c])]
    return (FAIL, "bent: " + ", ".join(bad)) if bad else (PASS, "all four braces straight")


@rule("F.5.14", "Steering rack outside (above/below) the Primary Structure protected from frontal impact")
def steering_protection(d):
    rack = d.comp("steering_rack")
    nodes = [d.frame.p(n) for n in d.frame.nodes if not n.startswith("hp_")]
    inside = hull_contains(nodes, rack.corners()).all()
    return (PASS, "rack inside the Primary Structure envelope") if inside else \
        (REVIEW, "rack partly outside the Primary Structure: F.3.2.1.n protection to its vertical limit")


@rule("F.5.15", "A brace or frame tube alongside the driver at neck height needs a tube or plate against the shoulders")
def neck_tube(d):
    f, t = d.frame, d.template
    z0, z1 = t.shoulder[1] + 50, t.head[1] - 100
    x0, x1 = t.head[0] - 150, t.shoulder[0] + 150
    hits = []
    for m in f.members:
        if "main_hoop" in m.roles or "shoulder_harness_bar" in m.roles:
            continue
        a, b = f.p(m.a), f.p(m.b)
        for s in np.linspace(0, 1, 21):
            q = a + s * (b - a)
            if x0 <= q[0] <= x1 and z0 <= q[2] <= z1:
                hits.append(m.name)
                break
    return (REVIEW, "tubes alongside the neck: " + ", ".join(hits)) if hits else \
        (PASS, "no brace or tube alongside the driver at neck height")


# ---- F.6 tube frame specifics ----------------------------------------------------------

def _triangulated(f: fr.Frame, bay) -> tuple[bool, str]:
    """A side bay (boundary nodes in order) is triangulated (F.1.17) when its edges are
    members and it has k - 3 diagonals, k counting its corners and every boundary node
    where another structural tube meets it (segments between such nodes must form
    triangles). Nodes that only carry a bracket (suspension pickups) don't count."""
    n = len(bay)
    for i in range(n):
        if f.between(bay[i], bay[(i + 1) % n]) is None:
            return False, f"edge {bay[i]}-{bay[(i + 1) % n]} missing"
    edges = {frozenset((bay[i], bay[(i + 1) % n])) for i in range(n)}
    # a diagonal is a piece (a member, or one split by pickup nodes) with both ends on the bay
    ends: dict = {}
    for m in f.members:
        for node in (m.a, m.b):
            ends.setdefault(m.piece, {}).setdefault(node, 0)
            ends[m.piece][node] += 1
    diag = []
    for piece, deg in ends.items():
        tips = [k for k, v in deg.items() if v == 1]
        on_edge = all(frozenset((m.a, m.b)) in edges for m in f.members if m.piece == piece)
        if len(tips) == 2 and all(t in bay for t in tips) and frozenset(tips) not in edges and not on_edge \
                and all(k in bay or k.startswith("hp_") for k in deg):
            diag.append(piece)
    k = 0
    for i in range(n):
        a, b, c = f.p(bay[i - 1]), f.p(bay[i]), f.p(bay[(i + 1) % n])
        corner = angle_deg(b - a, c - b) > 1.0
        joined = any((m.a not in bay or m.b not in bay) and not m.name.startswith("stub_") for m in f.at(bay[i]))
        k += corner or joined
    need = k - 3
    if len(diag) < need:
        return False, f"{len(diag)} diagonals, {need} needed (quadrilateral opening)"
    return True, f"{len(diag)} diagonals"


@rule("F.6.1/F.6.2.1", "Front bulkhead of closed-section size-B tube; its supports size C")
def fb_present(d):
    if not _tube(d):
        return _not_tube("front bulkhead")
    f = d.frame
    fb = f.with_role("front_bulkhead")
    return (PASS, f"{len(fb)} bulkhead members, {len(f.with_role('front_bulkhead_support'))} support members") if fb \
        else (FAIL, "no front bulkhead")


@rule("F.6.2.3", "Bulkhead supported back to the upper and lower SIS at the front hoop: upper, lower and a "
                 "triangulating diagonal per side; upper within 50 mm of the bulkhead top, <= 50 mm below the SIS top")
def fb_support(d):
    if not _tube(d):
        return _not_tube("bulkhead supports")
    f, p = d.frame, d.params
    sis_top = d.lay.z_sis + p.tubes["B"].r
    out = []
    for s in _sides():
        up, lo = f.chains[f"fb_support_upper_{s}"], f.chains[f"fb_support_lower_{s}"]
        if _chain_members(f, up) is None or _chain_members(f, lo) is None:
            return FAIL, f"{s}: upper or lower support missing"
        fb_top = max(f.p(n)[2] for n in f.chains["front_bulkhead"]) + p.tubes["B"].r
        top_gap = fb_top - (f.p(up[0])[2] + f.member(_chain_members(f, up)[0].name).tube.r)
        at_fh = f.p(up[-1])[2]
        below = sis_top - at_fh
        if top_gap > 50:
            return FAIL, f"{s}: upper support {top_gap:.0f} mm below the bulkhead top (max 50)"
        if below > 50:
            return FAIL, f"{s}: upper support meets the front hoop {below:.0f} mm below the SIS top (max 50)"
        if f.p(lo[0])[2] > min(f.p(n)[2] for n in f.chains["front_bulkhead"]) + 1 or \
                f.p(lo[-1])[2] > f.p(f.chains["front_hoop"][0])[2] + 1:
            return FAIL, f"{s}: lower support not at the bulkhead / front hoop bases"
        for bay in (b for b in f.bays if b.startswith("fb_support") and b.endswith(s)):
            ok, why = _triangulated(f, f.bays[bay])
            if not ok:
                return FAIL, f"{bay}: {why}"
        out.append(at_fh - sis_top)
    above = max(out)
    if above > 100:
        return REVIEW, f"upper support {above:.0f} mm above the SIS top (> 100: F.6.2.3.b load path to the main hoop)"
    return PASS, f"three-member supports, triangulated; upper meets the front hoop {above:+.0f} mm from the SIS top " \
                 "(centreline; <= 100)"


@rule("F.6.3.2-4", "Two forward front hoop braces to the bulkhead or a triangulated node, <= 50 mm below the hoop top")
def fh_braces(d):
    f = d.frame
    drops = []
    for s in _sides():
        ch = f.chains.get(f"fh_brace_{s}")
        if not ch:
            return FAIL, f"{s} brace missing"
        if ch[-1] not in f.chains["front_bulkhead"]:
            return REVIEW, f"{s} brace ends at {ch[-1]}: show it is a triangulated node"
        drops.append(d.lay.fh_top - (f.p(ch[0])[2] + f.member(_chain_members(f, ch)[0].name).tube.r))
    dmax = max(drops)
    return (PASS if dmax <= FH_BRACE_DROP_MAX else FAIL), f"braces to the bulkhead, top of brace {dmax:.0f} mm below " \
                                                          "the hoop top (max 50)"


@rule("F.6.4.3-6", "Side impact: >= 3 tubes per side; upper joins the hoops with its top edge 290-345 mm above the "
                   "lower SIS's lowest bottom; lower joins the hoop bottoms; diagonals fully triangulate")
def side_impact(d):
    if not _tube(d):
        return _not_tube("side impact structure")
    f, p = d.frame, d.params
    low = p.ground_clearance
    for s in _sides():
        up, lo = f.chains[f"upper_sis_{s}"], f.chains[f"lower_sis_{s}"]
        if not (up[0].startswith("fh") and up[-1].startswith("mh") and lo[0].startswith("fh_bot")
                and lo[-1].startswith("mh_bot")):
            return FAIL, f"{s}: SIS members don't join the hoops"
        ms = _chain_members(f, up)
        tops = [f.p(n)[2] + ms[0].tube.r - low for n in up]
        if min(tops) < SIS_ZONE[0] or max(tops) > SIS_ZONE[1]:
            return FAIL, f"{s}: upper SIS top edge {min(tops):.0f}-{max(tops):.0f} mm (zone 290-345)"
        ok, why = _triangulated(f, f.bays[f"side_impact_{s}"])
        if not ok:
            return FAIL, f"side_impact_{s}: {why}"
        if not _collinear(f, up):
            return REVIEW, f"{s}: upper SIS bent: size D (F.3.2.1.f) and F.5.2.3"
    n = len([m for m in f.with_role("side_impact") if m.name.endswith("_L")])
    return PASS, f"{n} SIS members per side, upper top edge {min(tops):.0f} mm, bays triangulated"


@rule("F.6.5.1-2", "Shoulder harness bar: one uncut size-A steel tube on the main hoop both sides; bent bars braced "
                   ">= 30 deg")
def shoulder_bar(d):
    if not _tube(d):
        return _not_tube("shoulder harness bar")
    f = d.frame
    ch = f.chains["shoulder_bar"]
    ms = _chain_members(f, ch)
    if not ms or not all(n.startswith("mh_") for n in (ch[0], ch[-1])):
        return FAIL, "missing or not on the main hoop"
    if len({m.piece for m in ms}) != 1:
        return FAIL, "more than one piece"
    if not _collinear(f, ch):
        return REVIEW, "bent: bracing (size C) at the bends, >= 30 deg in side view"
    return PASS, f"straight, {ms[0].tube}"


@rule("F.6.6.2", "Main hoop brace feet supported back to the main hoop's upper and lower SIS nodes, triangulated")
def mh_brace_support(d):
    if not _tube(d):
        return _not_tube("brace supports")
    f = d.frame
    for s in _sides():
        up, lo = f.chains[f"mh_brace_support_upper_{s}"], f.chains[f"mh_brace_support_lower_{s}"]
        foot = f.chains[f"mh_brace_{s}"][-1]
        if up[0] != foot or lo[0] != foot or _chain_members(f, up) is None or _chain_members(f, lo) is None:
            return FAIL, f"{s}: support chain missing"
        if not up[-1].startswith("mh_sis") or not lo[-1].startswith("mh_bot"):
            return FAIL, f"{s}: supports end at {up[-1]}, {lo[-1]}"
        ok, why = _triangulated(f, f.bays[f"mh_brace_support_{s}"])
        if not ok:
            return FAIL, f"{s}: {why}"
    return PASS, "upper to the SIS node, lower to the bottom node, triangulated (lower path bent: see F.5.2.3)"


# ---- F.8 front protection ---------------------------------------------------------------

@rule("F.8.1.1/F.8.2.1", "Impact attenuator ahead of the bulkhead on an anti-intrusion plate (1.5 mm steel, 4 mm Al)")
def aip(d):
    ia = d.ia
    need = {"steel": 1.5, "aluminum": 4.0}.get(ia.aip_material)
    if need is None:
        return REVIEW, f"{ia.aip_material} AIP: F.8.3 composite tests"
    return (PASS if ia.aip_thickness >= need else FAIL), f"{ia.aip_thickness:g} mm {ia.aip_material} (min {need:g})"


@rule("F.8.2.2", "AIP profile covers the bulkhead (tube centrelines if welded, outside if bolted/bonded)")
def aip_profile(d):
    p, ia = d.params, d.ia
    rB = p.tubes["B"].r
    w, h = ia.aip_size if ia.aip_size[0] else (2 * p.fb_hw + 2 * rB, p.fb_top - p.fb_bottom + 2 * rB)
    need = (2 * p.fb_hw, p.fb_top - p.fb_bottom) if ia.aip_attachment == "welded" else \
        (2 * p.fb_hw + 2 * rB, p.fb_top - p.fb_bottom + 2 * rB)
    ok = w >= need[0] - 0.5 and h >= need[1] - 0.5
    return (PASS if ok else FAIL), f"{w:.0f} x {h:.0f} vs {need[0]:.0f} x {need[1]:.0f} ({ia.aip_attachment})"


@rule("F.8.4.2", "Custom IA: >= 200 long, >= 100 high x 200 wide for 200 mm ahead of the bulkhead")
def ia_size(d):
    ia = d.ia
    if ia.kind != "custom":
        return PASS, f"{ia.kind.replace('_', ' ')} (approved, F.8.4.1)"
    ok = ia.length >= 200 and ia.height >= 100 and ia.width >= 200
    return (PASS if ok else FAIL), f"{ia.length:.0f} L x {ia.width:.0f} W x {ia.height:.0f} H"


@rule("F.8.4.3", "Bulkhead outside > 400 x 350 or Standard Honeycomb IA: diagonal / X-brace (size C) or AIP test")
def fb_diagonal(d):
    p = d.params
    rB = p.tubes["B"].r
    w, h = 2 * p.fb_hw + 2 * rB, p.fb_top - p.fb_bottom + 2 * rB
    needed = w > FB_PROFILE_MAX[0] or h > FB_PROFILE_MAX[1] or d.ia.kind == "standard_honeycomb"
    has = bool(d.frame.with_role("front_bulkhead_brace"))
    if not needed:
        return PASS, f"bulkhead {w:.0f} x {h:.0f}: not required"
    if has:
        short = [s for m in d.frame.with_role("front_bulkhead_brace") for s in tube_shortfalls(m.tube, "C")]
        return (FAIL, "brace undersize: " + ", ".join(short)) if short else \
            (PASS, f"bulkhead {w:.0f} x {h:.0f}{', honeycomb IA' if d.ia.kind == 'standard_honeycomb' else ''}: "
                   "diagonal fitted (30 kN end attachments: SES)")
    return FAIL, f"bulkhead {w:.0f} x {h:.0f}: diagonal / X-brace required (or F.8.8.6-7 test)"


@rule("F.8.5.6-7", "IA bottom leading edge <= 175 mm above the lower SIS's lowest point; IA centred on the bulkhead")
def ia_position(d):
    ia = d.ia
    rel = ia.bottom_z - d.params.ground_clearance
    ok = rel <= IA_BOTTOM_MAX and abs(ia.centre_y) < 1
    return (PASS if ok else FAIL), f"bottom {rel:.0f} mm above the lower SIS bottom (max 175), y {ia.centre_y:.0f}"


@rule("F.8.6.3", "Pedal box at full travel >= 25 mm from the AIP rear face and the bulkhead")
def pedal_clearance(d):
    gap = d.lay.x_fb - d.params.tubes["B"].r - d.lay.pedal_front
    return (PASS if gap >= PEDAL_CLEAR else FAIL), f"{gap:.0f} mm (min 25)"


# ---- F.11 tractive system ----------------------------------------------------------------

def _primary_nodes(d):
    f = d.frame
    names = {n for m in f.primary() for n in (m.a, m.b)}
    return [f.p(n) for n in names]


@rule("F.11.1.1", "Every tractive battery pack inside the Primary Structure")
def pack_in_primary(d):
    pk = d.comp("accumulator")
    inside = hull_contains(_primary_nodes(d), pk.corners())
    return (PASS, "pack inside the Primary Structure envelope (convex hull, F.1.11)") if inside.all() else \
        (FAIL, f"{(~inside).sum()} of 8 pack corners outside the Primary Structure envelope")


@rule("F.11.1.3", "Packs, motors (inboard) and motor controllers mounted below the shoulder belt mount")
def ts_below_shoulder(d):
    z = d.params.shoulder_bar_height
    bad = [c.name for c in d.components if c.inboard_ts and c.hi[2] > z]
    return (FAIL, "above the shoulder bar: " + ", ".join(bad)) if bad else \
        (PASS, f"inboard TS parts top {max(c.hi[2] for c in d.components if c.inboard_ts):.0f} < shoulder bar {z:.0f}")


@rule("F.11.1.4", "Inboard Tractive System parts in the Rollover Protection Envelope (or F.5.16 protection)")
def ts_in_rollover(d):
    bad = [c.name for c in d.components if c.inboard_ts and not hull_contains(_primary_nodes(d), c.corners()).all()]
    return (REVIEW, "outside the envelope, needs F.5.16 structure: " + ", ".join(bad)) if bad else \
        (PASS, "all inboard TS parts inside the envelope (hull of the Primary Structure)")


@rule("F.11.2.1-3", "Pack side protection Equivalent to the SIS up to min(upper SIS height, pack top); not the container")
def pack_side(d):
    """The side structure beside the pack: the side impact structure when the pack is
    between the hoops (behind the seat, rev 2), else the rear bay's rails (rev 1)."""
    f, p = d.frame, d.params
    pk = d.comp("accumulator")
    need = min(d.lay.z_sis + p.tubes["B"].r, pk.hi[2])
    in_sis = d.lay.x_mh <= pk.lo[0] and pk.hi[0] <= d.lay.x_fh
    for s in _sides():
        if in_sis:
            up, lo = f.chains[f"upper_sis_{s}"], f.chains[f"lower_sis_{s}"]
            where = "side impact structure"
        else:
            up, lo = f.chains[f"rear_upper_{s}"], f.chains[f"rear_lower_{s}"]
            where = "rear bay"
        ms = _chain_members(f, up) + _chain_members(f, lo)
        bay_nodes = set(up) | set(lo)
        role = "side_impact" if in_sis else "battery_protection"
        diag = [m for m in f.with_role(role) if m.a in bay_nodes and m.b in bay_nodes and m not in ms]
        if any(tube_shortfalls(m.tube, "B") for m in ms + diag):
            return FAIL, f"{s}: {where} tubes below size B"
        if not diag:
            return FAIL, f"{s}: no diagonal in the pack side bay"
        span = (min(f.p(n)[0] for n in up), max(f.p(n)[0] for n in up))
        if pk.lo[0] < span[0] or pk.hi[0] > span[1] + p.tubes["A"].r + 1:
            return FAIL, f"{s}: pack extends beyond the side structure"
        top = min(f.p(n)[2] for n in up) + ms[0].tube.r
        if top < need - 0.5:
            return FAIL, f"{s}: side structure top {top:.0f} < {need:.0f}"
    return PASS, f"{where}: size-B upper/lower/diagonals both sides, top {top:.0f} >= {need:.0f}"


@rule("F.11.2.4", "TS parts other than the pack below 350 mm from the ground protected by F.5.16 structure")
def ts_low(d):
    low = [c for c in d.components if c.inboard_ts and c.name != "accumulator" and c.lo[2] < TS_SIDE_PROTECTION_Z]
    if not low:
        return PASS, "no other inboard TS part below 350 mm"
    # F.5.16: triangulated structure of size-C tube around them. The rear box qualifies when
    # its side bays are triangulated, its tubes at least size C, and the parts inside its hull
    f = d.frame
    if _tube(d):
        bays = [b for b in f.bays if b.startswith(("rear_bay", "mh_brace_support"))]
        nodes = {n for b in bays for n in f.bays[b]} | set(f.chains.get("rb_upper", [])) | set(f.chains.get("rb_lower", []))
        tri = bays and all(_triangulated(f, f.bays[b])[0] for b in bays)
        ms = [m for m in f.members if m.a in nodes and m.b in nodes and "non_primary" not in m.roles]
        sized = all(not tube_shortfalls(m.tube, "C") for m in ms)
        inside = [c for c in low if hull_contains([f.p(n) for n in nodes], c.corners()).all()]
        if tri and sized and len(inside) == len(low):
            return PASS, "below 350 mm inside the triangulated size-C rear box (F.5.16): " + ", ".join(c.name for c in low)
    return REVIEW, "below 350 mm, show F.5.16 protection: " + ", ".join(c.name for c in low)


@rule("F.11.3.1-5", "Rear bulkhead protects the TS: SIS-Equivalent within 100 mm of the pack (else F.5.16); top edge in "
                    "the SIS zone; top above bottom; supported back to the SIS at the main hoop; diagonal / X in rear view")
def rear_bulkhead(d):
    f, p = d.frame, d.params
    for k in ("rb_upper", "rb_lower", "rb_diagonal"):
        if _chain_members(f, f.chains.get(k, [])) in (None, []):
            return FAIL, f"{k} missing"
    near = _pack_near_rear_bulkhead(d)
    size = "B" if near else "C"
    short = [m.name for m in f.with_role("rear_impact") if tube_shortfalls(m.tube, size)]
    if short:
        return FAIL, f"size {size} needed ({'<=' if near else '>'} 100 mm from the pack): {', '.join(short)}"
    top = max(f.p(n)[2] for n in f.chains["rb_upper"]) + p.tubes["B"].r - p.ground_clearance
    top_lo = min(f.p(n)[2] for n in f.chains["rb_upper"]) + p.tubes["B"].r - p.ground_clearance
    if top_lo < SIS_ZONE[0] or top > SIS_ZONE[1]:
        return FAIL, f"top edge {top_lo:.0f}-{top:.0f} mm (zone 290-345)"
    xu = [f.p(n)[0] for n in f.chains["rb_upper"]]
    xl = [f.p(n)[0] for n in f.chains["rb_lower"]]
    if min(xu) - p.tubes["B"].r > max(xl) + p.tubes["B"].r or min(xl) - p.tubes["B"].r > max(xu) + p.tubes["B"].r:
        return FAIL, "top and bottom don't overlap in top view (F.11.3.3)"
    for s in _sides():
        if not (f.chains[f"rear_upper_{s}"][0].startswith("mh_sis") and f.chains[f"rear_lower_{s}"][0].startswith("mh_bot")):
            return FAIL, f"{s}: no load path to the SIS at the main hoop"
        for bay in (b for b in f.bays if b.startswith("rear_bay") and b.endswith(f"_{s}")):
            ok, why = _triangulated(f, f.bays[bay])
            if not ok:
                return FAIL, f"{bay}: {why}"
    gap = d.comp("accumulator").lo[0] - (d.lay.x_rb + p.tubes["B"].r)
    return PASS, f"size {size} ({gap:.0f} mm from the pack), top edge {top:.0f} mm, X-braced, triangulated to the hoop"


@rule("F.11.3.6", "Inboard TS parts and mounts forward of the rear bulkhead's rear plane")
def ts_ahead_of_rb(d):
    plane = d.lay.x_rb - d.params.tubes["B"].r
    bad = [c.name for c in d.components if c.inboard_ts and c.lo[0] < plane]
    return (FAIL, "behind the rear bulkhead: " + ", ".join(bad)) if bad else (PASS, f"all ahead of x = {plane:.0f}")


@rule("F.11.4.2", "Pack should have >= 25 mm total clearance to the front, side and rear impact structures")
def pack_clearance(d):
    pk, f = d.comp("accumulator"), d.frame
    worst = math.inf
    for m in f.members:
        if not set(m.roles) & {"battery_protection", "rear_impact", "main_hoop", "side_impact"}:
            continue
        if max(f.p(m.a)[2], f.p(m.b)[2]) < pk.lo[2]:      # floor tubes: the pack sits on them
            continue
        g = seg_box_dist(f.p(m.a), f.p(m.b), pk.lo, pk.hi) - m.tube.r
        worst = min(worst, g)
    return (PASS if worst >= PACK_CLEARANCE else REVIEW), f"closest impact-structure tube {worst:.0f} mm (should >= 25)"


# ---- T.1 cockpit -------------------------------------------------------------------------

def _thick_segments_plan(d, z_min):
    """Plan-view (x, y) pieces of every member whose centre is at or above z_min."""
    f = d.frame
    out = []
    for m in f.members:
        a, b = f.p(m.a), f.p(m.b)
        if max(a[2], b[2]) < z_min:
            continue
        if min(a[2], b[2]) < z_min:         # clip to the part above z_min
            t = (z_min - a[2]) / (b[2] - a[2])
            c = a + t * (b - a)
            a, b = (c, b) if b[2] > a[2] else (a, c)
        out.append((a[:2], b[:2], m.tube.r, m.name))
    return out


@rule("T.1.1", "Cockpit opening template passes down to 25 mm below the SIS top / 320 mm above the cockpit floor")
def cockpit_opening(d):
    f, L, p = d.frame, d.lay, d.params
    sis_top = L.z_sis + p.tubes["B"].r
    floor = min(f.floor_z(x) for x in np.linspace(L.x_mh, L.x_fh, 20))
    z_t = min(sis_top - OPENING_DROP, floor + OPENING_ABOVE_FLOOR)
    obs = [o for o in _thick_segments_plan(d, z_t - 13) if L.x_mh - 30 <= max(o[0][0], o[1][0])
           and min(o[0][0], o[1][0]) <= L.x_fh + 30]
    xs = np.arange(L.x_mh + 600, L.x_fh + 1, 5.0)
    offs = np.column_stack([xs, np.zeros(len(xs))])
    gaps = np.min([convex_poly_sweep_dist(OPENING_TEMPLATE, a, b, offs) - r for a, b, r, _ in obs], axis=0)
    i = int(np.argmax(gaps))
    best = (float(gaps[i]), float(xs[i]))
    if best and best[0] >= 0:
        return PASS, f"passes to z = {z_t:.0f}; best fore-aft position clears the tubes by {best[0]:.0f} mm"
    blk = min(obs, key=lambda o: polygon_seg_dist([(best[1] + u, v) for u, v in OPENING_TEMPLATE], o[0], o[1]) - o[2])
    return FAIL, f"blocked above z = {z_t:.0f} (best position {best[0]:.0f} mm into {blk[3]})"


def _section_obstacles(d, x):
    f = d.frame
    out = []
    half = SECTION_THICKNESS / 2
    for m in f.members:
        a, b = f.p(m.a), f.p(m.b)
        lo, hi = x - half - m.tube.r, x + half + m.tube.r
        if max(a[0], b[0]) < lo or min(a[0], b[0]) > hi:
            continue
        if abs(b[0] - a[0]) < 1e-6:
            pa, pb = a, b
        else:
            t0, t1 = sorted(((lo - a[0]) / (b[0] - a[0]), (hi - a[0]) / (b[0] - a[0])))
            t0, t1 = max(t0, 0), min(t1, 1)
            pa, pb = a + t0 * (b - a), a + t1 * (b - a)
        out.append((pa[1:], pb[1:], m.tube.r, m.name))
    return out


@rule("T.1.2", "Internal cross-section template passes from behind the steering column to 100 mm behind the pedals")
def internal_section(d):
    f, L = d.frame, d.lay
    x_start, x_end = d.column_rear_x, L.pedal_x - PEDAL_TEMPLATE_BEHIND
    zs = np.arange(f.floor_z(x_start) + 150, f.envelope_top(x_start) - 150, 2.0)
    reach = None
    worst = (math.inf, None)
    offs = np.column_stack([np.zeros(len(zs)), zs])
    for x in np.arange(x_start, x_end + 1e-6, 5.0):
        obs = _section_obstacles(d, x)
        floor = f.floor_z(x)
        ceil = f.envelope_top(x)
        feas = (zs - 175 >= floor) & (zs + 175 <= ceil)
        for a, b, r, _ in obs:
            if min(abs(a[0]), abs(b[0])) - r >= 175 and a[0] * b[0] > 0:
                continue                    # wholly beside the template
            feas &= convex_poly_sweep_dist(SECTION_TEMPLATE, a, b, offs) >= r
        if reach is None:
            reach = feas
        else:
            # feasible runs that touch the previous reachable set
            new = np.zeros_like(feas)
            i = 0
            while i < len(zs):
                if feas[i]:
                    j = i
                    while j < len(zs) and feas[j]:
                        j += 1
                    if reach[i:j].any():
                        new[i:j] = True
                    i = j
                else:
                    i += 1
            reach = new
        room = reach.sum() * 2.0
        if room < worst[0]:
            worst = (room, x)
        if not reach.any():
            return FAIL, f"blocked at x = {x:.0f} (floor {floor:.0f}, envelope top {ceil:.0f})"
    return PASS, f"passes x = {x_start:.0f} -> {x_end:.0f}; least vertical play {worst[0]:.0f} mm at x = {worst[1]:.0f}"


@rule("T.1.3.1", "Driver's hips completely inside the Major Structure")
def hips_in_major(d):
    f, L, p = d.frame, d.lay, d.params
    sis_top = L.z_sis + p.tubes["B"].r
    names = {n for m in f.primary() if "main_hoop_bracing" not in m.roles for n in (m.a, m.b)}
    pts = [f.p(n) for n in names if not (n.startswith("mh_") and f.p(n)[2] > sis_top)]
    t = d.template
    hip_hw = 190.0      # ESTIMATE: half hip breadth, the template is 2D
    q = [(t.hip[0] + 100 * math.cos(a), y, t.hip[1] + 100 * math.sin(a))
         for a in np.linspace(0, 2 * math.pi, 16, endpoint=False) for y in (-hip_hw, 0, hip_hw)]
    inside = hull_contains(pts, q)
    return (PASS, "hip circle (x +/-190 mm hip breadth ESTIMATE) inside") if inside.all() else \
        (FAIL, f"{(~inside).sum()} hip points outside the Major Structure")


@rule("T.1.3.2", "Feet and legs ahead of the front hoop not above or outside the structural tubing (side, front view)")
def feet_inside(d):
    L = d.lay
    bad = []
    for cap in d.body.parts:
        if not cap.name.startswith(("foot", "shin")):
            continue
        for s in np.linspace(0, 1, 7):
            q = cap.a + s * (cap.b - cap.a)
            if q[0] <= L.x_fh:
                continue
            obs = _section_obstacles(d, q[0])
            top = max(a[1] + r for a, b, r, _ in obs for a in (a, b)) if obs else -math.inf
            side = max(abs(a[0]) + r for a, b, r, _ in obs for a in (a, b)) if obs else -math.inf
            if q[2] + cap.r > top or abs(q[1]) + cap.r > side:
                bad.append(cap.name)
                break
    return (FAIL, "outside the tubing: " + ", ".join(bad)) if bad else (PASS, "feet and shins below and inside the "
                                                                              "front box tubes")


@rule("T.1.4.3", "Hands operate the controls inside the SIS and the planes through the uppermost SIS members")
def controls_inside(d):
    sw = d.comp("steering_wheel")
    inner = d.params.sis_hw_front - d.params.tubes["B"].r
    ok = sw.hi[1] + 40 <= inner     # 40 mm for the gloved hand on the rim (ESTIMATE)
    return (PASS if ok else FAIL), f"wheel half width {sw.hi[1]:.0f} + 40 hands vs SIS inner {inner:.0f}"


@rule("T.1.5.1", "Seat's lowest point no lower than the top of the lowest structural tube (or SIS tube underneath)")
def seat_low(d):
    z = d.frame.floor_z(d.template.hip[0])
    ok = d.seat_bottom_z >= z - 0.5
    return (PASS if ok else FAIL), f"seat bottom {d.seat_bottom_z:.0f}, tube top {z:.0f}"


@rule("T.1.6/SES", "TS heat sources >= 25 mm air gap from where the driver sits (convection, T.1.6.3.b)")
def heat_gap(d):
    gaps = []
    for c in d.components:
        if c.kind != "ts" or not c.inboard_ts:
            continue
        for cap in d.body.parts:
            gaps.append((seg_box_dist(cap.a, cap.b, c.lo, c.hi) - cap.r, c.name))
        seat = d.comp("seat")
        from kmslap.chassis.geom import box_box_gap
        gaps.append((box_box_gap(seat.lo, seat.hi, c.lo, c.hi), c.name))
    g, n = min(gaps)
    return (PASS if g >= 25 else FAIL), f"closest: {n} {g:.0f} mm from the driver / seat (min 25)"


def _panel_excess(panel, a, b) -> float:
    """How far the segment a -> b passes outside a firewall panel (<= 0: through it, blocked;
    inf: it doesn't cross the panel's plane)."""
    axis, c, (u0, u1), (v0, v1) = panel
    k = 0 if axis == "x" else 2
    if (a[k] - c) * (b[k] - c) > 0 or a[k] == b[k]:
        return math.inf
    q = a + (c - a[k]) / (b[k] - a[k]) * (b - a)
    u, v = (q[1], q[2]) if axis == "x" else (q[0], q[1])
    return max(u0 - u, u - u1, v0 - v, v - v1)


def _firewall_side(fw, q) -> bool:
    """True when the point is on the TS side of the (stepped) firewall."""
    if fw.lid is None:
        return q[0] < fw.x
    return q[0] < fw.x or (q[0] < fw.front_x and q[2] < fw.lid)


@rule("T.1.8.1-2", "Firewall between the driver (and harness) and every TS part / lithium battery / coolant; no line "
                   "of sight below 100 mm above the helmet bottom")
def firewall_los(d):
    fw, t = d.firewall, d.template
    zmax = t.helmet_bottom + FIREWALL_LOS_ABOVE_HELMET_BOTTOM
    src = [c for c in d.components if (c.kind == "ts" and c.inboard_ts) or c.name == "lv_battery"]
    front = [c for c in src if not all(_firewall_side(fw, q) for q in c.corners())]
    if front:
        return FAIL, "on the driver's side of the firewall: " + ", ".join(c.name for c in front)
    driver_pts = []
    for cap in d.body.parts:
        for s in np.linspace(0, 1, 5):
            q = cap.a + s * (cap.b - cap.a)
            for dz in (cap.r, 0):
                if q[2] + dz <= zmax:
                    driver_pts.append(q + np.array([0, 0, dz]))
    driver_pts.append(np.array([t.head[0], 0, zmax]))
    driver_pts = [q for q in driver_pts if not _firewall_side(fw, q)]
    panels = fw.panels()
    worst = -math.inf
    for c in src:
        for q in c.corners():
            for pt in driver_pts:
                worst = max(worst, min(_panel_excess(pn, pt, q) for pn in panels))
    if worst > 0:
        return FAIL, f"line of sight past the firewall by {worst:.0f} mm (top {fw.top:.0f})"
    shape = f"stepped over the pack (lid {fw.lid:.0f}, front panel x = {fw.front_x:.0f}), " if fw.lid is not None else ""
    return PASS, f"firewall at x = {fw.x:.0f}, {shape}top {fw.top:.0f}: no sight line (margin {-worst:.0f} mm)"


@rule("T.1.8.4-5", "EV firewall: aluminium on the TS side, grounded; the pack container not part of it")
def firewall_material(d):
    from kmslap.chassis.geom import box_box_gap
    fw = d.firewall
    pk = d.comp("accumulator")
    if fw.material != "aluminum":
        return FAIL, f"{fw.material} firewall"
    gaps = []
    for axis, c, (u0, u1), (v0, v1) in fw.panels():
        lo, hi = ((c, u0, v0), (c, u1, v1)) if axis == "x" else ((u0, v0, c), (u1, v1, c))
        gaps.append(box_box_gap(pk.lo, pk.hi, np.array(lo), np.array(hi)))
    if min(gaps) < 1:
        return FAIL, "pack container touches / forms the firewall"
    if fw.grounded is None:
        return REVIEW, "not specified: firewall grounding (EV.7.7)"
    return PASS, f"aluminium, grounded, {min(gaps):.0f} mm from the pack"


# ---- T.2 driver accommodation ---------------------------------------------------------

@rule("T.2.3.1", "Reclined position (> 30 deg): 6 or 7 point harness with anti-sub quick adjusters or two pairs")
def harness_type(d):
    t = d.template
    if d.harness_points is None:
        return REVIEW, "not specified: harness points"
    if t.reclined and d.harness_points < 6:
        return FAIL, f"reclined ({t.torso_angle:.0f} deg) with a {d.harness_points}-point harness"
    return PASS, f"{'reclined' if t.reclined else 'upright'} ({t.torso_angle:.0f} deg), {d.harness_points}-point"


@rule("T.2.5.4-5", "Lap belt side view angle 45-65 deg (upright) or 60-80 deg (reclined)")
def lap_angle(d):
    t = d.template
    mx, mz = d.lap_mount
    # the belt runs from the mount to where it wraps the pelvis: tangent to the hip circle's front
    dx, dz = t.hip[0] - mx, t.hip[1] - mz
    dist = math.hypot(dx, dz)
    ang = math.degrees(math.atan2(dz, dx) + math.asin(min(1, 100 / dist)))
    ang = ang if ang <= 90 else 180 - ang
    lo, hi = LAP_ANGLE[t.reclined]
    return (PASS if lo <= ang <= hi else FAIL), f"{ang:.0f} deg ({lo:.0f}-{hi:.0f}; mount to the hip circle tangent)"


@rule("T.2.6.1-2", "Shoulder belts: from the shoulders back to the bar between 10 deg up and 20 deg down; mounts "
                   "175-235 mm apart")
def shoulder_belt(d):
    t, f = d.template, d.frame
    sx, sz = t.shoulder_top
    bar = f.p("mh_sb_L")
    bx, bz = bar[0] - f.member("shoulder_bar").tube.r, bar[2] + f.member("shoulder_bar").tube.r
    ang = math.degrees(math.atan2(bz - sz, sx - bx))
    sp = d.params.shoulder_belt_spacing
    ok = SHOULDER_BELT[0] <= ang <= SHOULDER_BELT[1] and SHOULDER_SPACING[0] <= sp <= SHOULDER_SPACING[1]
    return (PASS if ok else FAIL), f"belt angle {ang:+.1f} deg, spacing {sp:.0f} mm"


@rule("T.2.8.3-6", "Head restraint inside the rollover envelope, <= 25 mm from the helmet, nothing within 25 mm of it")
def head_restraint(d):
    hr, t = d.comp("head_restraint"), d.template
    gap = t.helmet_back_x - hr.hi[0]
    if gap > HEAD_RESTRAINT_GAP:
        return FAIL, f"{gap:.0f} mm behind the helmet (max 25)"
    if not hull_contains(_primary_nodes(d), hr.corners()).all():
        return FAIL, "outside the rollover envelope"
    from kmslap.chassis.geom import box_box_gap
    near = [c.name for c in d.components if c is not hr and c.kind not in ("wheel",) and c.name not in
            ("suspension_links", "bodywork_floor_firewall", "aero", "wiring")
            and box_box_gap(c.lo, c.hi, hr.lo, hr.hi) <= HEAD_RESTRAINT_GAP]
    if near:
        return FAIL, "within 25 mm of the head restraint: " + ", ".join(near)
    mh_face = d.lay.x_mh + d.params.tubes["A"].r
    return PASS, f"{gap:.0f} mm from the helmet, {hr.lo[0] - mh_face:.0f} mm ahead of the main hoop"


@rule("F.1.17/SES (pickups)", "Suspension pickups on frame nodes or triangulated members (design practice; the "
                               "SES asks for loads at triangulated nodes)")
def pickups(d):
    f = d.frame
    off = sorted({k[:-2] for k, (_, _, how) in f.attachments.items() if how.startswith("stubs")})
    mid = sorted({f"{k[:-2]} ({how.split()[1].split('~')[0]})" for k, (_, _, how) in f.attachments.items()
                  if how.startswith("member")})
    if not f.attachments:
        return REVIEW, "no hardpoints given"
    if off:
        return REVIEW, f"need new structure: {', '.join(off)}; mid-tube (bracket, bending): {', '.join(mid)}"
    if mid:
        return REVIEW, "mid-tube (bracket, bending): " + ", ".join(mid)
    return PASS, "every pickup on a node"


# ---- Driverless supplement 2027 ------------------------------------------------------------

@rule("DT.2.4.2", "Driverless sensors/cameras inside the chassis + tires volume, or where aero devices may go")
def dv_sensors(d):
    from kmslap.chassis.packaging import dv_volume_points, in_aero_zone
    hull = dv_volume_points(d)
    bad, where = [], []
    for s in d.sensors:
        a = bool(hull_contains(hull, s.comp.corners()).all())
        b = in_aero_zone(d, s.comp)
        if not (a or b):
            bad.append(s.name)
        where.append(f"{s.name} {'a' if a else ''}{'b' if b else ''}")
    return (FAIL, "outside both volumes: " + ", ".join(bad)) if bad else (PASS, "; ".join(where))


# ---- not checkable from the geometry ------------------------------------------------------

MANUAL = [
    ("F.2", "SES submitted and every reviewer comment resolved; built as documented"),
    ("F.3.4.2-3", "SES material properties; welded inserts thicker, smaller OD, welded both ends"),
    ("F.3.4.4", "Structural welds not mechanically reshaped (no grinding flush)"),
    ("F.5.2.2", "Bends smooth, no crimping or wall failure"),
    ("F.5.2.4", "Multiple tubes in place of a bend mitred, no open ends in load paths"),
    ("F.5.3", "Holes >= 4 mm in regulated tubing in the SES; open ends capped (hoop bottoms excepted)"),
    ("F.5.4", "Primary-structure bolts: removable bolt and nut, Critical Fasteners, tab e/D >= 1.5"),
    ("F.5.5", "Bonded joints documented, adhesive values halved"),
    ("F.5.7.7-8", "Non-steel front hoop: 4 mm inspection hole; no concave top (a 'should')"),
    ("F.5.9.7", "Braces carry the hoop's loads into the Major Structure"),
    ("F.5.10", "Head Restraint Protection member, if used: at the brace nodes, size B, not loaded by the restraint"),
    ("F.5.11", "External items on the main hoop / braces: tabs at the brace node or calculated; motor, suspension, "
               "pack mounts never on the brace spans"),
    ("F.5.12-13", "Removable bracing: double lug / sleeved butt joints, fastener sizes, 2 mm plates"),
    ("F.5.16", "Component protection: triangulated size-C structure or Equivalent where specified"),
    ("F.6.6.3", "Main hoop brace feet mitred to the lower brace support tubes"),
    ("F.8.1.2", "IA / AIP attachments carry off-axis loads"),
    ("F.8.2.3", "AIP attachment: welds >= 25 mm (1:1 if interrupted) or 8 x M8 Critical Fasteners 50 mm apart, 15 kN"),
    ("F.8.5.1-5", "IA attachment method documented; bond / weld / bolt strengths"),
    ("F.8.6.1-2", "Only the IA, fasteners and light bodywork ahead of the AIP; wing mounts fold aft, tabs <= 25 mm"),
    ("F.8.7-8.8", "Front impact verification (non-crushable items + IA peak) and the IA Data report"),
    ("F.11.1.2", "Upright-mounted motors: wiring interlocked, kept in the envelope between the hoops (EV.4.1.3)"),
    ("F.11.4.3", "Non-crushable items behind the rear bulkhead can't come through it"),
    ("T.1.3.3-4", "Moving suspension/steering parts and sharp edges in the cockpit shielded, covers removable"),
    ("T.1.4.1-2", "Accelerator returns to 0%, has a positive stop; jammable mechanisms covered"),
    ("T.1.6", "Heat insulation: conduction (8 mm or no contact), radiation (0.4 mm metal shield)"),
    ("T.1.7", "Floor closeout from the foot area to the firewall, gaps <= 3 mm"),
    ("T.1.8.3, 1.8.6", "Firewall non-permeable, rigid, nonflammable, tightly mounted, sealed, grommets"),
    ("T.2.2", "Harness to SFI 16.1/16.5 or FIA 8853/2016, labels in date, unmodified"),
    ("T.2.4", "Harness tabs 1.6 mm, 15/30 kN pullout/tearout, >= two 6 mm fasteners, eyebolt rules"),
    ("T.2.5.1-3, 2.5.6-8", "Lap belts under the hip bones, straight runs, pivoting mounts, 10 mm bolts"),
    ("T.2.6.3-4", "Shoulder belts wrapped or bolted per the four methods, 10 mm bolts"),
    ("T.2.7", "Anti-sub belt mounting geometry and fasteners (SES: separate from the lap mounts, below the seat)"),
    ("T.2.8.5, 2.8.7", "Head restraint attachment loads (900 N / 300 N) and padding spec"),
    ("T.2.9", "12 mm SFI padding where the helmet could touch the frame"),
    ("V.2.2", "Driver's field of view >= 100 deg each side"),
    ("V.3", "Suspension travel >= 50 mm, steering stops, free play (#495)"),
]


def check(d) -> list[Result]:
    out = []
    for r in CHECKS:
        status, reason = r.fn(d)
        out.append(Result(r.number, status, reason, r.fn.__name__))
    return out


def legal(results) -> bool:
    return not any(r.status == FAIL for r in results)


def summary(results) -> str:
    n = {s: sum(r.status == s for r in results) for s in (PASS, FAIL, REVIEW)}
    return f"{n[PASS]} pass, {n[FAIL]} fail, {n[REVIEW]} review, {len(MANUAL)} manual"


def digest() -> str:
    rows = ["| Rule | Requirement (paraphrased) | Check |", "|---|---|---|"]
    rows += [f"| {r.number} | {r.summary} | `{r.fn.__name__}` |" for r in CHECKS]
    rows += [f"| {n} | {s} | manual |" for n, s in MANUAL]
    return "\n".join(rows)


if __name__ == "__main__":
    from pathlib import Path
    path = Path(__file__).with_name("RULES.md")
    head, sep, _ = path.read_text().partition("<!-- digest -->")
    path.write_text(head + sep + "\n" + digest() + "\n")
