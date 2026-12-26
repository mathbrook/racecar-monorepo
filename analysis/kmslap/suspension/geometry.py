"""Double-wishbone corner kinematics in 3D, from hardpoints.

Vehicle frame (the hardpoints file's): x forward from the front axle, y left, z up from
the ground, mm. A Corner holds the LEFT corner of an axle; the right one is its mirror
(y -> -y), and a roll of the body by +phi on the right is the left's at -phi.

The body moves (heave h up, roll phi about +x through (y=0, z=roll_axis_z), so +phi lifts
the left side), the ground stays at z = 0, and the tyre is a rigid disc of the loaded
radius touching it. Bump (wheel travel) is -h. The upright is one rigid body through its
three ball joints (upper, lower, tie rod); nine coordinates, eight length constraints
(two per wishbone, the tie rod, the upright's three) and the contact on the ground: a
small Newton solve (numpy only, so the CAD environment can import it).

Instant centres come from the upright's velocity field relative to the body (finite
differences of the solved motion, so the tie rod's effect is in it): the front-view IC is
the point of the plane x = x_contact whose (y, z) velocity is zero, the side-view IC the
point of y = y_contact whose (x, z) velocity is zero. The kinematic roll centre is where
the lines contact -> front-view IC of the two sides cross. Anti effects use the jacking
ratio j = dx/dz of the upright point at the contact patch: with hub motors the brake and
drive torques both react on the upright, so a longitudinal tyre force Fx at the ground
pushes the body with Fx * j (positive j: the patch moves forward in bump).

Sign conventions (left wheel; the right one mirrors): camber negative with the top
leaning inboard; toe positive toe-in; steer positive turning left; KPI positive with the
top inboard; caster positive with the top rearward; scrub radius positive with the
kingpin's ground point inboard of the contact patch; mechanical trail positive with it
ahead; motion ratio = spring travel / wheel travel (spring compression positive in bump).
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field

import numpy as np

EX, EY, EZ = np.eye(3)
UPRIGHT_JOINTS = ("uca_o", "lca_o", "tr_o")
# the points that sit on the chassis (the frame must give a node / bracket for each)
CHASSIS_POINTS = ("uca_f", "uca_r", "lca_f", "lca_r", "tr_i", "rocker_pivot", "spring_chassis")
POINTS = ("uca_f", "uca_r", "uca_o", "lca_f", "lca_r", "lca_o", "tr_i", "tr_o", "wc",
          "rod_o", "rod_i", "rocker_pivot", "spring_rocker", "spring_chassis")
D_BUMP = 0.25          # mm, finite-difference step for rates and instant centres


def unit(v):
    return v / np.linalg.norm(v)


def rotation(axis, angle):
    """Rodrigues: rotation by `angle` (rad) about unit `axis`."""
    a = unit(np.asarray(axis, float))
    k = np.array([[0, -a[2], a[1]], [a[2], 0, -a[0]], [-a[1], a[0], 0]])
    return np.eye(3) + math.sin(angle) * k + (1 - math.cos(angle)) * k @ k


def frame(a, b, c):
    """Orthonormal frame (origin, R with columns e1..e3) of three points."""
    e1 = unit(a - b)
    e2 = unit((c - b) - np.dot(c - b, e1) * e1)
    return b, np.column_stack([e1, e2, np.cross(e1, e2)])


def mirror(p):
    return p * np.array([1.0, -1.0, 1.0])


@dataclass
class Corner:
    """The left corner of an axle. `p`: hardpoints (POINTS, mm) at the static pose (body
    at design ride height, no roll, rack centred). rod_on: which body carries the push/
    pullrod's outer end ("lca", "uca" or "upright"); the rocker turns about rocker_axis
    through rocker_pivot."""
    name: str
    p: dict
    spin_axis: np.ndarray            # unit, outboard, static
    loaded_radius: float             # mm
    actuation: str = "pushrod"       # or "pullrod"
    rod_on: str = "lca"
    rocker_axis: np.ndarray = field(default_factory=lambda: EX.copy())
    steered: bool = True
    x_axle: float = 0.0

    def __post_init__(self):
        p = self.p = {k: np.asarray(v, float) for k, v in self.p.items()}
        self.spin_axis = unit(np.asarray(self.spin_axis, float))
        self.rocker_axis = unit(np.asarray(self.rocker_axis, float))
        d = lambda a, b: float(np.linalg.norm(p[a] - p[b]))
        self.lengths = {
            "uca_f": d("uca_o", "uca_f"), "uca_r": d("uca_o", "uca_r"),
            "lca_f": d("lca_o", "lca_f"), "lca_r": d("lca_o", "lca_r"),
            "tr": d("tr_o", "tr_i"), "ul": d("uca_o", "lca_o"), "ut": d("uca_o", "tr_o"),
            "lt": d("lca_o", "tr_o"), "rod": d("rod_o", "rod_i"),
        }
        o, R = frame(*(p[k] for k in UPRIGHT_JOINTS))
        self._loc_wc = R.T @ (p["wc"] - o)
        self._loc_axis = R.T @ self.spin_axis
        self._loc_rod = self._local_rod(p, p["rod_o"])

    # --- bodies -------------------------------------------------------------------
    def _arm_frame(self, pts):
        if self.rod_on == "lca":
            return frame(pts["lca_o"], pts["lca_f"], pts["lca_r"])
        if self.rod_on == "uca":
            return frame(pts["uca_o"], pts["uca_f"], pts["uca_r"])
        return frame(*(pts[k] for k in UPRIGHT_JOINTS))

    def _local_rod(self, pts, rod_o):
        o, R = self._arm_frame(pts)
        return R.T @ (rod_o - o)


@dataclass
class State:
    """A solved pose. pts: every point in the ground frame (plus "cp", the contact
    patch), axis: the spin axis, body: (R, t) taking body (design) coordinates to the
    ground, rocker: rocker angle (rad from static), spring: spring length (mm)."""
    pts: dict
    axis: np.ndarray
    body: tuple
    rocker: float
    spring: float
    heave: float
    roll: float
    rack: float

    def to_body(self, v):
        R, t = self.body
        return R.T @ (v - t)


def body_pose(heave=0.0, roll=0.0, roll_axis_z=0.0):
    """(R, t): body coordinates -> ground. Roll in rad about +x through z = roll_axis_z."""
    R = rotation(EX, roll)
    c = np.array([0.0, 0.0, roll_axis_z])
    return R, c - R @ c + np.array([0.0, 0.0, heave])


def contact_point(wc, axis, radius):
    down = -EZ - np.dot(-EZ, axis) * axis
    return wc + radius * unit(down)


def _upright(c: Corner, q):
    ubj, lbj, tro = q[0:3], q[3:6], q[6:9]
    o, R = frame(ubj, lbj, tro)
    wc = o + R @ c._loc_wc
    axis = R @ c._loc_axis
    return wc, axis, R, o


def solve(c: Corner, heave=0.0, roll=0.0, rack=0.0, roll_axis_z=0.0, guess=None, tol=1e-10) -> State:
    """The corner's pose for a body heave (mm, + up), roll (rad) and rack travel (mm,
    + moves the left tie rod's inner end to the left)."""
    Rb, tb = body_pose(heave, roll, roll_axis_z)
    ch = {k: Rb @ c.p[k] + tb for k in CHASSIS_POINTS}
    ch["tr_i"] = ch["tr_i"] + Rb @ (rack * EY)
    L = c.lengths
    if guess is None:
        q = np.concatenate([Rb @ c.p[k] + tb for k in UPRIGHT_JOINTS])
    else:
        q = np.array(guess, float)

    def F(q):
        ubj, lbj, tro = q[0:3], q[3:6], q[6:9]
        n = np.linalg.norm
        wc, axis, _, _ = _upright(c, q)
        cp = contact_point(wc, axis, c.loaded_radius)
        return np.array([
            n(ubj - ch["uca_f"]) - L["uca_f"], n(ubj - ch["uca_r"]) - L["uca_r"],
            n(lbj - ch["lca_f"]) - L["lca_f"], n(lbj - ch["lca_r"]) - L["lca_r"],
            n(tro - ch["tr_i"]) - L["tr"], n(ubj - lbj) - L["ul"], n(ubj - tro) - L["ut"],
            n(lbj - tro) - L["lt"], cp[2]])

    for _ in range(60):
        f = F(q)
        if np.max(np.abs(f)) < tol:
            break
        J = np.empty((9, 9))
        h = 1e-6
        for i in range(9):
            dq = q.copy()
            dq[i] += h
            J[:, i] = (F(dq) - f) / h
        step = np.linalg.solve(J, -f)
        q = q + step
    else:
        raise RuntimeError(f"{c.name}: kinematics did not converge (heave {heave}, roll {roll}, rack {rack})")
    wc, axis, _R, _o = _upright(c, q)
    pts = dict(ch)
    pts.update(uca_o=q[0:3], lca_o=q[3:6], tr_o=q[6:9], wc=wc)
    pts["cp"] = contact_point(wc, axis, c.loaded_radius)
    ao, aR = c._arm_frame(pts)
    pts["rod_o"] = ao + aR @ c._loc_rod
    theta = _solve_rocker(c, pts, Rb)
    Rr = rotation(Rb @ c.rocker_axis, theta)
    piv = pts["rocker_pivot"]
    pts["rod_i"] = piv + Rr @ (Rb @ (c.p["rod_i"] - c.p["rocker_pivot"]))
    pts["spring_rocker"] = piv + Rr @ (Rb @ (c.p["spring_rocker"] - c.p["rocker_pivot"]))
    spring = float(np.linalg.norm(pts["spring_rocker"] - pts["spring_chassis"]))
    return State(pts, axis, (Rb, tb), theta, spring, heave, roll, rack)


def _solve_rocker(c: Corner, pts, Rb):
    piv = pts["rocker_pivot"]
    axis = Rb @ c.rocker_axis
    arm = Rb @ (c.p["rod_i"] - c.p["rocker_pivot"])
    th = 0.0
    for _ in range(50):
        def g(t):
            return np.linalg.norm(pts["rod_o"] - (piv + rotation(axis, t) @ arm)) - c.lengths["rod"]
        f = g(th)
        if abs(f) < 1e-10:
            return th
        d = (g(th + 1e-7) - f) / 1e-7
        th -= f / d
    raise RuntimeError(f"{c.name}: rocker did not converge")


# --- measures of a pose -------------------------------------------------------------
def camber(axis):
    return -math.degrees(math.asin(axis[2]))


def heading(axis):
    return unit(np.cross(axis, EZ))


def toe(axis):
    f = heading(axis)
    return -math.degrees(math.atan2(f[1], f[0]))


def steer(axis):
    return -toe(axis)


def kingpin(s: State):
    """KPI, caster (deg), scrub radius and mechanical trail (mm) at the ground."""
    ubj, lbj, cp = s.pts["uca_o"], s.pts["lca_o"], s.pts["cp"]
    k = unit(ubj - lbj)
    kpi = math.degrees(math.atan2(-k[1], k[2]))
    caster = math.degrees(math.atan2(-k[0], k[2]))
    g = lbj + k * (-lbj[2] / k[2])
    f = heading(s.axis)
    lat = unit(np.array([s.axis[0], s.axis[1], 0.0]))
    return kpi, caster, float(np.dot(cp - g, lat)), float(np.dot(g - cp, f)), g


def _velocity_field(c: Corner, s: State, roll_axis_z=0.0):
    """The upright's motion relative to the body per mm of bump, about pose s:
    (a, v_a, omega) in body coordinates, plus the contact-patch point (body coords)."""
    kw = {"roll": s.roll, "rack": s.rack, "roll_axis_z": roll_axis_z}
    g0 = np.concatenate([s.pts[k] for k in UPRIGHT_JOINTS])
    sp = solve(c, s.heave - D_BUMP, guess=g0, **kw)
    sm = solve(c, s.heave + D_BUMP, guess=g0, **kw)
    # the contact-patch point, fixed in the upright at pose s
    o, R = frame(*(s.pts[k] for k in UPRIGHT_JOINTS))
    loc_cp = R.T @ (s.pts["cp"] - o)
    def body_pts(st):
        o2, R2 = frame(*(st.pts[k] for k in UPRIGHT_JOINTS))
        pts = [st.pts[k] for k in UPRIGHT_JOINTS] + [o2 + R2 @ loc_cp]
        return [st.to_body(v) for v in pts]
    P, M = body_pts(sp), body_pts(sm)
    V = [(a - b) / (2 * D_BUMP) for a, b in zip(P, M)]
    X = body_pts(s)
    A = np.vstack([-_skew(X[i] - X[0]) for i in (1, 2)])
    b = np.concatenate([V[i] - V[0] for i in (1, 2)])
    w = np.linalg.lstsq(A, b, rcond=None)[0]
    return X[0], V[0], w, X[3], V[3], (sp, sm)


def _skew(r):
    return np.array([[0, -r[2], r[1]], [r[2], 0, -r[0]], [-r[1], r[0], 0]])


def _zero_velocity_point(a, va, w, base, free):
    """The point base + u*e_free[0] + v*e_free[1] whose velocity's components along
    free are zero (None if parallel arms put it at infinity)."""
    e = [np.eye(3)[i] for i in free]
    v0 = va + np.cross(w, base - a)
    M = np.array([[np.cross(w, e[j])[free[i]] for j in range(2)] for i in range(2)])
    if abs(np.linalg.det(M)) < 1e-12:
        return None
    uv = np.linalg.solve(M, -np.array([v0[free[0]], v0[free[1]]]))
    return base + uv[0] * e[0] + uv[1] * e[1]


@dataclass
class Measures:
    camber: float           # deg (to the ground)
    toe: float              # deg, + in
    kpi: float
    caster: float
    scrub: float            # mm
    trail: float            # mm
    camber_gain: float      # deg/mm of bump
    bump_steer: float       # deg toe/mm of bump
    fvic: np.ndarray | None  # front-view instant centre (ground frame)
    svic: np.ndarray | None  # side-view instant centre
    fvsa: float             # front-view swing arm (mm, contact patch to IC, inf if parallel)
    svsa: float
    jacking: float          # j = dx/dz of the contact-patch point per bump (body frame)
    motion_ratio: float     # spring / wheel
    rc_line: tuple          # (contact patch, fvic) in the ground frame, for roll centres
    state: State


def measure(c: Corner, s: State, roll_axis_z=0.0) -> Measures:
    a, va, w, cpb, vcp, (sp, sm) = _velocity_field(c, s, roll_axis_z)
    fv = _zero_velocity_point(a, va, w, np.array([cpb[0], 0.0, 0.0]), (1, 2))
    sv = _zero_velocity_point(a, va, w, np.array([0.0, cpb[1], 0.0]), (0, 2))
    R, t = s.body
    fvg = None if fv is None else R @ fv + t
    svg = None if sv is None else R @ sv + t
    cp = s.pts["cp"]
    kpi, cas, scrub, trail, _ = kingpin(s)
    mr = -(sp.spring - sm.spring) / (2 * D_BUMP)
    return Measures(
        camber=camber(s.axis), toe=toe(s.axis), kpi=kpi, caster=cas, scrub=scrub, trail=trail,
        camber_gain=(camber(sp.axis) - camber(sm.axis)) / (2 * D_BUMP),
        bump_steer=(toe(sp.axis) - toe(sm.axis)) / (2 * D_BUMP),
        fvic=fvg, svic=svg,
        fvsa=math.inf if fv is None else abs(fv[1] - cpb[1]),
        svsa=math.inf if sv is None else abs(sv[0] - cpb[0]),
        jacking=float(vcp[0] / vcp[2]), motion_ratio=float(mr),
        rc_line=(cp, fvg), state=s)


def mirror_state(s: State) -> State:
    R, t = s.body
    Mi = np.diag([1.0, -1.0, 1.0])
    return State({k: mirror(v) for k, v in s.pts.items()}, mirror(s.axis), (Mi @ R @ Mi, mirror(t)),
                 -s.rocker, s.spring, s.heave, -s.roll, -s.rack)


def roll_centre(c: Corner, heave=0.0, roll=0.0, roll_axis_z=0.0, rack=0.0):
    """Kinematic roll centre (y, z) in the ground frame, mm, for a body pose: where the
    left and right contact -> front-view IC lines cross. None if both are parallel."""
    left = measure(c, solve(c, heave, roll, rack, roll_axis_z), roll_axis_z)
    right = measure(c, solve(c, heave, -roll, -rack, roll_axis_z), roll_axis_z)
    if left.fvic is None or right.fvic is None:
        return None, left, right
    p1, d1 = left.rc_line[0][1:], left.fvic[1:] - left.rc_line[0][1:]
    p2 = mirror(right.rc_line[0])[1:]
    d2 = mirror(right.fvic)[1:] - p2
    M = np.column_stack([d1, -d2])
    if abs(np.linalg.det(M)) < 1e-12:
        return None, left, right
    t = np.linalg.solve(M, p2 - p1)[0]
    return p1 + t * d1, left, right


def static_roll_centre_z(c: Corner) -> float:
    rc, _, _ = roll_centre(c)
    return float(rc[1]) if rc is not None else 0.0


def sweep_bump(c: Corner, bumps, rack=0.0):
    """Per bump (mm, + up): camber, toe, roll-centre height and lateral position,
    motion ratio, spring length."""
    rows = []
    for b in bumps:
        rc, left, _ = roll_centre(c, heave=-b, rack=rack)
        rows.append({"bump": b, "camber": left.camber, "toe": left.toe, "rc_y": np.nan if rc is None else rc[0],
                         "rc_z": np.nan if rc is None else rc[1], "motion_ratio": left.motion_ratio,
                         "spring": left.state.spring, "camber_gain": left.camber_gain, "kpi": left.kpi,
                         "caster": left.caster, "scrub": left.scrub, "trail": left.trail, "jacking": left.jacking})
    return {k: np.array([r[k] for r in rows]) for k in rows[0]}


def sweep_roll(c: Corner, rolls_deg, roll_axis_z=None):
    """Per body roll (deg, + left side up): the left (outer in a right turn) and right
    wheels' camber to the ground, the roll centre."""
    z = static_roll_centre_z(c) if roll_axis_z is None else roll_axis_z
    rows = []
    for r in rolls_deg:
        rc, left, right = roll_centre(c, roll=math.radians(r), roll_axis_z=z)
        rows.append({"roll": r, "camber_left": left.camber, "camber_right": right.camber, "toe_left": left.toe,
                         "toe_right": right.toe, "rc_y": np.nan if rc is None else rc[0],
                         "rc_z": np.nan if rc is None else rc[1]})
    return {k: np.array([row[k] for row in rows]) for k in rows[0]}


def steer_curve(c: Corner, racks):
    """Road-wheel steer (deg, + left) of the left and right wheels per rack travel."""
    out = []
    for r in racks:
        # the right wheel at rack r is the left's mirror at -r, steering the other way
        out.append((r, steer(solve(c, rack=r).axis), -steer(solve(c, rack=-r).axis)))
    return np.array(out)


def rack_for_steer(c: Corner, angle: float, guess: float = -20.0) -> float:
    """The rack travel that steers the left wheel by `angle` deg (secant)."""
    r0, r1 = guess, guess * 1.1
    f0, f1 = steer(solve(c, rack=r0).axis) - angle, steer(solve(c, rack=r1).axis) - angle
    for _ in range(40):
        if abs(f1) < 1e-6:
            break
        r0, r1, f0 = r1, r1 - f1 * (r1 - r0) / (f1 - f0), f1
        f1 = steer(solve(c, rack=r1).axis) - angle
    return r1


def ackermann_percent(c: Corner, rack, wheelbase, track):
    """Ackermann % at a rack travel: 100 * (inner - outer) / (ideal inner - outer)."""
    _, sl, sr = steer_curve(c, [rack])[0]
    inner, outer = (sl, sr) if sl > 0 else (-sr, -sl)
    ideal_inner = math.degrees(math.atan(1 / (1 / math.tan(math.radians(outer)) - track / wheelbase)))
    return 100 * (inner - outer) / (ideal_inner - outer)
