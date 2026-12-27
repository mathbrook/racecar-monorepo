"""The first suspension design: targets, the hardpoints that meet them, and the rates.

Targets (README "Suspension" argues them; refs: suspension/porto-2026-roll-heave,
aston-goodman-2009, imperial-suli-2026, hubmotor/polito-orlando-2023):

- ride frequency 3.2 Hz front, 3.4 Hz rear: the KS7e aero (ClA 1.69) is modest, so the
  platform doesn't need the 4-5 Hz of a high-downforce car, and the hub motors' ~14 kg
  of unsprung mass per corner wants soft springs to keep the tyre on the road; the rear
  ~6 % stiffer than the front (flat ride).
- roll gradient 0.6 deg/g and a front share of lateral load transfer (TLLTD) 3 points
  over the static front weight: mild understeer from the chassis, the torque vectoring
  trims the rest. Springs alone give ~0.7 deg/g; anti-roll bars make up the rest.
- roll centre 30 mm front, 45 mm rear: low (small jacking, little geometric load
  transfer, the springs and bars set the balance), the roll axis falling to the front.
- front-view swing arm 1500 mm front, 1400 mm rear: ~40 % of the roll's camber recovered
  (t/2 / FVSA), ~0.95 deg/25 mm camber gain, small roll-centre migration.
- anti-dive 20 % (at 65 % front brake bias) and anti-squat 25 % (at a 60 % rear drive
  share). With hub motors both brake and drive torques react on the upright, so one side
  view geometry gives both: front anti-dive is also anti-lift under drive, rear anti-squat
  also anti-lift under braking. Kept low: anti hardens the pitch response and feeds
  braking forces into the steering and the pushrods.
- KPI 6 deg, scrub radius under 10 mm, caster 5 deg (trail ~18 mm), static camber -1.5 /
  -1.0 deg, rear toe 0.2 deg in. Small scrub matters more than usual: with four motors the
  torque vectoring's left/right drive and regen differences act on the steering through
  the scrub radius (and the hub torque reacts on the upright, not through driveshafts).
- bump steer under 0.01 deg/mm (front and rear), wheel travel +-30 mm, motion ratio 0.9.

Packaging: the ball joints sit inside the rim's barrel at 82 / 88 mm radius, inboard of
the brake (so the scrub radius can be small); the motor stands ~50 mm out of the wheel
inboard, at axle height between the wishbones.

Pushrod on both axles, from the lower wishbone 190 mm inboard of the ball joint (inboard
of the motor's end), to rockers on the upper frame with transverse dampers. A rear pullrod
was tried: from the upper wishbone it has to pass the motor's inboard end on its way down,
so it either starts far inboard and runs flat (0.22 rod-to-wheel ratio: a 177 mm spring arm
on the rocker for a 0.9 motion ratio) or, steepened to a rocker behind the axle, fouls the
motor connector (-4 mm) and the lower wishbone (-3 mm). The pushrod rises steeply in free
space: without a diff or chain the rear's upper frame is empty.
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field, replace

import numpy as np

from kmslap.suspension import packaging
from kmslap.suspension.geometry import (
    EX,
    EY,
    EZ,
    Corner,
    ackermann_percent,
    measure,
    rack_for_steer,
    roll_centre,
    rotation,
    solve,
    steer_curve,
    sweep_bump,
    unit,
)

G = 9.81
LBF_IN = 0.17513  # N/mm per lbf/in


@dataclass(frozen=True)
class Targets:
    ride_hz_front: float = 3.2
    ride_hz_rear: float = 3.4
    roll_gradient: float = 0.6        # deg/g
    tlltd_over_static: float = 0.03   # front LLT share minus static front weight
    brake_bias_front: float = 0.65
    drive_share_rear: float = 0.60
    anti_dive: float = 20.0           # %
    anti_squat: float = 25.0          # %
    travel: float = 30.0              # mm, +- (FSAE V.3.1.1: >= 25 each way)
    damper_stroke: float = 57.0       # mm, Ohlins TTX25 FSAE (ESTIMATE of the damper picked)
    lock_inner: float = 26.0          # deg, inner wheel at full lock (FSAE hairpins, ~4.5 m
                                      # outside radius, with partial Ackermann)


@dataclass(frozen=True)
class AxleSpec:
    """One axle's choices. Wheel-local (u, v, w): u along the spin axis outboard, v
    forward, w up in the wheel plane, origin the wheel centre."""
    name: str
    x_axle: float
    half_track: float
    camber: float
    toe: float
    caster: float
    kpi: float
    lbj_u: float                # lower ball joint's axial position (inside the rim: < 0)
    lbj_r: float                # below the wheel centre
    ubj_r: float                # above it
    tr_local: tuple             # tie rod / toe link outer joint (u, v, w)
    rc: float                   # roll-centre height target
    fvsa: float                 # front-view swing arm target
    anti_j: float               # jacking ratio target dx/dz
    svsa: float                 # side-view swing arm (sets the pivot axes' convergence)
    lca_y: float                # chassis pickups' y
    uca_y: float
    lca_x: tuple                # (front, rear) pickups' x offsets from the axle
    uca_x: tuple
    actuation: str
    rod_on: str
    rod_inset: float            # rod's outer end: mm inboard of the ball joint along the arm
    rod_lift: float             # and above (+) / below (-) it
    rocker_pivot: tuple         # (dx from the axle, y, z)
    rod_side: tuple             # which tangent point the rod meets the rocker at (a direction)
    spring_dir: tuple           # the damper's direction from the rocker to the chassis
    spring_len: float = 200.0   # damper eye to eye at static (TTX25 ~ 200 mm mid stroke)
    rocker_arm: float = 55.0
    motion_ratio: float = 0.9
    steered: bool = True
    caliper_clock: float = 0.0  # deg, 0 = ahead of the axle


def specs(wheelbase_mm: float, cg_h: float, targets: Targets = Targets()):
    L = wheelbase_mm
    j_front = targets.anti_dive / 100 * cg_h / L / targets.brake_bias_front
    j_rear = -targets.anti_squat / 100 * cg_h / L / targets.drive_share_rear
    # Ball joints at 85 / 88 mm from the wheel centre, 22 mm inboard of the centre plane:
    # deep enough in the rim for a small scrub radius, shallow enough (and the legs narrow
    # enough) that the rim's inboard edge clears the legs at full lock. The tie rod / toe
    # link joint sits behind the axle and high (w = 60) so the tie rod passes over the
    # motor as the wheel steers; the push/pullrod meets its wishbone inboard of the motor.
    #
    # Rev 2 (tq #504): the frame is built around these points, so each axle's upper and
    # lower pickups share two transverse stations (one frame "vertical" per station carries
    # both), and the rocker sits on the top rail of its box at the axle, 25 mm above the
    # rail's node, with the transverse damper running inboard to a node on the centreline
    # (both dampers end to end, as on HyTech's hub-motor car). Front: the front legs at
    # +105 mm and the rear legs at -15 mm, ahead of the rack (tie rods at -62 mm; legs
    # further back hit the rim at lock or squeeze the tie rod, tq #504 sweep), the front
    # hoop behind the rack; the rocker between the legs at +45 mm on the front box's top
    # rail (z 470). Rear: the legs at +-75 mm, the rear legs and the toe link on the rear
    # bulkhead; the rocker at the axle on the rear box's top rail at the upper
    # side-impact height (z 372).
    front = AxleSpec(
        "front", 0.0, 610.0, -1.5, 0.0, 5.0, 7.0, -22.0, 82.0, 88.0, (-65.0, -62.0, 61.0),
        rc=30.0, fvsa=1500.0, anti_j=j_front, svsa=2000.0, lca_y=175.0, uca_y=235.0,
        lca_x=(105.0, -15.0), uca_x=(105.0, -15.0), actuation="pushrod", rod_on="lca",
        rod_inset=190.0, rod_lift=14.0, rocker_pivot=(45.0, 236.0, 495.0), rod_side=(0, 1, 1),
        spring_dir=(0, -1, 0), steered=True, caliper_clock=0.0)
    rear = AxleSpec(
        "rear", -L, 600.0, -1.0, 0.2, 0.0, 6.0, -22.0, 82.0, 88.0, (-65.0, -62.0, 61.0),
        rc=45.0, fvsa=1400.0, anti_j=j_rear, svsa=2000.0, lca_y=190.0, uca_y=240.0,
        lca_x=(75.0, -75.0), uca_x=(75.0, -75.0), actuation="pushrod", rod_on="lca",
        rod_inset=190.0, rod_lift=14.0, rocker_pivot=(0.0, 215.0, 397.0), rod_side=(0, 1, 1),
        spring_dir=(0, -1, 0), steered=False, caliper_clock=0.0)
    return front, rear


# --- geometry from a spec -------------------------------------------------------------
def _wheel_frame(s: AxleSpec):
    """Static rotation wheel-local -> vehicle (columns u, v, w)."""
    R = rotation(EZ, math.radians(-s.toe)) @ rotation(EX, math.radians(-s.camber))
    return R @ np.column_stack([EY, EX, EZ])


def _arm_points(B, M_y, ic, sv, x_offsets, x_axle):
    """A wishbone's two chassis pickups: the front view puts the inboard end on the line
    ball joint -> front-view IC at y = M_y; the side view tilts the pivot axis through the
    side-view IC."""
    t = (M_y - B[1]) / (ic[1] - B[1])
    z_m = B[2] + t * (ic[2] - B[2])
    x_m = x_axle
    m = (sv[1] - z_m) / (sv[0] - x_m)
    return [np.array([x_m + dx, M_y, z_m + m * dx]) for dx in x_offsets]


def build(s: AxleSpec, wheel: packaging.Wheel, ic_z=None, fvsa=None, sv_z=None, tr_i=None, rocker=None) -> Corner:
    """The corner for a spec. ic_z / fvsa / sv_z override the targets' front- and side-
    view IC (the refinement steers them); tr_i: the tie rod's inner point; rocker: (a, b,
    flip) the rocker's arms."""
    Rw = _wheel_frame(s)
    R = wheel.loaded_radius
    axis = Rw[:, 0]
    cosg = math.sqrt(1 - axis[2] ** 2)
    wc = np.array([s.x_axle, s.half_track - R * axis[2] * axis[1] / cosg, R * cosg])
    loc = lambda u, v, w: wc + Rw @ np.array([u, v, w])
    kpi_up = math.radians(s.kpi + s.camber)
    cas = math.radians(s.caster)
    lbj_l = np.array([s.lbj_u, s.lbj_r * math.tan(cas), -s.lbj_r])
    k = np.array([-math.tan(kpi_up), -math.tan(cas), 1.0])
    ubj_l = lbj_l + k * (s.lbj_r + s.ubj_r)
    lbj, ubj = loc(*lbj_l), loc(*ubj_l)
    tro = loc(*s.tr_local)
    fvsa = s.fvsa if fvsa is None else fvsa
    ic_z = s.rc * fvsa / s.half_track if ic_z is None else ic_z
    ic = np.array([s.x_axle, s.half_track - fvsa, ic_z])
    sv_x = s.x_axle - math.copysign(s.svsa, s.anti_j)
    sv_z = abs(s.anti_j) * s.svsa if sv_z is None else sv_z
    sv = (sv_x, sv_z)
    lca_f, lca_r = _arm_points(lbj, s.lca_y, ic, sv, s.lca_x, s.x_axle)
    uca_f, uca_r = _arm_points(ubj, s.uca_y, ic, sv, s.uca_x, s.x_axle)
    if tr_i is None:
        tr_i = np.array([tro[0], (s.lca_y + s.uca_y) / 2, tro[2]])
    # push/pullrod's outer end on its arm
    B, Mf, Mr = (lbj, lca_f, lca_r) if s.rod_on == "lca" else (ubj, uca_f, uca_r)
    rod_o = B + unit((Mf + Mr) / 2 - B) * s.rod_inset + np.array([0, 0, s.rod_lift])
    piv = np.array([s.x_axle + s.rocker_pivot[0], s.rocker_pivot[1], s.rocker_pivot[2]])
    sdir = unit(np.array(s.spring_dir, float))
    rod_dir = unit(piv - rod_o)
    r_axis = unit(np.cross(rod_dir, sdir))
    a, b, flip = rocker if rocker is not None else (s.rocker_arm, s.rocker_arm, 1.0)
    # the rod meets the rocker at a tangent point (rod perpendicular to the arm)
    q = rod_o - np.dot(rod_o - piv, r_axis) * r_axis
    d = q - piv
    beta = math.acos(min(1.0, a / np.linalg.norm(d)))
    cands = [piv + a * (rotation(r_axis, sg * beta) @ unit(d)) for sg in (1, -1)]
    rod_i = max(cands, key=lambda c: np.dot(c - piv, np.array(s.rod_side, float)))
    n2 = flip * unit(np.cross(r_axis, sdir))
    sp_r = piv + b * n2
    sp_c = sp_r + s.spring_len * sdir
    pts = {"uca_f": uca_f, "uca_r": uca_r, "uca_o": ubj, "lca_f": lca_f, "lca_r": lca_r, "lca_o": lbj, "tr_i": tr_i,
               "tr_o": tro, "wc": wc, "rod_o": rod_o, "rod_i": rod_i, "rocker_pivot": piv, "spring_rocker": sp_r,
               "spring_chassis": sp_c}
    return Corner(s.name, pts, axis, R, s.actuation, s.rod_on, r_axis, s.steered, s.x_axle)


def _bump_steer_cost(c: Corner, travel):
    t0 = measure_toe(c, 0.0)
    return sum((measure_toe(c, b) - t0) ** 2 for b in (-travel, -travel / 2, travel / 2, travel))


def measure_toe(c: Corner, bump):
    from kmslap.suspension.geometry import toe
    return toe(solve(c, heave=-bump).axis)


def _optimise_tie_rod(s, wheel, kw, travel):
    """The tie rod's inner point (y, z at the outer joint's x) with the least toe change
    over the travel: a coarse grid, then a pattern search."""
    c0 = build(s, wheel, **kw)
    x = c0.p["tr_o"][0]
    best = None
    for y in np.linspace(min(s.lca_y, s.uca_y) - 40, max(s.lca_y, s.uca_y) + 40, 9):
        for z in np.linspace(c0.p["lca_f"][2], c0.p["uca_f"][2], 9):
            try:
                f = _bump_steer_cost(build(s, wheel, tr_i=np.array([x, y, z]), **kw), travel)
            except (RuntimeError, np.linalg.LinAlgError):
                continue
            if best is None or f < best[0]:
                best = (f, y, z)
    f, y, z = best
    step = 10.0
    while step > 0.05:
        moved = False
        for dy, dz in ((step, 0), (-step, 0), (0, step), (0, -step)):
            try:
                g = _bump_steer_cost(build(s, wheel, tr_i=np.array([x, y + dy, z + dz]), **kw), travel)
            except (RuntimeError, np.linalg.LinAlgError):
                continue
            if g < f:
                f, y, z, moved = g, y + dy, z + dz, True
                break
        if not moved:
            step /= 2
    return np.array([x, y, z])


def design_axle(s: AxleSpec, wheel: packaging.Wheel, targets: Targets = Targets()) -> Corner:
    """Hardpoints that meet the spec: the front- and side-view ICs are steered until the
    measured roll centre, swing arm and jacking ratio hit the targets (the 3D linkage
    with caster and the tie rod is not quite the planar construction), the tie rod's
    inner point is placed for the least bump steer, then the rocker is sized for the
    motion ratio."""
    fvsa, ic_z, sv_z = s.fvsa, s.rc * s.fvsa / s.half_track, abs(s.anti_j) * s.svsa
    tr_i = None
    for outer in range(3):
        for _ in range(8):
            c = build(s, wheel, ic_z=ic_z, fvsa=fvsa, sv_z=sv_z, tr_i=tr_i)
            rc, m, _ = roll_centre(c)
            e_rc, e_fv, e_j = s.rc - rc[1], s.fvsa - m.fvsa, s.anti_j - m.jacking
            if abs(e_rc) < 0.05 and abs(e_fv) < 1.0 and abs(e_j) < 1e-4:
                break
            fvsa += e_fv
            ic_z += e_rc * fvsa / s.half_track
            sv_z += e_j * s.svsa * (1.0 if s.anti_j >= 0 else -1.0)
        tr_i = _optimise_tie_rod(s, wheel, {"ic_z": ic_z, "fvsa": fvsa, "sv_z": sv_z}, targets.travel)
    kw = {"ic_z": ic_z, "fvsa": fvsa, "sv_z": sv_z, "tr_i": tr_i}
    a = s.rocker_arm
    flip = 1.0
    c = build(s, wheel, rocker=(a, a, flip), **kw)
    if measure(c, solve(c)).motion_ratio < 0:
        flip = -1.0
    b = a
    for _ in range(4):
        c = build(s, wheel, rocker=(a, b, flip), **kw)
        mr = measure(c, solve(c)).motion_ratio
        b *= s.motion_ratio / mr
    return build(s, wheel, rocker=(a, b, flip), **kw)


# --- the car ---------------------------------------------------------------------------
@dataclass
class Design:
    front: Corner
    rear: Corner
    specs: tuple
    wheel: packaging.Wheel
    hub: packaging.HubDrive
    car: object
    targets: Targets
    numbers: dict = field(default_factory=dict)


# Rev 2 (tq #504): the car the suspension is designed on. The wheelbase and tracks are the
# rev-2 package (top EV cars run 1530-1540 / 1200-1250, HyTech 1535 / 1200); mass, CG
# height and front weight are the chassis's bottom-up figures (`kmslap chassis describe`
# with a 78 kg driver), in place of kmslap's 4wd_dti estimate. kmslap/car is not changed.
REV2_CAR = dict(wheelbase=1.535, track_front=1.200, track_rear=1.200, mass=277.6, cg_height=0.294,
                front_weight=0.527)


def car_for(brand: str, **overrides):
    import dataclasses

    from kmslap.car.drivetrain import variant
    car = variant(f"4wd_{brand}")
    return dataclasses.replace(car, **overrides) if overrides else car


def make(brand: str = "dti", targets: Targets = Targets(), wheel: packaging.Wheel | None = None,
         car_overrides: dict | None = None) -> Design:
    wheel = wheel or packaging.Wheel()
    car = car_for(brand, **(REV2_CAR if car_overrides is None else car_overrides))
    hub = packaging.hub_drive(brand)
    sf, sr = specs(car.wheelbase * 1e3, car.cg_height * 1e3, targets)
    sf = replace(sf, half_track=car.track_front * 500)
    sr = replace(sr, half_track=car.track_rear * 500)
    d = Design(design_axle(sf, wheel, targets), design_axle(sr, wheel, targets), (sf, sr), wheel, hub, car, targets)
    d.numbers = numbers(d)
    return d


def _nearest_spring(k):
    """Springs come in 25 lbf/in steps (N/mm in, N/mm out)."""
    return round(k / LBF_IN / 25) * 25 * LBF_IN


def numbers(d: Design) -> dict:
    """Ride, roll and anti numbers of the design on its car (SI-ish: N/mm, N m/deg)."""
    car, t, w, h = d.car, d.targets, d.wheel, d.hub
    m, L = car.mass, car.wheelbase
    hcg = car.cg_height
    R = w.loaded_radius / 1e3
    mu, mu_parts = packaging.unsprung_mass(w, h)
    m_s = m - 4 * mu
    x_cg = (1 - car.front_weight) * L                    # behind the front axle
    x_s = (m * x_cg - 2 * mu * L) / m_s
    h_s = (m * hcg - 4 * mu * R) / m_s
    msf = m_s * (L - x_s) / L                            # sprung mass on the front axle
    msr = m_s - msf
    out = {"mass": m, "cg_height": hcg, "front_weight": car.front_weight, "unsprung_corner": mu,
           "unsprung_parts": mu_parts, "sprung_mass": m_s, "sprung_cg_height": h_s}
    axles = {}
    for name, c, sp, f_hz, ms_axle in (("front", d.front, d.specs[0], t.ride_hz_front, msf),
                                       ("rear", d.rear, d.specs[1], t.ride_hz_rear, msr)):
        rc, me, _ = roll_centre(c)
        ms_corner = ms_axle / 2
        k_ride = (2 * math.pi * f_hz) ** 2 * ms_corner / 1e3          # N/mm
        k_t = w.vertical_rate
        k_w = k_ride * k_t / (k_t - k_ride)
        mr = me.motion_ratio
        k_s = _nearest_spring(k_w / mr ** 2)
        k_w = k_s * mr ** 2
        k_ride = k_w * k_t / (k_w + k_t)
        bump = sweep_bump(c, np.linspace(-t.travel, t.travel, 13))
        half = sp.half_track
        axles[name] = {
            "rc_height": float(rc[1]), "rc_lateral": float(rc[0]), "fvsa": me.fvsa, "svsa": me.svsa, "jacking": me.jacking,
            "camber": me.camber, "toe": me.toe, "kpi": me.kpi, "caster": me.caster, "scrub": me.scrub, "trail": me.trail,
            "camber_gain_per_25mm": me.camber_gain * 25, "bump_steer_per_25mm": me.bump_steer * 25,
            "roll_camber_recovery": half / me.fvsa, "rc_migration_per_25mm": float(np.ptp(bump["rc_z"])) * 25 / (2 * t.travel),
            "motion_ratio": mr, "spring_rate": k_s, "spring_rate_lbf_in": k_s / LBF_IN, "wheel_rate": k_w,
            "ride_rate": k_ride, "ride_hz": math.sqrt(k_ride * 1e3 / ms_corner) / (2 * math.pi),
            "damper_travel": float(np.ptp(bump["spring"])), "sprung_corner": ms_corner, "half_track": half,
            "roll_springs": k_w * 1e3 * (2 * half / 1e3) ** 2 / 2,            # N m/rad
            "roll_tyres": k_t * 1e3 * (2 * half / 1e3) ** 2 / 2}
    f, r = axles["front"], axles["rear"]
    # roll: springs + bars in series with the tyres, against the sprung mass's arm
    z_ra = (f["rc_height"] + (r["rc_height"] - f["rc_height"]) * x_s / L) / 1e3
    arm = h_s - z_ra
    k_total = m_s * G * arm / math.radians(t.roll_gradient)
    tll_target = car.front_weight + t.tlltd_over_static
    geo_f = msf * f["rc_height"] / 1e3 + 2 * mu * R
    msr * r["rc_height"] / 1e3 + 2 * mu * R
    share_f = (tll_target * m * hcg - geo_f) / (m_s * arm)
    for a, share in ((f, share_f), (r, 1 - share_f)):
        k_eff = share * k_total
        k_need = 1 / (1 / k_eff - 1 / a["roll_tyres"]) if k_eff < a["roll_tyres"] else math.inf
        a["roll_bar"] = max(0.0, k_need - a["roll_springs"])
        a["roll_bar_wheel_rate"] = a["roll_bar"] / ((2 * a["half_track"] / 1e3) ** 2 / 2) / 1e3  # N/mm, one wheel up
        a["roll_stiffness"] = 1 / (1 / (a["roll_springs"] + a["roll_bar"]) + 1 / a["roll_tyres"])
    kf, kr = f["roll_stiffness"], r["roll_stiffness"]
    roll_grad = math.degrees(m_s * G * arm / (kf + kr))
    tlltd = (m_s * arm * kf / (kf + kr) + geo_f) / (m * hcg)
    hl = hcg / L
    out.update(
        front=f, rear=r, roll_axis_at_cg=z_ra, roll_arm=arm, roll_gradient=roll_grad, tlltd_front=tlltd,
        tlltd_target=tll_target, roll_stiffness_front_share=kf / (kf + kr),
        anti_dive_front=100 * t.brake_bias_front * f["jacking"] / hl,
        anti_lift_rear_braking=100 * (1 - t.brake_bias_front) * -r["jacking"] / hl,
        anti_squat_rear=100 * t.drive_share_rear * -r["jacking"] / hl,
        anti_lift_front_drive=100 * (1 - t.drive_share_rear) * f["jacking"] / hl,
        brake_bias_front=t.brake_bias_front, drive_share_rear=t.drive_share_rear)
    # the aero platform: how far the car sinks at speed
    for v in (15.0, 25.0):
        q = 0.5 * 1.225 * car.cla * v * v
        out[f"sink_front_{v:.0f}ms"] = q * car.aero_front / 2 / f["ride_rate"]
        out[f"sink_rear_{v:.0f}ms"] = q * (1 - car.aero_front) / 2 / r["ride_rate"]
    # steering: the rack travel for full lock on the inner wheel, Ackermann there
    c = d.front
    rack = rack_for_steer(c, t.lock_inner)
    out["lock_inner"] = t.lock_inner
    out["rack_at_lock"] = rack
    out["lock_outer"] = steer_curve(c, [rack])[0][2]
    out["ackermann_percent"] = ackermann_percent(c, rack, L * 1e3, 2 * d.specs[0].half_track)
    out["rack_half_length"] = float(c.p["tr_i"][1])
    return out


def packaging_report(d: Design) -> dict:
    res = {}
    for name, c, sp in (("front", d.front, d.specs[0]), ("rear", d.rear, d.specs[1])):
        racks = (-d.numbers["rack_at_lock"], 0.0, d.numbers["rack_at_lock"]) if c.steered else (0.0,)
        res[name] = packaging.check(c, d.wheel, d.hub, sp.caliper_clock,
                                    bumps=(-d.targets.travel, 0.0, d.targets.travel), racks=racks)
    joint_r = max(d.specs[0].lbj_r, d.specs[0].ubj_r)
    res["radial_stack"] = packaging.radial_stack(d.wheel, d.hub, joint_r)
    return res


def car_fields(d: Design) -> dict:
    """What kmslap.Car would take from this design (see README "Suspension")."""
    n = d.numbers
    return {
        "roll_stiffness_front": round(n["tlltd_front"], 4),        # existing field: front LLT share
        "rc_height_front": round(n["front"]["rc_height"] / 1e3, 4),
        "rc_height_rear": round(n["rear"]["rc_height"] / 1e3, 4),
        "anti_dive_front": round(n["anti_dive_front"] / 100, 3),
        "anti_lift_rear_braking": round(n["anti_lift_rear_braking"] / 100, 3),
        "anti_squat_rear": round(n["anti_squat_rear"] / 100, 3),
        "anti_lift_front_drive": round(n["anti_lift_front_drive"] / 100, 3),
        "wheel_rate_front": round(n["front"]["wheel_rate"] * 1e3, 0),       # N/m
        "wheel_rate_rear": round(n["rear"]["wheel_rate"] * 1e3, 0),
        "roll_stiffness_front_nm_rad": round(n["front"]["roll_stiffness"], 0),
        "roll_stiffness_rear_nm_rad": round(n["rear"]["roll_stiffness"], 0),
        "roll_gradient_deg_per_g": round(n["roll_gradient"], 3),
        "unsprung_mass_corner": round(n["unsprung_corner"], 2),
        "tire_radius": d.wheel.loaded_radius / 1e3,
    }
