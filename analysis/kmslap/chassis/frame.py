"""A parametric steel spaceframe: nodes and members from a small set of parameters, each
member tagged with its rules role (F.3.2.1) so `rules.py` can check it.

Axes (ISO 8855, the same as the suspension hardpoints): x forward, y left, z up, mm; origin on the
ground under the front axle centre, on the car centreline, at static ride height.

The layout is derived, front to back, from the driver:
  - the main hoop sits `main_hoop_to_rear_axle` ahead of the rear axle;
  - the 95th-percentile template's hip circle `hip_to_main_hoop` ahead of it, the pedal
    face `hip_to_pedal` ahead of the hip (F.5.6.6: >= 915), the front bulkhead just ahead
    of the pedal box at full travel plus the F.8.6.3 25 mm;
  - the steering wheel ahead of the hip, the front hoop just ahead of the wheel (F.5.7.5),
    its top above the wheel (F.5.7.4);
  - the main hoop's height solved so the helmet clears the hoop-to-hoop line by
    `helmet_clearance` (F.5.6.4.a);
  - the rear bay behind the main hoop sized for the accumulator envelope, closed by the
    rear bulkhead (F.11.3).

Node names: <station>_<place>_<L|R>, stations fb (front bulkhead), fs (front suspension
station), fh (front hoop), h (harness station), mh (main hoop), rs (rear suspension
station), rb (rear bulkhead). `Frame.chains` and `Frame.bays` name the rules features
(upper side impact member, bulkhead supports, brace supports...) as node lists, which is
what the checker reads; another frame (or a monocoque's hard points, #497) only has to
fill the same names.
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field, replace

import numpy as np

from kmslap.chassis import driver as drv
from kmslap.chassis.geom import line_point_dist_2d

STEEL_DENSITY = 7.85e-6     # kg/mm^3 (4130 / 1020 alike)
DENSITY = {"steel": STEEL_DENSITY, "aluminum": 2.70e-6}
E_STEEL = 200e3             # N/mm^2 (F.3.4.2.a)
G_STEEL = 77e3


@dataclass(frozen=True)
class Tube:
    od: float                   # mm (side for square)
    wall: float
    shape: str = "round"        # round | square
    material: str = "steel"

    @property
    def r(self) -> float:
        return self.od / 2

    @property
    def area(self) -> float:
        if self.shape == "square":
            return self.od ** 2 - (self.od - 2 * self.wall) ** 2
        return math.pi / 4 * (self.od ** 2 - (self.od - 2 * self.wall) ** 2)

    @property
    def inertia(self) -> float:
        """Area moment of inertia about the weakest axis, mm^4 (F.1.16)."""
        i = self.od - 2 * self.wall
        if self.shape == "square":
            return (self.od ** 4 - i ** 4) / 12
        return math.pi / 64 * (self.od ** 4 - i ** 4)

    @property
    def torsion(self) -> float:
        """Torsion constant J, mm^4 (thin-wall Bredt for square)."""
        if self.shape == "square":
            b = self.od - self.wall
            return b ** 3 * self.wall
        return 2 * self.inertia

    @property
    def mass_per_mm(self) -> float:
        return self.area * DENSITY[self.material]

    def __str__(self):
        return f"{'' if self.shape == 'round' else 'sq '}{self.od:g} x {self.wall:g} {self.material}"


# default tubes for each F.3.4.1 size (common imperial round tube)
TUBES = {
    "A": Tube(25.4, 2.4),        # 1.0 x 0.095
    "B": Tube(25.4, 1.65),       # 1.0 x 0.065
    "C": Tube(25.4, 1.25),       # 1.0 x 0.049
    "D": Tube(34.9, 1.25),       # 1.375 x 0.049
}

# F.3.2.1: role -> (table letter, steel size, aluminium permitted)
ROLES = {
    "front_bulkhead": ("a", "B", True),
    "front_bulkhead_support": ("b", "C", True),
    "front_bulkhead_brace": ("b", "C", True),          # F.8.4.3.a diagonal / X: "meets F.3.2.1.b"
    "front_hoop": ("c", "A", True),
    "front_hoop_bracing": ("d", "B", True),
    "side_impact": ("e", "B", True),
    "bent_upper_side_impact": ("f", "D", True),
    "main_hoop": ("g", "A", False),
    "main_hoop_bracing": ("h", "B", False),
    "main_hoop_bracing_support": ("i", "C", True),
    "harness_attachment": ("j", "B", True),
    "shoulder_harness_bar": ("k", "A", False),
    "shoulder_harness_bar_bracing": ("l", "C", True),
    "battery_protection": ("m", "B", True),
    "component_protection": ("n", "C", True),
    "structural": ("o", "C", True),
    "rear_impact": ("m", "B", True),                    # F.11.3.1: SIS-Equivalent within 100 mm of the pack
}
PRIMARY_ROLES = {k for k in ROLES if k not in ("component_protection",)}
_ORDER = "CBA"                                          # weakest .. strongest of the round-tube sizes


def size_for(roles) -> str:
    sizes = [ROLES[r][1] for r in roles]
    if "D" in sizes:
        return "D"
    return max(sizes, key=_ORDER.index)


@dataclass
class Member:
    name: str
    a: str
    b: str
    roles: tuple
    tube: Tube
    piece: str = ""             # members of one continuous tube share a piece name

    def __post_init__(self):
        self.piece = self.piece or self.name


@dataclass
class Params:
    """Every length in mm, angles in degrees."""
    # wheels and ride (V.1, V.4)
    wheelbase: float = 1550.0
    track_front: float = 1200.0
    track_rear: float = 1180.0
    tire_radius: float = 203.2          # 16 x 7.5-10 (Hoosier R20/LC0 class)
    tire_width: float = 190.0
    rim_diameter: float = 254.0         # 10 in
    ground_clearance: float = 60.0      # ground to the bottom of the lower SIS tubes (V.1.4.2)
    # driver (F.5.6.5-6)
    main_hoop_to_rear_axle: float = 350.0
    hip_to_main_hoop: float = 600.0
    hip_height: float = 205.0           # hip circle centre above the ground
    torso_angle: float = 40.0           # from vertical (T.2.1: > 30 is Reclined)
    neck_angle: float = 10.0
    hip_to_pedal: float = 950.0         # hip centre to the rearmost pedal face (>= 915)
    driver_mass: float = 78.0
    # controls
    pedal_box_depth: float = 140.0      # pedal face to the front of the pedal box at full travel
    pedal_clearance: float = 30.0       # to the bulkhead / AIP (F.8.6.3: >= 25)
    steering_wheel_ahead_of_hip: float = 420.0
    steering_wheel_height: float = 610.0
    steering_wheel_diameter: float = 250.0
    steering_wheel_rim: float = 30.0
    front_hoop_ahead_of_wheel: float = 110.0   # FH centreline ahead of the rim's front face
    front_hoop_margin: float = 15.0     # FH top surface above the wheel top
    # hoops
    helmet_clearance: float = 60.0      # target for F.5.6.4.a (>= 50); sets the main hoop height
    main_hoop_top: float | None = None  # top surface; None: solved from helmet_clearance
    main_hoop_brace_drop: float = 100.0 # brace node below the top surface (F.5.9.4: <= 160)
    hoop_bend_radius: float = 80.0      # F.5.2.1: >= 3 x OD
    fh_bottom_hw: float = 260.0         # half widths (tube centres)
    fh_top_hw: float = 150.0
    mh_bottom_hw: float = 240.0
    mh_brace_hw: float = 190.0
    mh_top_hw: float = 160.0
    sis_hw_front: float = 300.0         # upper SIS at the front hoop
    sis_hw_main: float = 305.0          # upper SIS at the main hoop
    upper_sis_height: float = 325.0     # its top edge above the lower SIS's lowest bottom (F.6.4.4: 290-345)
    shoulder_bar_height: float = 640.0  # centre, above ground
    shoulder_belt_spacing: float = 200.0  # T.2.6.2: 175-235
    # front box
    fb_hw: float = 200.0
    fb_bottom: float = 75.0
    fb_top: float = 455.0
    fbs_hw: float = 240.0               # upper bulkhead support at the front hoop
    front_station: float = 150.0        # fs: ahead of the front axle (front pickups)
    # rear bay
    rear_hw: float = 245.0
    pack_size: tuple = (467.0, 384.0, 305.0)   # accumulator envelope L x W x H (kmslap accumulator layout)
    pack_gap_front: float = 40.0        # main hoop rear surface to the pack
    pack_gap_rear: float = 25.0         # pack to the rear bulkhead front surface (F.11.4.2: >= 25 total)
    rear_station_ahead_of_axle: float = 150.0
    rear_pickup_station: float | None = None   # rr: x from the rear axle (negative: behind) for the
                                               # rear wishbones' rear legs; None: no rr station
    lap_mount_behind_hip: float = 50.0
    tubes: dict = field(default_factory=lambda: dict(TUBES))   # by size letter
    tube_overrides: dict = field(default_factory=dict)          # member name prefix -> Tube

    def with_(self, **kw) -> "Params":
        return replace(self, **kw)


@dataclass
class Layout:
    """The derived stations (x) and heights (z), mm."""
    x_ra: float
    x_mh: float
    x_fh: float
    x_fb: float
    x_fs: float
    x_h: float
    x_rs: float
    x_rb: float
    z_bot: float                # lower rail centres
    z_sis: float                # upper SIS centres
    fh_top: float               # FH top surface
    mh_top: float               # MH top surface
    pedal_x: float              # rearmost pedal face
    pedal_front: float          # front of the pedal box at full travel
    sw: tuple                   # steering wheel centre (x, z)
    sw_front: float             # rim front face x
    pack_x: tuple               # (rear, front)
    pack_z: tuple
    template: drv.Template
    x_rr: float | None = None


def solve_main_hoop(t: drv.Template, fh_top: tuple, x_mh: float, clearance: float) -> float:
    """Lowest main hoop top surface for which the helmet clears the line from the main hoop
    top to the front hoop top by `clearance` (F.5.6.4.a)."""
    need = drv.HEAD_D / 2 + clearance
    lo, hi = t.helmet_top, 2500.0

    def dist(z):    # helmet centre below the line: positive
        return -line_point_dist_2d((x_mh, z), fh_top, t.head) if fh_top[0] > x_mh else 0
    for _ in range(60):
        mid = (lo + hi) / 2
        if dist(mid) >= need:
            hi = mid
        else:
            lo = mid
    return hi


def layout(p: Params) -> Layout:
    rA, rB = p.tubes["A"].r, p.tubes["B"].r
    x_ra = -p.wheelbase
    x_mh = x_ra + p.main_hoop_to_rear_axle
    hip = (x_mh + p.hip_to_main_hoop, p.hip_height)
    t = drv.template(hip, p.torso_angle, p.neck_angle)
    pedal_x = hip[0] + p.hip_to_pedal
    pedal_front = pedal_x + p.pedal_box_depth
    x_fb = pedal_front + p.pedal_clearance + rB
    sw = (hip[0] + p.steering_wheel_ahead_of_hip, p.steering_wheel_height)
    sw_front = sw[0] + p.steering_wheel_rim / 2
    x_fh = sw_front + p.front_hoop_ahead_of_wheel
    z_bot = p.ground_clearance + p.tubes["B"].r
    z_sis = p.ground_clearance + p.upper_sis_height - p.tubes["B"].r
    fh_top = sw[1] + p.steering_wheel_diameter / 2 + p.front_hoop_margin
    mh_top = p.main_hoop_top or solve_main_hoop(t, (x_fh, fh_top), x_mh, p.helmet_clearance)
    L, W, H = p.pack_size
    pack_front = x_mh - rA - p.pack_gap_front
    pack_rear = pack_front - L
    x_rb = pack_rear - p.pack_gap_rear - rB
    pack_z0 = z_bot + p.tubes["B"].r + 10.0
    return Layout(x_ra, x_mh, x_fh, x_fb, p.front_station,
                  hip[0] - p.lap_mount_behind_hip, x_ra + p.rear_station_ahead_of_axle, x_rb,
                  z_bot, z_sis, fh_top, mh_top, pedal_x, pedal_front, sw, sw_front,
                  (pack_rear, pack_front), (pack_z0, pack_z0 + H), t,
                  None if p.rear_pickup_station is None else x_ra + p.rear_pickup_station)


@dataclass
class Frame:
    params: Params
    lay: Layout
    nodes: dict = field(default_factory=dict)          # name -> np.array([x, y, z])
    members: list = field(default_factory=list)
    chains: dict = field(default_factory=dict)         # feature -> [node, ...]
    bays: dict = field(default_factory=dict)           # side panel -> boundary [node, ...]
    attachments: dict = field(default_factory=dict)    # hardpoint -> (node, offset mm)
    construction: str = "tube_frame"

    def p(self, name) -> np.ndarray:
        return self.nodes[name]

    def member(self, name) -> Member:
        return next(m for m in self.members if m.name == name)

    def with_role(self, role) -> list[Member]:
        return [m for m in self.members if role in m.roles]

    def at(self, node) -> list[Member]:
        return [m for m in self.members if node in (m.a, m.b)]

    def between(self, a, b) -> Member | None:
        return next((m for m in self.members if {m.a, m.b} == {a, b}), None)

    def length(self, m: Member) -> float:
        return float(np.linalg.norm(self.nodes[m.b] - self.nodes[m.a]))

    @property
    def mass(self) -> float:
        return sum(self.length(m) * m.tube.mass_per_mm for m in self.members)

    @property
    def cg(self) -> np.ndarray:
        return sum(self.length(m) * m.tube.mass_per_mm * (self.nodes[m.a] + self.nodes[m.b]) / 2
                   for m in self.members) / self.mass

    def inertia(self) -> np.ndarray:
        """Ixx, Iyy, Izz about the frame CG, kg mm^2 (members as slender rods)."""
        c, out = self.cg, np.zeros(3)
        for m in self.members:
            a, b = self.nodes[m.a] - c, self.nodes[m.b] - c
            mass = self.length(m) * m.tube.mass_per_mm
            # integral over the rod of (|r|^2 - r_k^2): rod of points a + s (b - a)
            for k in range(3):
                o = [i for i in range(3) if i != k]
                out[k] += mass * sum((a[i] ** 2 + a[i] * b[i] + b[i] ** 2) / 3 for i in o)
        return out

    def primary(self) -> list[Member]:
        return [m for m in self.members if set(m.roles) & PRIMARY_ROLES]

    def add(self, name, a, b, roles, piece=""):
        roles = (roles,) if isinstance(roles, str) else tuple(roles)
        tube = next((t for pre, t in self.params.tube_overrides.items() if name.startswith(pre)), None)
        self.members.append(Member(name, a, b, roles, tube or self.params.tubes[size_for(roles)], piece))

    def split(self, m: Member, node: str):
        """Put `node` (already in nodes) on member m, keeping its piece."""
        self.members.remove(m)
        self.members += [Member(f"{m.name}~a", m.a, node, m.roles, m.tube, m.piece),
                         Member(f"{m.name}~b", node, m.b, m.roles, m.tube, m.piece)]
        for chain in self.chains.values():
            for i in range(len(chain) - 1):
                if {chain[i], chain[i + 1]} == {m.a, m.b}:
                    chain.insert(i + 1, node)
                    break
        for bay in self.bays.values():
            n = len(bay)
            for i in range(n):
                if {bay[i], bay[(i + 1) % n]} == {m.a, m.b}:
                    bay.insert(i + 1, node)
                    break

    def envelope_top(self, x: float) -> float:
        """Top of the Component Envelope (F.1.15) on the centreline at x: planes from the main
        hoop top to the front bulkhead top and to the rearmost triangulated tube."""
        L = self.lay
        fb = self.params.fb_top + self.params.tubes["B"].r
        rb = self.lay.z_sis + self.params.tubes["B"].r
        pts = [(L.x_rb, rb), (L.x_mh, L.mh_top), (L.x_fb, fb)]
        return float(np.interp(x, [q[0] for q in pts], [q[1] for q in pts]))

    def floor_z(self, x: float) -> float:
        """Top surface of the lower rails at x (cockpit floor level)."""
        xs = [self.lay.x_rb, self.lay.x_mh, self.lay.x_fh, self.lay.x_fb]
        zs = [self.nodes[f"{s}_bot_L"][2] for s in ("rb", "mh", "fh", "fb")]
        return float(np.interp(x, xs, zs)) + self.params.tubes["B"].r


def _lerp(p, q, x):
    t = (x - p[0]) / (q[0] - p[0])
    return p + t * (q - p)


def build(p: Params | None = None, hardpoints: dict | None = None, attach_tol: float = 60.0) -> Frame:
    """The frame for these parameters; with `hardpoints` ({name: xyz}, frame-side suspension
    points, left side), each is put on the nearest node or member (split there) when within
    `attach_tol`, and recorded in Frame.attachments with its bracket offset."""
    p = p or Params()
    L = layout(p)
    f = Frame(p, L)
    N = f.nodes
    rA = p.tubes["A"].r
    for s, side in ((1, "L"), (-1, "R")):
        def P(x, y, z):
            return np.array([x, s * y, z], float)
        N[f"fb_bot_{side}"] = P(L.x_fb, p.fb_hw, p.fb_bottom)
        N[f"fb_top_{side}"] = P(L.x_fb, p.fb_hw, p.fb_top)
        N[f"fh_bot_{side}"] = P(L.x_fh, p.fh_bottom_hw, L.z_bot)
        N[f"fh_sis_{side}"] = P(L.x_fh, p.sis_hw_front, L.z_sis)
        N[f"fh_fbs_{side}"] = P(L.x_fh, p.fbs_hw, p.fb_top)
        N[f"fh_top_{side}"] = P(L.x_fh, p.fh_top_hw, L.fh_top - p.tubes["A"].r)
        N[f"fs_bot_{side}"] = _lerp(N[f"fh_bot_{side}"], N[f"fb_bot_{side}"], L.x_fs)
        N[f"fs_top_{side}"] = _lerp(N[f"fh_fbs_{side}"], N[f"fb_top_{side}"], L.x_fs)
        N[f"mh_bot_{side}"] = P(L.x_mh, p.mh_bottom_hw, L.z_bot)
        N[f"mh_sis_{side}"] = P(L.x_mh, p.sis_hw_main, L.z_sis)
        N[f"mh_br_{side}"] = P(L.x_mh, p.mh_brace_hw, L.mh_top - p.main_hoop_brace_drop)
        N[f"mh_top_{side}"] = P(L.x_mh, p.mh_top_hw, L.mh_top - rA)
        sis, br = N[f"mh_sis_{side}"], N[f"mh_br_{side}"]
        N[f"mh_sb_{side}"] = sis + (p.shoulder_bar_height - sis[2]) / (br[2] - sis[2]) * (br - sis)
        N[f"h_bot_{side}"] = _lerp(N[f"fh_bot_{side}"], N[f"mh_bot_{side}"], L.x_h)
        N[f"rb_bot_{side}"] = P(L.x_rb, p.rear_hw, L.z_bot)
        N[f"rb_top_{side}"] = P(L.x_rb, p.rear_hw, L.z_sis)
        N[f"rs_bot_{side}"] = _lerp(N[f"mh_bot_{side}"], N[f"rb_bot_{side}"], L.x_rs)
        N[f"rs_top_{side}"] = _lerp(N[f"mh_sis_{side}"], N[f"rb_top_{side}"], L.x_rs)
        if L.x_rr is not None:
            N[f"rr_bot_{side}"] = _lerp(N[f"mh_bot_{side}"], N[f"rb_bot_{side}"], L.x_rr)
            N[f"rr_top_{side}"] = _lerp(N[f"mh_sis_{side}"], N[f"rb_top_{side}"], L.x_rr)

    for side in "LR":
        def n(k):
            return f"{k}_{side}"
        # front box: bulkhead supports (F.6.2)
        f.add(n("fbs_lower_front"), n("fb_bot"), n("fs_bot"), "front_bulkhead_support", n("fbs_lower"))
        f.add(n("fbs_lower_rear"), n("fs_bot"), n("fh_bot"), "front_bulkhead_support", n("fbs_lower"))
        f.add(n("fbs_upper_front"), n("fb_top"), n("fs_top"), "front_bulkhead_support", n("fbs_upper"))
        f.add(n("fbs_upper_rear"), n("fs_top"), n("fh_fbs"), "front_bulkhead_support", n("fbs_upper"))
        f.add(n("fbs_vertical"), n("fs_bot"), n("fs_top"), "front_bulkhead_support")
        f.add(n("fbs_diag_front"), n("fs_bot"), n("fb_top"), "front_bulkhead_support")
        f.add(n("fbs_diag_rear_lo"), n("fs_bot"), n("fh_sis"), "front_bulkhead_support")
        f.add(n("fbs_diag_rear_hi"), n("fs_bot"), n("fh_fbs"), "front_bulkhead_support")
        # front hoop bracing (F.6.3)
        f.add(n("fh_brace"), n("fh_top"), n("fb_top"), "front_hoop_bracing")
        # side impact structure (F.6.4)
        f.add(n("sis_upper"), n("fh_sis"), n("mh_sis"), "side_impact")
        f.add(n("sis_lower_front"), n("fh_bot"), n("h_bot"), ("side_impact", "harness_attachment"), n("sis_lower"))
        f.add(n("sis_lower_rear"), n("h_bot"), n("mh_bot"), ("side_impact", "harness_attachment"), n("sis_lower"))
        f.add(n("sis_diag_front"), n("fh_sis"), n("h_bot"), "side_impact")
        f.add(n("sis_diag_rear"), n("h_bot"), n("mh_sis"), "side_impact")
        # main hoop bracing and supports (F.5.9, F.6.6); rear bay = pack protection (F.11.2)
        f.add(n("mh_brace"), n("mh_br"), n("rb_top"), "main_hoop_bracing")
        sup = ("main_hoop_bracing_support", "battery_protection")
        f.add(n("rear_upper_front"), n("mh_sis"), n("rs_top"), sup, n("rear_upper"))
        f.add(n("rear_lower_front"), n("mh_bot"), n("rs_bot"), sup, n("rear_lower"))
        f.add(n("rear_vertical"), n("rs_bot"), n("rs_top"), sup)
        f.add(n("rear_diag_front"), n("mh_bot"), n("rs_top"), sup)
        rear = ["rs", "rr", "rb"] if L.x_rr is not None else ["rs", "rb"]
        for k, (a_, b_) in enumerate(zip(rear, rear[1:])):
            sfx = "" if k == 0 else str(k + 1)
            f.add(n(f"rear_upper_rear{sfx}"), n(f"{a_}_top"), n(f"{b_}_top"), sup, n("rear_upper"))
            f.add(n(f"rear_lower_rear{sfx}"), n(f"{a_}_bot"), n(f"{b_}_bot"), sup, n("rear_lower"))
            f.add(n(f"rear_diag_rear{sfx}"), n(f"{a_}_bot"), n(f"{b_}_top"), sup)
            if b_ == "rr":
                f.add(n("rear_vertical2"), n("rr_bot"), n("rr_top"), sup)
        f.add(n("rb_side"), n("rb_bot"), n("rb_top"), ("rear_impact",) + sup)

    # hoops: one continuous tube each
    fh = ["fh_bot_L", "fh_sis_L", "fh_fbs_L", "fh_top_L", "fh_top_R", "fh_fbs_R", "fh_sis_R", "fh_bot_R"]
    mh = ["mh_bot_L", "mh_sis_L", "mh_sb_L", "mh_br_L", "mh_top_L", "mh_top_R", "mh_br_R", "mh_sb_R",
          "mh_sis_R", "mh_bot_R"]
    for k in range(len(fh) - 1):
        f.add(f"front_hoop_{k}", fh[k], fh[k + 1], "front_hoop", "front_hoop")
    for k in range(len(mh) - 1):
        f.add(f"main_hoop_{k}", mh[k], mh[k + 1], "main_hoop", "main_hoop")
    # cross members
    f.add("fb_bottom", "fb_bot_L", "fb_bot_R", "front_bulkhead")
    f.add("fb_top", "fb_top_L", "fb_top_R", "front_bulkhead")
    f.add("fb_side_L", "fb_bot_L", "fb_top_L", "front_bulkhead")
    f.add("fb_side_R", "fb_bot_R", "fb_top_R", "front_bulkhead")
    fb_w = 2 * p.fb_hw + 2 * p.tubes["B"].r
    fb_h = p.fb_top - p.fb_bottom + 2 * p.tubes["B"].r
    if fb_w > 400 or fb_h > 350:        # F.8.4.3.a
        f.add("fb_diagonal", "fb_bot_L", "fb_top_R", "front_bulkhead_brace")
    f.add("fs_floor", "fs_bot_L", "fs_bot_R", "structural")
    f.add("fs_top_cross", "fs_top_L", "fs_top_R", "structural")
    f.add("fbox_floor_diag_front", "fb_bot_L", "fs_bot_R", "structural")
    f.add("fbox_floor_diag_rear", "fs_bot_R", "fh_bot_L", "structural")
    f.add("fh_floor", "fh_bot_L", "fh_bot_R", "structural")
    f.add("harness_bar", "h_bot_L", "h_bot_R", "harness_attachment")
    f.add("cockpit_floor_diag_front", "fh_bot_L", "h_bot_R", "structural")
    f.add("cockpit_floor_diag_rear", "h_bot_R", "mh_bot_L", "structural")
    f.add("mh_floor", "mh_bot_L", "mh_bot_R", "structural")
    f.add("shoulder_bar", "mh_sb_L", "mh_sb_R", "shoulder_harness_bar")
    f.add("rs_floor", "rs_bot_L", "rs_bot_R", "battery_protection")
    f.add("rear_floor_diag_front", "mh_bot_L", "rs_bot_R", "structural")
    if L.x_rr is not None:
        f.add("rr_floor", "rr_bot_L", "rr_bot_R", "battery_protection")
        f.add("rear_floor_diag_rear", "rs_bot_R", "rr_bot_L", "structural")
        f.add("rear_floor_diag_rear2", "rr_bot_L", "rb_bot_R", "structural")
    else:
        f.add("rear_floor_diag_rear", "rs_bot_R", "rb_bot_L", "structural")
    f.add("rb_top", "rb_top_L", "rb_top_R", "rear_impact")
    f.add("rb_bottom", "rb_bot_L", "rb_bot_R", "rear_impact")
    f.add("rb_diagonal", "rb_top_L", "rb_bot_R", "rear_impact")

    mids = ["rs", "rr"] if L.x_rr is not None else ["rs"]
    for side in "LR":
        def n(k):
            return f"{k}_{side}"
        f.chains |= {
            n("upper_sis"): [n("fh_sis"), n("mh_sis")],
            n("lower_sis"): [n("fh_bot"), n("h_bot"), n("mh_bot")],
            n("fb_support_upper"): [n("fb_top"), n("fs_top"), n("fh_fbs")],
            n("fb_support_lower"): [n("fb_bot"), n("fs_bot"), n("fh_bot")],
            n("fh_brace"): [n("fh_top"), n("fb_top")],
            n("mh_brace"): [n("mh_br"), n("rb_top")],
            n("mh_brace_support_upper"): [n("rb_top")] + [n(f"{s_}_top") for s_ in mids[::-1]] + [n("mh_sis")],
            n("mh_brace_support_lower"): [n("rb_top")] + [n(f"{s_}_bot") for s_ in mids[::-1]] + [n("mh_bot")],
            n("rear_upper"): [n("mh_sis")] + [n(f"{s_}_top") for s_ in mids] + [n("rb_top")],
            n("rear_lower"): [n("mh_bot")] + [n(f"{s_}_bot") for s_ in mids] + [n("rb_bot")],
        }
        f.bays |= {
            n("side_impact"): [n("fh_bot"), n("h_bot"), n("mh_bot"), n("mh_sis"), n("fh_sis")],
            n("fb_support_front"): [n("fs_bot"), n("fb_bot"), n("fb_top"), n("fs_top")],
            n("fb_support_rear"): [n("fh_bot"), n("fs_bot"), n("fs_top"), n("fh_fbs"), n("fh_sis")],
            n("mh_brace_support"): [n("mh_bot"), n("rs_bot"), n("rs_top"), n("mh_sis")],
        }
        for k, (a_, b_) in enumerate(zip(mids, mids[1:] + ["rb"])):
            f.bays[n(f"rear_bay{'' if k == 0 else k + 1}")] = [n(f"{a_}_bot"), n(f"{b_}_bot"), n(f"{b_}_top"),
                                                               n(f"{a_}_top")]
    f.chains |= {"front_hoop": fh, "main_hoop": mh, "shoulder_bar": ["mh_sb_L", "mh_sb_R"],
                 "rb_upper": ["rb_top_L", "rb_top_R"], "rb_lower": ["rb_bot_L", "rb_bot_R"],
                 "rb_diagonal": ["rb_top_L", "rb_bot_R"],
                 "front_bulkhead": ["fb_bot_L", "fb_top_L", "fb_top_R", "fb_bot_R"]}
    if hardpoints:
        attach(f, hardpoints, attach_tol)
    return f


def attach(f: Frame, points: dict, tol: float = 60.0):
    """Put each frame-side hardpoint on the frame. Frame.attachments[name] =
    (node, bracket offset mm, how), how one of:
      "node"            within 15 mm of an existing node;
      "member <name>"   within `tol` of a member: a node is added there (the member split),
                        the offset is the bracket's;
      "stubs <mm>"      farther: a node at the point, tied by two new size-C tubes to the
                        two nearest nodes (placeholders for a pickup structure to design;
                        the total stub length is given).
    """
    for name, xyz in points.items():
        q = np.asarray(xyz, float)
        node, d = min(((k, float(np.linalg.norm(v - q))) for k, v in f.nodes.items()), key=lambda t: t[1])
        if d <= 15.0:
            f.attachments[name] = (node, d, "node")
            continue
        best = None
        for m in f.members:
            a, b = f.nodes[m.a], f.nodes[m.b]
            t = float(np.clip(np.dot(q - a, b - a) / np.dot(b - a, b - a), 0, 1))
            foot = a + t * (b - a)
            dist = float(np.linalg.norm(foot - q))
            if best is None or dist < best[0]:
                best = (dist, m, t, foot)
        dist, m, t, foot = best
        if dist <= tol and 0.02 < t < 0.98:
            nn = f"hp_{name}"
            f.nodes[nn] = foot
            f.split(m, nn)
            f.attachments[name] = (nn, dist, f"member {m.name}")
        elif dist <= tol:
            end = m.a if t < 0.5 else m.b
            f.attachments[name] = (end, float(np.linalg.norm(f.nodes[end] - q)), "node")
        else:
            nn = f"hp_{name}"
            near = sorted(f.nodes, key=lambda k: float(np.linalg.norm(f.nodes[k] - q)))[:2]
            f.nodes[nn] = q
            total = 0.0
            for k, other in enumerate(near):
                f.add(f"stub_{name}_{k}", nn, other, "structural")
                total += float(np.linalg.norm(f.nodes[other] - q))
            f.attachments[name] = (nn, 0.0, f"stubs {total:.0f}")
