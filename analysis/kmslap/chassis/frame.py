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
  - rev 2 (tq #504): the accumulator behind the seat, between the driver's back and the
    main hoop, inside the side impact structure (`pack_place = "seatback"`); the rear box
    behind the main hoop is short (the rear wishbones' legs, the rocker, the rear
    bulkhead on the rear legs) and narrows hard to the pickups. `pack_place = "rear"` is
    rev 1's layout (the pack behind the main hoop, the rear box sized around it).

The suspension boxes are built around the suspension's frame-side points: each wishbone
station is a kinked "vertical" through its lower and upper pickup nodes, the rockers sit
on the top rails and the transverse dampers meet end to end on a node on the
centreline, every side bay triangulated (F.1.17) with diagonals that end on the pickup
nodes, so each pickup is on a node, not mid-tube.

Node names: <station>_<place>_<L|R>, stations fb (front bulkhead), fs / fa / fr (front
wishbones' front legs / rocker / rear legs), fh (front hoop), h (harness station), mh
(main hoop), rs / ra (rear front legs / rocker), rb (rear bulkhead, on the rear legs);
places bot, uca (upper wishbone pickup), top, sis, ...; fa_damper and ra_damper are the
centreline damper nodes. `Frame.chains` and `Frame.bays` name the rules features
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


# default tubes for each F.3.4.1 size (common imperial round tube). Rev 2 (tq #504): the
# lightest common tube that meets each size, the larger OD where it is no heavier (a 1.25 in
# x 0.049 meets size B at 0.94 kg/m against 0.97 for 1.0 x 0.065, with 57 % more I; a
# 1.125 x 0.083 meets A at the 1.0 x 0.095's mass with 33 % more I, bent at >= 3 x OD).
# E is the non-primary tube (floor, top and damper members the rules don't size).
TUBES = {
    "A": Tube(28.575, 2.11),     # 1.125 x 0.083
    "B": Tube(31.75, 1.245),     # 1.25 x 0.049
    "C": Tube(25.4, 1.245),      # 1.0 x 0.049
    "D": Tube(34.925, 1.245),    # 1.375 x 0.049
    "E": Tube(25.4, 0.889),      # 1.0 x 0.035 (non-primary)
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
    "non_primary": ("-", "E", True),                    # not required by the rules: floor, top, damper members
}
PRIMARY_ROLES = {k for k in ROLES if k not in ("component_protection", "non_primary")}
_ORDER = "ECBA"                                         # weakest .. strongest of the round-tube sizes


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
    """Every length in mm, angles in degrees. The defaults are rev 2 (tq #504): wheelbase
    1535, tracks 1200/1200, the accumulator behind the seat ahead of the main hoop, a short
    rear box that only carries the rear suspension, the inverters and the low voltage."""
    # wheels and ride (V.1, V.4)
    wheelbase: float = 1535.0
    track_front: float = 1200.0
    track_rear: float = 1200.0
    tire_radius: float = 203.0          # 16 x 7.5-10 (Hoosier R20/LC0 class), loaded
    tire_width: float = 190.0
    rim_diameter: float = 254.0         # 10 in
    ground_clearance: float = 50.0      # ground to the bottom of the lower SIS tubes (V.1.4.2)
    # driver (F.5.6.5-6)
    main_hoop_to_rear_axle: float = 315.0
    hip_to_main_hoop: float = 631.0     # the head restraint just ahead of the main hoop (45 deg torso)
    hip_height: float = 190.0           # hip circle centre above the ground: on the floor tubes + a thin seat
    torso_angle: float = 45.0           # from vertical (T.2.1: > 30 is Reclined); steeply reclined, low hoops
    neck_angle: float = 10.0
    hip_to_pedal: float = 950.0         # hip centre to the rearmost pedal face (>= 915)
    driver_mass: float = 78.0
    # controls
    pedal_box_depth: float = 140.0      # pedal face to the front of the pedal box at full travel
    pedal_clearance: float = 30.0       # to the bulkhead / AIP (F.8.6.3: >= 25)
    steering_wheel_ahead_of_hip: float = 420.0
    steering_wheel_height: float = 615.0
    steering_wheel_diameter: float = 250.0
    steering_wheel_rim: float = 30.0
    front_hoop_ahead_of_wheel: float = 80.0    # FH centreline ahead of the rim's front face
    front_hoop_margin: float = 15.0     # FH top surface above the wheel top
    # hoops
    helmet_clearance: float = 60.0      # target for F.5.6.4.a (>= 50); sets the main hoop height
    main_hoop_top: float | None = None  # top surface; None: solved from helmet_clearance
    main_hoop_brace_drop: float = 150.0 # brace node below the top surface (F.5.9.4: <= 160)
    hoop_bend_radius: float = 90.0      # F.5.2.1: >= 3 x OD (28.6 mm hoops)
    fh_bottom_hw: float = 335.0         # half widths (tube centres): the cockpit is a parallel box
    fh_top_hw: float = 150.0
    mh_bottom_hw: float = 335.0         # the pack (581 wide) sits between the main hoop legs, 25 mm clear
    mh_brace_hw: float = 190.0
    mh_top_hw: float = 160.0
    sis_hw_front: float = 335.0         # upper SIS at the front hoop (parallel sides: the pack is beside it)
    sis_hw_main: float = 335.0          # upper SIS at the main hoop
    upper_sis_height: float = 325.0     # its top edge above the lower SIS's lowest bottom (F.6.4.4: 290-345)
    shoulder_bar_height: float = 640.0  # centre, above ground
    shoulder_belt_spacing: float = 200.0  # T.2.6.2: 175-235
    # front box: bulkhead, then the stations of the front wishbones' legs and the rocker
    # (x from the front axle; aligned_params takes them from the hardpoints), the front hoop
    fb_hw: float = 175.0
    fb_bottom: float = 90.0
    fb_top: float = 470.0               # T.1.2: the 350 mm template over the front box floor tubes
    fbs_hw: float = 280.0               # upper bulkhead support at the front hoop
    front_station: float = 105.0        # fs: the front legs
    front_rear_station: float = -15.0   # fr: the rear legs
    front_rocker_station: float = 45.0  # fa: the rocker pivots and the damper node
    # rear box: the rear wishbones' front legs (rs), the rocker (ra), the rear legs and toe
    # links on the rear bulkhead (rb), x from the rear axle
    rear_hw: float = 200.0              # rear bulkhead top half width
    rear_station_ahead_of_axle: float = 75.0
    rear_rocker_station: float = 0.0
    rear_pickup_station: float = -75.0
    # pickups: each frame-side point sits on a node through a tab / clevis
    pickup_tab: float = 20.0            # wishbone and toe-link clevis, inboard of the pin
    rocker_tab: float = 25.0            # rocker pivot above its node on the top rail
    node_tol: float = 40.0              # a pickup within this of a node is on it (tab)
    # accumulator: where it goes and its envelope as placed (x, y, z)
    pack_place: str = "seatback"        # seatback (behind the seat, ahead of the main hoop) | rear
    pack_size: tuple = (291.0, 581.0, 188.0)
    pack_clearance: float = 25.0        # to the impact structure (F.11.4.2)
    pack_gap_rear: float = 25.0         # rear pack: to the rear bulkhead
    pack_bay_top: bool = True           # seatback: X over the pack at the upper SIS height
    lap_mount_behind_hip: float = 80.0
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
    x_rr: float | None = None   # (rev 1 only)
    x_fr: float = 0.0
    x_fa: float = 0.0
    x_rk: float = 0.0           # rear rocker station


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
    pack_z0 = z_bot + p.tubes["B"].r + 10.0
    x_rb = x_ra + p.rear_pickup_station
    if p.pack_place == "rear":           # rev 1: behind the main hoop, the rear box around it
        pack_front = x_mh - rA - p.pack_clearance
        pack_rear = pack_front - L
        x_rb = min(x_rb, pack_rear - p.pack_gap_rear - rB)
    else:                                # behind the seat, ahead of the main hoop
        pack_rear = x_mh + rA + p.pack_clearance
        pack_front = pack_rear + L
    return Layout(x_ra, x_mh, x_fh, x_fb, p.front_station, hip[0] - p.lap_mount_behind_hip,
                  x_ra + p.rear_station_ahead_of_axle, x_rb, z_bot, z_sis, fh_top, mh_top, pedal_x, pedal_front,
                  sw, sw_front, (pack_rear, pack_front), (pack_z0, pack_z0 + H), t, None,
                  p.front_rear_station, p.front_rocker_station, x_ra + p.rear_rocker_station)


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

    def add(self, name, a, b, roles, piece="", tube: Tube | None = None):
        """A member; its tube: an override by name prefix, else `tube`, else its roles' size."""
        roles = (roles,) if isinstance(roles, str) else tuple(roles)
        over = next((t for pre, t in self.params.tube_overrides.items() if name.startswith(pre)), None)
        self.members.append(Member(name, a, b, roles, over or tube or self.params.tubes[size_for(roles)], piece))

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


TORSO_R = 110.0             # driver.body's torso capsule radius
SEAT_SHELL = 25.0           # seat back shell + padding between the torso and a tube


def pack_bay_top_x(p: Params, L: Layout) -> float | None:
    """x of the station on the upper SIS that closes the top of the pack bay: the most
    forward x (ahead of the main hoop) where a cross tube at the upper SIS height clears
    the driver's torso (template hip -> shoulder line, capsule radius 110 mm) by the seat
    shell; None if there is no room 150 mm ahead of the main hoop."""
    t = L.template
    hip, sh = np.array(t.hip), np.array(t.shoulder)
    need = TORSO_R + p.tubes["E"].r + SEAT_SHELL
    best = None
    for x in np.arange(L.x_mh + 150.0, L.pack_x[1] + 150.0, 5.0):
        q = np.array([x, L.z_sis])
        u = np.clip(np.dot(q - hip, sh - hip) / np.dot(sh - hip, sh - hip), 0, 1)
        if np.linalg.norm(q - (hip + u * (sh - hip))) >= need:
            best = float(x)
        else:
            break
    return best


def _suspension_points(hardpoints: dict | None) -> dict:
    if hardpoints is None:
        from kmslap.chassis import hardpoints as hp
        hardpoints = hp.frame_points(hp.load())
    return hardpoints


def build(p: Params | None = None, hardpoints: dict | None = None, attach_tol: float = 60.0) -> Frame:
    """The frame for these parameters around the suspension's frame-side points
    (`hardpoints`: {"<axle>_<point>_<L|R>": xyz}, kmslap.chassis.hardpoints.frame_points;
    None: the committed suspension file). The suspension stations' nodes are the pickups,
    moved by their tabs (`pickup_tab` inboard for the wishbones and toe links,
    `rocker_tab` down for the rockers, onto the centreline for the dampers' inner eyes),
    at the stations' x in `p`. Then every point in `hardpoints` is attached
    (Frame.attachments): on a node within `node_tol`, else as before (attach())."""
    p = p or Params()
    pts = _suspension_points(hardpoints)
    L = layout(p)
    f = Frame(p, L)
    N = f.nodes
    rA, rB = p.tubes["A"].r, p.tubes["B"].r
    rear_pack = p.pack_place == "rear"
    pw = p.pack_size[1] / 2 + p.pack_clearance + rB if rear_pack else 0.0

    def hp_(name):
        return np.asarray(pts[f"{name}_L"], float)

    def pick(name, x, widen=0.0):
        """The node for a wishbone pickup: the lower wishbones' clevises stand on top of their
        tube (node below the pin), the upper ones on the side (node inboard)."""
        q = hp_(name)
        if "lca" in name:
            return np.array([x, max(q[1], widen), q[2] - p.pickup_tab])
        return np.array([x, max(q[1] - p.pickup_tab, widen), q[2]])
    x_fs, x_fr, x_fa = p.front_station, p.front_rear_station, p.front_rocker_station
    x_rs, x_rb, x_rk = L.x_rs, L.x_rb, L.x_rk
    f_rk, r_rk = hp_("front_rocker_pivot"), hp_("rear_rocker_pivot")
    left = {
        "fs_bot": pick("front_lca_f", x_fs), "fs_uca": pick("front_uca_f", x_fs),
        "fr_bot": pick("front_lca_r", x_fr), "fr_uca": pick("front_uca_r", x_fr),
        "fa_top": np.array([x_fa, f_rk[1], f_rk[2] - p.rocker_tab]),
        "rs_bot": pick("rear_lca_f", x_rs, pw), "rs_uca": pick("rear_uca_f", x_rs, pw),
        "rb_bot": pick("rear_lca_r", x_rb, pw), "rb_uca": pick("rear_uca_r", x_rb, pw),
        "ra_top": np.array([x_rk, max(r_rk[1], pw), r_rk[2] - p.rocker_tab]),
    }
    N["fa_damper"] = np.array([x_fa, 0.0, hp_("front_spring_chassis")[2]])
    N["ra_damper"] = np.array([x_rk, 0.0, hp_("rear_spring_chassis")[2]])
    for s, side in ((1, "L"), (-1, "R")):
        def P(x, y, z):
            return np.array([x, s * y, z], float)
        for k, v in left.items():
            N[f"{k}_{side}"] = v * [1, s, 1]
        N[f"fb_bot_{side}"] = P(L.x_fb, p.fb_hw, p.fb_bottom)
        N[f"fb_top_{side}"] = P(L.x_fb, p.fb_hw, p.fb_top)
        N[f"fh_bot_{side}"] = P(L.x_fh, p.fh_bottom_hw, L.z_bot)
        N[f"fh_sis_{side}"] = P(L.x_fh, p.sis_hw_front, L.z_sis)
        N[f"fh_fbs_{side}"] = P(L.x_fh, p.fbs_hw, p.fb_top)
        N[f"fh_top_{side}"] = P(L.x_fh, p.fh_top_hw, L.fh_top - rA)
        N[f"fs_top_{side}"] = _lerp(N[f"fb_top_{side}"], N[f"fa_top_{side}"], x_fs)
        N[f"fr_top_{side}"] = _lerp(N[f"fa_top_{side}"], N[f"fh_fbs_{side}"], x_fr)
        N[f"mh_bot_{side}"] = P(L.x_mh, p.mh_bottom_hw, L.z_bot)
        N[f"mh_sis_{side}"] = P(L.x_mh, p.sis_hw_main, L.z_sis)
        N[f"mh_br_{side}"] = P(L.x_mh, p.mh_brace_hw, L.mh_top - p.main_hoop_brace_drop)
        N[f"mh_top_{side}"] = P(L.x_mh, p.mh_top_hw, L.mh_top - rA)
        sis, br = N[f"mh_sis_{side}"], N[f"mh_br_{side}"]
        N[f"mh_sb_{side}"] = sis + (p.shoulder_bar_height - sis[2]) / (br[2] - sis[2]) * (br - sis)
        N[f"h_bot_{side}"] = _lerp(N[f"fh_bot_{side}"], N[f"mh_bot_{side}"], L.x_h)
        N[f"rb_top_{side}"] = P(x_rb, max(p.rear_hw, pw), L.z_sis)
        N[f"rs_top_{side}"] = _lerp(N[f"mh_sis_{side}"], N[f"ra_top_{side}"], x_rs)
    x_p = pack_bay_top_x(p, L) if p.pack_place == "seatback" and p.pack_bay_top else None
    bay_top = x_p is not None
    if bay_top:
        for side in "LR":
            N[f"p_sis_{side}"] = _lerp(N[f"fh_sis_{side}"], N[f"mh_sis_{side}"], x_p)

    # the rear box: brace supports; around a rear pack it is also the pack's protection
    sup = ("main_hoop_bracing_support", "battery_protection") if rear_pack else ("main_hoop_bracing_support",)
    near = rear_pack and L.pack_x[0] - (x_rb + rB) <= 100.0
    rb_tube = None if near else p.tubes["C"]          # F.11.3.1: size C when the pack is > 100 mm away
    for side in "LR":
        def n(k):
            return f"{k}_{side}"
        # front box: bulkhead supports (F.6.2), the wishbones' stations, the rocker
        for k, (a_, b_) in enumerate((("fb_bot", "fs_bot"), ("fs_bot", "fr_bot"), ("fr_bot", "fh_bot"))):
            f.add(n(f"fbs_lower_{k}"), n(a_), n(b_), "front_bulkhead_support", n("fbs_lower"))
        for k, (a_, b_) in enumerate((("fb_top", "fs_top"), ("fs_top", "fa_top"), ("fa_top", "fr_top"),
                                      ("fr_top", "fh_fbs"))):
            f.add(n(f"fbs_upper_{k}"), n(a_), n(b_), "front_bulkhead_support", n("fbs_upper"))
        for st in ("fs", "fr"):
            f.add(n(f"{st}_vert_lo"), n(f"{st}_bot"), n(f"{st}_uca"), "front_bulkhead_support", n(f"{st}_vertical"))
            f.add(n(f"{st}_vert_hi"), n(f"{st}_uca"), n(f"{st}_top"), "front_bulkhead_support", n(f"{st}_vertical"))
        for k, (a_, b_) in enumerate((("fb_bot", "fs_uca"), ("fs_uca", "fb_top"),            # bulkhead bay
                                      ("fs_uca", "fr_uca"), ("fs_bot", "fr_uca"),            # wishbone bay
                                      ("fs_uca", "fa_top"), ("fa_top", "fr_uca"),
                                      ("fr_uca", "fh_bot"), ("fr_uca", "fh_sis"), ("fr_uca", "fh_fbs"))):  # rack bay
            f.add(n(f"fbox_diag_{k}"), n(a_), n(b_), "front_bulkhead_support")
        # front hoop bracing (F.6.3)
        f.add(n("fh_brace"), n("fh_top"), n("fb_top"), "front_hoop_bracing")
        # side impact structure (F.6.4); with the pack behind the seat it is also the pack's
        # side protection (F.11.2)
        f.add(n("sis_lower_front"), n("fh_bot"), n("h_bot"), ("side_impact", "harness_attachment"), n("sis_lower"))
        f.add(n("sis_lower_rear"), n("h_bot"), n("mh_bot"), ("side_impact", "harness_attachment"), n("sis_lower"))
        f.add(n("sis_diag_front"), n("fh_sis"), n("h_bot"), "side_impact")
        if bay_top:          # the upper SIS carries the X over the pack at p_sis: a W truss
            f.add(n("sis_upper_0"), n("fh_sis"), n("p_sis"), "side_impact", n("sis_upper"))
            f.add(n("sis_upper_1"), n("p_sis"), n("mh_sis"), "side_impact", n("sis_upper"))
            f.add(n("sis_diag_mid"), n("h_bot"), n("p_sis"), "side_impact")
            f.add(n("sis_diag_rear"), n("p_sis"), n("mh_bot"), "side_impact")
        else:
            f.add(n("sis_upper"), n("fh_sis"), n("mh_sis"), "side_impact")
            f.add(n("sis_diag_rear"), n("h_bot"), n("mh_sis"), "side_impact")
        # main hoop bracing and the rear box (F.5.9, F.6.6, F.11.3)
        f.add(n("mh_brace"), n("mh_br"), n("rb_top"), "main_hoop_bracing")
        for k, (a_, b_) in enumerate((("mh_sis", "rs_top"), ("rs_top", "ra_top"), ("ra_top", "rb_top"))):
            f.add(n(f"rear_upper_{k}"), n(a_), n(b_), sup, n("rear_upper"))
        for k, (a_, b_) in enumerate((("mh_bot", "rs_bot"), ("rs_bot", "rb_bot"))):
            f.add(n(f"rear_lower_{k}"), n(a_), n(b_), sup, n("rear_lower"))
        f.add(n("rs_vert_lo"), n("rs_bot"), n("rs_uca"), sup, n("rs_vertical"))
        f.add(n("rs_vert_hi"), n("rs_uca"), n("rs_top"), sup, n("rs_vertical"))
        for k, (a_, b_) in enumerate((("mh_bot", "rs_uca"), ("rs_uca", "mh_sis"),           # brace-support bay
                                      ("rs_uca", "rb_uca"), ("rs_bot", "rb_uca"),            # wishbone bay
                                      ("rs_uca", "ra_top"), ("ra_top", "rb_uca"))):
            f.add(n(f"rbox_diag_{k}"), n(a_), n(b_), sup)
        f.add(n("rb_side_lo"), n("rb_bot"), n("rb_uca"), ("rear_impact",) + sup, n("rb_side"), tube=rb_tube)
        f.add(n("rb_side_hi"), n("rb_uca"), n("rb_top"), ("rear_impact",) + sup, n("rb_side"), tube=rb_tube)

    # hoops: one continuous tube each
    fh = ["fh_bot_L", "fh_sis_L", "fh_fbs_L", "fh_top_L", "fh_top_R", "fh_fbs_R", "fh_sis_R", "fh_bot_R"]
    mh = ["mh_bot_L", "mh_sis_L", "mh_sb_L", "mh_br_L", "mh_top_L", "mh_top_R", "mh_br_R", "mh_sb_R",
          "mh_sis_R", "mh_bot_R"]
    for k in range(len(fh) - 1):
        f.add(f"front_hoop_{k}", fh[k], fh[k + 1], "front_hoop", "front_hoop")
    for k in range(len(mh) - 1):
        f.add(f"main_hoop_{k}", mh[k], mh[k + 1], "main_hoop", "main_hoop")
    # front bulkhead
    f.add("fb_bottom", "fb_bot_L", "fb_bot_R", "front_bulkhead")
    f.add("fb_top", "fb_top_L", "fb_top_R", "front_bulkhead")
    f.add("fb_side_L", "fb_bot_L", "fb_top_L", "front_bulkhead")
    f.add("fb_side_R", "fb_bot_R", "fb_top_R", "front_bulkhead")
    f.add("fb_diagonal", "fb_bot_L", "fb_top_R", "front_bulkhead_brace")     # F.8.4.3 (honeycomb IA, > 400 x 350)
    # floor, front to back: a cross tube at every station, one diagonal per bay
    # floor, front to back: a cross tube at every station, one diagonal per bay (non-primary
    # tube except the harness bar and the rear bulkhead's bottom)
    NP = "non_primary"
    floor = ["fb_bot", "fs_bot", "fr_bot", "fh_bot", "h_bot", "mh_bot", "rs_bot", "rb_bot"]
    # (the crosses at the support rails' bends are the same size as the rails, F.5.2.3)
    cross = {"fs_bot": ("fs_floor", "front_bulkhead_support"), "fr_bot": ("fr_floor", "front_bulkhead_support"),
             "fh_bot": ("fh_floor", NP), "h_bot": ("harness_bar", "harness_attachment"), "mh_bot": ("mh_floor", NP),
             "rs_bot": ("rs_floor", "main_hoop_bracing_support")}
    for st, (name, role) in cross.items():
        f.add(name, f"{st}_L", f"{st}_R", role)
    f.add("rb_bottom", "rb_bot_L", "rb_bot_R", "rear_impact", tube=rb_tube)
    for k, (a_, b_) in enumerate(zip(floor, floor[1:])):
        sa, sb = ("L", "R") if k % 2 == 0 else ("R", "L")
        f.add(f"floor_diag_{k}", f"{a_}_{sa}", f"{b_}_{sb}", NP)
    # top of the front box (z = bulkhead top): the rocker station's cross and the dampers'
    # node on it, one diagonal each side of it (fs_top and fr_top sit on straight rails)
    f.add("fa_top_cross", "fa_top_L", "fa_top_R", "front_bulkhead_support")
    f.add("fa_damper_L", "fa_top_L", "fa_damper", NP)
    f.add("fa_damper_R", "fa_damper", "fa_top_R", NP)
    f.add("ftop_diag_0", "fb_top_L", "fa_top_R", NP)
    f.add("ftop_diag_1", "fa_top_R", "fh_fbs_L", NP)
    # cockpit, main hoop: the shoulder bar; with the pack behind the seat, a diagonal in the
    # main hoop's plane behind the pack (the cockpit's rear end can't rack) and an X over
    # the pack at the upper SIS height, under the driver's back (closes the cockpit's
    # section over the pack bay; the open length is from there to the front hoop)
    f.add("shoulder_bar", "mh_sb_L", "mh_sb_R", "shoulder_harness_bar")
    if bay_top:
        f.add("mh_diagonal", "mh_bot_L", "mh_sis_R", NP)
        f.add("pbay_cross", "p_sis_L", "p_sis_R", NP)
        f.add("pbay_diag_0", "p_sis_L", "mh_sis_R", NP)
        f.add("pbay_diag_1", "p_sis_R", "mh_sis_L", NP)
    # top of the rear box (upper SIS height): the rocker station's cross and the dampers'
    # node on it, one diagonal each side of it
    f.add("ra_top_cross", "ra_top_L", "ra_top_R", "main_hoop_bracing_support")
    f.add("ra_damper_L", "ra_top_L", "ra_damper", NP)
    f.add("ra_damper_R", "ra_damper", "ra_top_R", NP)
    f.add("rtop_diag_0", "mh_sis_L", "ra_top_R", NP)
    f.add("rtop_diag_1", "ra_top_R", "rb_top_L", NP)
    # rear bulkhead (F.11.3): top, bottom, sides, diagonal
    f.add("rb_top", "rb_top_L", "rb_top_R", "rear_impact", tube=rb_tube)
    f.add("rb_diagonal", "rb_top_L", "rb_bot_R", "rear_impact", tube=rb_tube)

    for side in "LR":
        def n(k):
            return f"{k}_{side}"
        f.chains |= {
            n("upper_sis"): [n("fh_sis"), n("p_sis"), n("mh_sis")] if bay_top else [n("fh_sis"), n("mh_sis")],
            n("lower_sis"): [n("fh_bot"), n("h_bot"), n("mh_bot")],
            n("fb_support_upper"): [n("fb_top"), n("fs_top"), n("fa_top"), n("fr_top"), n("fh_fbs")],
            n("fb_support_lower"): [n("fb_bot"), n("fs_bot"), n("fr_bot"), n("fh_bot")],
            n("fh_brace"): [n("fh_top"), n("fb_top")],
            n("mh_brace"): [n("mh_br"), n("rb_top")],
            n("mh_brace_support_upper"): [n("rb_top"), n("ra_top"), n("rs_top"), n("mh_sis")],
            n("mh_brace_support_lower"): [n("rb_top"), n("rb_uca"), n("rs_bot"), n("mh_bot")],
            n("rear_upper"): [n("mh_sis"), n("rs_top"), n("ra_top"), n("rb_top")],
            n("rear_lower"): [n("mh_bot"), n("rs_bot"), n("rb_bot")],
        }
        f.bays |= {
            n("side_impact"): [n("fh_bot"), n("h_bot"), n("mh_bot"), n("mh_sis")]
            + ([n("p_sis")] if bay_top else []) + [n("fh_sis")],
            n("fb_support_front"): [n("fb_bot"), n("fs_bot"), n("fs_uca"), n("fs_top"), n("fb_top")],
            n("fb_support_mid"): [n("fs_bot"), n("fr_bot"), n("fr_uca"), n("fr_top"), n("fa_top"), n("fs_top"),
                                  n("fs_uca")],
            n("fb_support_rear"): [n("fr_bot"), n("fh_bot"), n("fh_sis"), n("fh_fbs"), n("fr_top"), n("fr_uca")],
            n("mh_brace_support"): [n("mh_bot"), n("rs_bot"), n("rs_uca"), n("rs_top"), n("mh_sis")],
            n("rear_bay"): [n("rs_bot"), n("rb_bot"), n("rb_uca"), n("rb_top"), n("ra_top"), n("rs_top"),
                            n("rs_uca")],
        }
    f.chains |= {"front_hoop": fh, "main_hoop": mh, "shoulder_bar": ["mh_sb_L", "mh_sb_R"],
                 "rb_upper": ["rb_top_L", "rb_top_R"], "rb_lower": ["rb_bot_L", "rb_bot_R"],
                 "rb_diagonal": ["rb_top_L", "rb_bot_R"],
                 "front_bulkhead": ["fb_bot_L", "fb_top_L", "fb_top_R", "fb_bot_R"]}
    if hardpoints is not None:
        attach(f, hardpoints, attach_tol)
    return f


def attach(f: Frame, points: dict, tol: float = 60.0):
    """Put each frame-side hardpoint on the frame. Frame.attachments[name] =
    (node, offset mm, how), how one of:
      "node"            within Params.node_tol of a node (the pickup's tab / clevis);
      "member <name>"   within `tol` of a member: a node is added there (the member split),
                        the offset is the bracket's;
      "stubs <mm>"      farther: a node at the point, tied by two new size-C tubes to the
                        two nearest nodes (placeholders for a pickup structure to design;
                        the total stub length is given).
    """
    node_tol = f.params.node_tol
    for name, xyz in points.items():
        q = np.asarray(xyz, float)
        node, d = min(((k, float(np.linalg.norm(v - q))) for k, v in f.nodes.items()), key=lambda t: t[1])
        if d <= node_tol:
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
