"""What has to fit inside a 10-inch wheel: the rim and tyre, the hub motor, its planetary
gearbox and wheel bearings, the brake; and the check that the wishbones, tie rod and push/
pullrod clear all of it over bump and steer.

Everything is in the wheel's cylindrical coordinates: u along the spin axis (outboard +,
0 at the wheel's centre plane), r from the axis. The rim, motor, gearbox and disc turn
with (or about) the upright, so in the upright's frame they are fixed solids of
revolution (the caliper is a sector); the suspension links move relative to them.

Axial stack, outboard to inboard (a common layout for a 10-inch hub-motor corner, e.g.
PoliTo's SC22 EVO / 10-inch study, refs hubmotor/polito-orlando-2023): the rim's hub
flange, the brake disc on the hub just inboard of it with the caliper on the upright's
outboard face, the two thin-section wheel bearings (100 mm OD) around the planetary in
the upright's bore, then the motor bolted to the upright's inboard face. The motor is
longer than the rim is deep, so it stands out of the wheel inboard.
"""
from __future__ import annotations

import math
import tomllib
from dataclasses import dataclass

import numpy as np

from kmslap.suspension.geometry import Corner, State, heading, solve

IN = 25.4


@dataclass(frozen=True)
class Wheel:
    """A 10 x 7 rim with a 16 x 7.5-10 slick (Hoosier's FSAE size, TTC-tested). The rim's
    inner barrel radius is an ESTIMATE for a 10-inch FS rim (OZ / Keizer / Braid 10 x 7:
    ~224-230 mm inside the barrel, a custom CFRP rim gains a few mm)."""
    tyre: str = "Hoosier 16.0x7.5-10 (LC0 / R25B)"
    rim_diameter: float = 10 * IN          # bead seat diameter, mm
    rim_width: float = 7 * IN              # bead seat to bead seat
    barrel_inner_r: float = 112.0          # ESTIMATE: the radius parts inside must clear
    flange_half: float = 7 * IN / 2 + 8    # the rim's axial half span over its flanges
    tyre_od: float = 16.2 * IN             # unloaded, Hoosier catalogue 16.2 in
    tyre_width: float = 7.8 * IN           # section width on a 7 in rim, catalogue
    loaded_radius: float = 203.0           # mm (PoliTo uses 203 mm for this tyre)
    vertical_rate: float = 105.0           # N/mm ESTIMATE (~12 psi); TTC data would give it
    mass: float = 3.4 + 1.3                # kg: tyre (catalogue ~7.5 lb) + aluminium 10x7 rim ESTIMATE

    @property
    def bead_r(self):
        return self.rim_diameter / 2


@dataclass(frozen=True)
class HubDrive:
    """A hub motor with its planetary in the upright. Motor envelopes: DTI F-MOT from
    its drawing (datasheets/DTI F-SiC Documents/F-MOT-B (2026)/F-MOT-B_Drawing.pdf:
    Ø94 h8 housing, 113 mm body, 161.6 mm with the connector housing); AMK DD5-14-10-POW
    ESTIMATE (no drawing in the repo). Gearbox: motor plate to hub flange 70 mm inside
    100 mm OD bearings (PoliTo's 10-inch redesign: 69.75 mm, gears <= 87.4 mm)."""
    brand: str
    motor_od: float
    motor_len: float
    connector_len: float                   # beyond the body, on the motor's inboard end
    motor_mass: float
    source: str
    bearing_od: float = 100.0
    housing_wall: float = 7.0              # upright bore wall around the bearings
    gearbox_len: float = 70.0              # motor plate -> hub flange
    hub_flange_u: float = 38.0             # the rim's mounting face, outboard of the centre plane
    disc_od: float = 180.0
    disc_id: float = 128.0
    disc_t: float = 4.0
    disc_u: float = 28.0
    caliper_r: tuple = (66.0, 104.0)       # radial extent of the caliper body
    caliper_u: tuple = (12.0, 44.0)
    caliper_half_angle: float = 38.0       # deg either side of its clock position
    gearbox_mass: float = 2.0              # ESTIMATE (kmslap CORNER_KIT)

    @property
    def motor_u(self):
        """(inboard, outboard) u of the motor body."""
        u1 = self.hub_flange_u - self.gearbox_len
        return u1 - self.motor_len, u1

    @property
    def housing_r(self):
        return self.bearing_od / 2 + self.housing_wall


def hub_drive(brand: str) -> HubDrive:
    from kmslap import dirs
    sheet = tomllib.loads((dirs.DATASHEETS / {"dti": "dti_fmot.toml", "amk": "amk_dd5.toml"}[brand]).read_text())
    if brand == "dti":
        return HubDrive("dti", 94.5, 113.0, 48.6, sheet["mass_kg"],
                        "F-MOT-B drawing: Ø94 h8 (94.5 over the housing), 113 mm body, 161.6 mm overall")
    return HubDrive("amk", 92.0, 130.0, 30.0, sheet["mass_kg"],
                    "ESTIMATE: AMK DD5-14-10-POW envelope not in the repo; ~Ø92 x 130 mm assumed")


@dataclass(frozen=True)
class Link:
    name: str
    a: str          # outboard end point name
    b: str
    radius: float   # tube / rod end radius, mm
    skip: float     # mm from `a` not checked (the joint itself sits on the upright)


LINKS = (Link("uca_front_leg", "uca_o", "uca_f", 8.0, 28.0), Link("uca_rear_leg", "uca_o", "uca_r", 8.0, 28.0),
         Link("lca_front_leg", "lca_o", "lca_f", 8.0, 28.0), Link("lca_rear_leg", "lca_o", "lca_r", 8.0, 28.0),
         Link("tie_rod", "tr_o", "tr_i", 8.0, 22.0), Link("rod", "rod_o", "rod_i", 8.0, 0.0))
JOINT_HOUSING_R = 12.0      # spherical bearing + its housing on the upright, radius


def _rect_dist(u, r, u0, u1, r0, r1):
    """Signed distance from (u, r) to the rectangle (negative inside)."""
    du = max(u0 - u, 0.0, u - u1)
    dr = max(r0 - r, 0.0, r - r1)
    if du == 0 and dr == 0:
        return -min(u - u0, u1 - u, r - r0, r1 - r)
    return math.hypot(du, dr)


def solids(w: Wheel, h: HubDrive):
    """The wheel-frame solids of revolution, (name, u0, u1, r0, r1)."""
    m0, m1 = h.motor_u
    return [
        ("rim barrel", -w.flange_half, w.flange_half, w.barrel_inner_r, w.bead_r),
        ("tyre", -w.tyre_width / 2, w.tyre_width / 2, w.bead_r, w.tyre_od / 2),
        ("motor", m0, m1, 0.0, h.motor_od / 2),
        ("motor connector", m0 - h.connector_len, m0, 0.0, 30.0),
        ("bearings / gearbox housing", m1, h.hub_flange_u - 6, 0.0, h.housing_r),
        ("brake disc", h.disc_u - h.disc_t / 2, h.disc_u + h.disc_t / 2, h.disc_id / 2, h.disc_od / 2),
        ("rim centre", h.hub_flange_u, h.hub_flange_u + 15, 0.0, w.barrel_inner_r),
    ]


def wheel_coords(s: State, p):
    """(u, r, clock angle deg: 0 forward, 90 up) of a ground-frame point in the wheel frame."""
    wc, ax = s.pts["wc"], s.axis
    v = heading(ax)
    wv = np.cross(v, ax)
    d = p - wc
    u = float(np.dot(d, ax))
    rad = d - u * ax
    return u, float(np.linalg.norm(rad)), math.degrees(math.atan2(np.dot(rad, wv), np.dot(rad, v)))


def clearance(s: State, w: Wheel, h: HubDrive, caliper_clock: float, links=LINKS):
    """Smallest clearance (mm, negative = interference) of each link and joint to the
    wheel's solids and the caliper, at one pose: {item: (clearance, solid)}."""
    sol = solids(w, h)
    out = {}

    def worst(points, radius):
        best = (math.inf, "")
        for p in points:
            u, r, ang = wheel_coords(s, p)
            for name, u0, u1, r0, r1 in sol:
                d = _rect_dist(u, r, u0, u1, r0, r1) - radius
                if d < best[0]:
                    best = (d, name)
            dang = abs((ang - caliper_clock + 180) % 360 - 180)
            if dang < h.caliper_half_angle + 15:
                d = _rect_dist(u, r, *h.caliper_u, *h.caliper_r) - radius
                if d < best[0]:
                    best = (d, "caliper")
        return best

    for ln in links:
        a, b = s.pts[ln.a], s.pts[ln.b]
        L = np.linalg.norm(b - a)
        ts = np.linspace(min(ln.skip / L, 0.5), 1.0, 80)
        out[ln.name] = worst([a + t * (b - a) for t in ts], ln.radius)
    for j in ("uca_o", "lca_o", "tr_o"):
        out[f"joint {j}"] = worst([s.pts[j]], JOINT_HOUSING_R)
    # links against each other (not the legs of one wishbone, nor links sharing a joint)
    by = {ln.name: ln for ln in links}
    for a, b in LINK_PAIRS:
        if a in by and b in by:
            out[f"{a} / {b}"] = (_segment_gap(s, by[a], by[b]), b)
    return out


# pairs that can touch: the push/pullrod passes between a wishbone's legs, the tie rod
# runs between the wishbones
LINK_PAIRS = (("rod", "uca_front_leg"), ("rod", "uca_rear_leg"), ("rod", "lca_front_leg"),
              ("rod", "lca_rear_leg"), ("rod", "tie_rod"), ("tie_rod", "uca_front_leg"),
              ("tie_rod", "uca_rear_leg"), ("tie_rod", "lca_front_leg"), ("tie_rod", "lca_rear_leg"))


def _segment_gap(s: State, la: Link, lb: Link, n=60):
    """Smallest surface gap between two links (sampled), skipping the ends that share a
    body (the rod's outer end sits on its arm)."""
    def pts(ln):
        a, b = s.pts[ln.a], s.pts[ln.b]
        L = np.linalg.norm(b - a)
        ts = np.linspace(min(max(ln.skip, 30.0) / L, 0.5), 1.0, n)
        return a + ts[:, None] * (b - a)
    pa, pb = pts(la), pts(lb)
    d = np.linalg.norm(pa[:, None, :] - pb[None, :, :], axis=2)
    return float(d.min() - la.radius - lb.radius)


def check(c: Corner, w: Wheel, h: HubDrive, caliper_clock: float, bumps=(-30, 0, 30), racks=(0,),
          links=LINKS):
    """The worst clearance of each item over the bump x rack grid:
    {item: (clearance mm, solid, bump, rack)}."""
    res = {}
    for b in bumps:
        for r in racks:
            s = solve(c, heave=-b, rack=r)
            for k, (d, solid) in clearance(s, w, h, caliper_clock, links).items():
                if k not in res or d < res[k][0]:
                    res[k] = (d, solid, b, r)
    return res


def radial_stack(w: Wheel, h: HubDrive, joint_r: float):
    """The radial budget inside the rim at the ball joints' station: what each layer
    leaves to the next (mm)."""
    return {
        "rim barrel inner radius": w.barrel_inner_r,
        "brake disc outer radius": h.disc_od / 2,
        "caliper outer radius": h.caliper_r[1],
        "ball joint centre radius": joint_r,
        "joint housing to barrel": w.barrel_inner_r - joint_r - JOINT_HOUSING_R,
        "caliper to barrel": w.barrel_inner_r - h.caliper_r[1],
        "disc to barrel": w.barrel_inner_r - h.disc_od / 2,
        "bearing housing radius": h.housing_r,
        "motor radius": h.motor_od / 2,
        "motor inboard of the rim flange": -(h.motor_u[0] + w.flange_half),
    }


def unsprung_mass(w: Wheel, h: HubDrive, upright=1.6, brake=0.9, links_half=0.9):
    """Per corner, kg: wheel, motor, gearbox, upright + hub + bearings, disc + caliper,
    half the wishbones, tie rod and push/pullrod. ESTIMATES but the motor."""
    parts = {"wheel (tyre + rim)": w.mass, "motor": h.motor_mass, "planetary gearbox": h.gearbox_mass,
             "upright, hub, bearings": upright, "brake disc + caliper": brake, "half the links": links_half}
    return sum(parts.values()), parts

