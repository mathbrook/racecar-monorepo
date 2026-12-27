"""The whole car packaged around the frame: the 95th-percentile driver, the accumulator
(kmslap.accumulator layout), the hub-motor corners, inverters, the vehicle computer, the
front node, cooling, the DV sensors with their fields of view; clashes between them, and
the car's mass, CG and inertia from the parts.

`design()` assembles a `Design`, which is what rules.py checks. Every component is an
axis-aligned box (mm, frame axes: x forward, y left, z up, origin on the ground under the
front axle). Masses and sizes not taken from a datasheet or the toolkit are marked
ESTIMATE in `source`.
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

from kmslap.chassis import driver as drv
from kmslap.chassis import frame as fr
from kmslap.chassis import hardpoints as hp
from kmslap.chassis.geom import (
    box_box_gap,
    seg_box_dist,
    seg_seg_dist_3d,
)

CONE_HEIGHT = 325.0         # FSAE small cone, mm


@dataclass
class Component:
    name: str
    lo: np.ndarray
    hi: np.ndarray
    mass: float
    kind: str                   # ts | glv | cooling | dv | control | driver_kit | wheel | body
    source: str = ""
    inboard_ts: bool = False    # a Tractive System part inside the chassis (F.11)
    cg: np.ndarray | None = None
    shape: str = "box"          # box | cyl_x | cyl_y | cyl_z (drawn as such; checked as the box)

    @property
    def centre(self) -> np.ndarray:
        return self.cg if self.cg is not None else (self.lo + self.hi) / 2

    def corners(self) -> np.ndarray:
        return np.array([[(self.lo, self.hi)[i][0], (self.lo, self.hi)[j][1], (self.lo, self.hi)[k][2]]
                         for i in (0, 1) for j in (0, 1) for k in (0, 1)])


def box(name, lo, hi, mass, kind, source="", **kw) -> Component:
    return Component(name, np.array(lo, float), np.array(hi, float), mass, kind, source, **kw)


@dataclass
class Sensor:
    name: str
    comp: Component
    optical: np.ndarray         # optical centre
    hfov: float                 # deg
    vfov: float
    pitch: float = 0.0          # deg, nose down positive


@dataclass
class Attenuator:
    kind: str = "standard_honeycomb"    # standard_foam | standard_honeycomb | custom
    length: float = 200.0
    width: float = 200.0
    height: float = 100.0
    bottom_z: float = 75.0
    centre_y: float = 0.0
    aip_material: str = "steel"
    aip_thickness: float = 1.5
    aip_attachment: str = "welded"       # welded | bolted | bonded | laminated
    aip_size: tuple = (0.0, 0.0)         # width, height (0: the bulkhead's outside profile)


@dataclass
class Firewall:
    """The driver's firewall (T.1.8): a vertical panel at x (just behind the main hoop's front
    face) up to `top`, half width hw. With the pack behind the seat it is stepped: from
    `lid` (above the pack) up at x; a lid over the pack from x forward to `front_x`; a
    vertical panel at `front_x` (between the seat back and the pack) from `floor` up to the
    lid. Without a lid: one panel from `floor` to `top` at x."""
    x: float
    top: float
    hw: float
    material: str = "aluminum"
    grounded: bool | None = True
    lid: float | None = None
    front_x: float | None = None
    floor: float = 0.0

    def panels(self) -> list[tuple]:
        """(axis, plane coordinate, (u0, u1), (v0, v1)): axis "x" is the plane x = c with u = y,
        v = z; axis "z" is z = c with u = x, v = y."""
        if self.lid is None:
            return [("x", self.x, (-self.hw, self.hw), (self.floor, self.top))]
        return [("x", self.x, (-self.hw, self.hw), (self.lid, self.top)),
                ("z", self.lid, (self.x, self.front_x), (-self.hw, self.hw)),
                ("x", self.front_x, (-self.hw, self.hw), (self.floor, self.lid))]


@dataclass
class Design:
    params: fr.Params
    frame: fr.Frame
    body: drv.Body
    ia: Attenuator
    firewall: Firewall
    components: list = field(default_factory=list)
    sensors: list = field(default_factory=list)
    harness_points: int | None = 6
    lap_mount: tuple = (0.0, 0.0)          # (x, z) side view
    column_rear_x: float = 0.0
    seat_bottom_z: float = 0.0
    hardpoints: dict = field(default_factory=dict)
    pack: object = None                    # accumulator layout.Layout
    construction: str = "tube_frame"

    @property
    def lay(self) -> fr.Layout:
        return self.frame.lay

    @property
    def template(self) -> drv.Template:
        return self.frame.lay.template

    def comp(self, name) -> Component:
        return next(c for c in self.components if c.name == name)

    def wheels(self) -> list[Component]:
        return [c for c in self.components if c.kind == "wheel"]


def _pack(cell, series, parallel, modules, rows, layers):
    from kmslap.accumulator import cells, layout
    return layout.generate(cells.load(cell), series, parallel, modules, rows, layers)


# (cell, series, parallel, modules, rows, layers) for kmslap.accumulator.layout.generate.
# Rev 2 (tq #504): Molicel P50B 142s3p in 8 Modules, 2 rows x 2 layers: 581 x 291 x 188 mm,
# turned 90 deg so it stands 291 mm deep behind the seat, 581 wide between the main hoop
# legs, 188 high (`kmslap chassis packs` compares the placements and the COSMX pack).
PACK = ("p50b", 142, 3, 8, 2, 2)
PACK_ROTATED = True                 # the pack's length along y (across the car)
PACK_REV1 = ("cosmx", 140, 1, None, 3, 2)


def radiator_core(q_kw: float = 2.7, itd: float = 30.0, h: float = 1000.0, sides: int = 2) -> dict:
    """Radiator core per side for the hub motors and inverters (ESTIMATE). Heat: endurance at
    ~30 kW mean electrical power, 4 DTI F-MOT motors at ~93 % (2.1 kW) and the F-SiC
    inverters at ~98 % (0.6 kW): 2.7 kW. A brazed aluminium core with a fan at FS speeds
    rejects ~h = 1000 W per m^2 of face per K of inlet temperature difference (coolant in
    55 C, air 25 C: itd 30 K); so the face area is q / (h * itd), split over the side pods,
    as a 1.1:1 (wide:high) core 40 mm thick plus a 15 mm fan. Mass ~1.4 kg a side wet."""
    area = q_kw * 1e3 / (h * itd) / sides
    hgt = math.sqrt(area / 1.1)
    return {"q_kw": q_kw, "face_m2": area, "width": 1.1 * hgt * 1e3, "height": hgt * 1e3, "depth": 55.0, "mass": 1.4}


def aligned_params(hpd: dict, **kw) -> fr.Params:
    """Params with the suspension's wheelbase, tracks and loaded radius, and the frame's
    stations on the wishbones' legs and rockers: front fs (front legs), fa (rocker), fr
    (rear legs); rear rs (front legs), ra (rocker), rb (rear legs, the rear bulkhead). The
    front hoop sits `front_hoop_behind_legs` (90 mm) behind the front rear legs, behind
    the rack; the driver and the main hoop follow from it."""
    g = hp.geometry(hpd)
    wb = g["wheelbase"]

    def mean_x(axle, which):
        return float(np.mean([v[0] for v in hp.points(hpd, axle, which=which).values()]))
    fh_behind = kw.pop("front_hoop_behind_legs", 90.0)
    base = fr.Params(**g).with_(**{k: v for k, v in kw.items() if k not in ("main_hoop_to_rear_axle",)})
    fh_from_mh = base.hip_to_main_hoop + base.steering_wheel_ahead_of_hip + base.steering_wheel_rim / 2 \
        + base.front_hoop_ahead_of_wheel
    fr_x = mean_x("front", ("lca_r", "uca_r"))
    x_fh = fr_x - fh_behind
    kw = dict(main_hoop_to_rear_axle=x_fh - fh_from_mh + wb, front_station=mean_x("front", ("lca_f", "uca_f")),
              front_rear_station=fr_x, front_rocker_station=mean_x("front", ("rocker_pivot",)),
              rear_station_ahead_of_axle=mean_x("rear", ("lca_f", "uca_f")) + wb,
              rear_rocker_station=mean_x("rear", ("rocker_pivot",)) + wb,
              rear_pickup_station=mean_x("rear", ("lca_r", "uca_r")) + wb) | kw
    return base.with_(**kw)


def pack_box(pack: tuple = PACK, rotated: bool = PACK_ROTATED):
    """The accumulator layout and its envelope as placed in the car (x, y, z mm), and its CG
    within that envelope (from the envelope's low corner)."""
    lay_pack = _pack(*pack)
    Lp, Wp, Hp = (v * 1e3 for v in lay_pack.envelope)
    cg = np.asarray(lay_pack.cg) * 1e3
    if rotated:
        return lay_pack, (Wp, Lp, Hp), np.array([cg[1], Lp - cg[0], cg[2]])
    return lay_pack, (Lp, Wp, Hp), cg


def design(p: fr.Params | None = None, hardpoints: str | Path | dict | None = None,
           pack: tuple = PACK, motor: str = "dti", rotated: bool | None = None) -> Design:
    """Assemble the car. `pack` is (cell, series, parallel, modules, rows, layers) for
    kmslap.accumulator.layout.generate; its envelope (turned 90 deg when `rotated`) sizes
    the pack's bay: behind the seat (Params.pack_place "seatback", rev 2) or behind the
    main hoop ("rear", rev 1).

    Without `p`, the wheelbase, tracks and loaded radius come from the hardpoints (the
    suspension's geometry), and the frame's suspension stations sit on the wishbones' legs
    and the rockers. With `p`, it is used as given (report() shows any mismatch with the
    hardpoints)."""
    hpd = hardpoints if isinstance(hardpoints, dict) else hp.load(hardpoints)
    if p is None:
        p = aligned_params(hpd)
    if rotated is None:
        rotated = PACK_ROTATED if p.pack_place == "seatback" else False
    lay_pack, (Lp, Wp, Hp), pcg = pack_box(pack, rotated)
    p = p.with_(pack_size=(Lp, Wp, Hp))
    pts = hp.frame_points(hpd)
    if hpd["front"].get("steered", True):        # the rack carries the front tie rods, not the frame
        pts = {k: v for k, v in pts.items() if not k.startswith("front_tr_i")}
    f = fr.build(p, pts)
    L = f.lay
    t = L.template
    rA, rB = p.tubes["A"].r, p.tubes["B"].r
    floor = f.floor_z(t.hip[0])
    front_floor = max(f.p("fb_bot_L")[2], f.p("fs_bot_L")[2], f.p("fr_bot_L")[2]) + rB
    # the heels rest on the floor plate over the front box's floor tubes (ankle 90 mm above it)
    body = drv.body(t, L.pedal_x, front_floor + 90.0 - 110.0, L.sw, p.driver_mass)
    C = []
    # --- tractive system ---
    pz0, pz1 = L.pack_z
    pr, pf = L.pack_x
    C.append(box("accumulator", (pr, -Wp / 2, pz0), (pf, Wp / 2, pz1), lay_pack.mass + 1.5, "ts",
                 f"kmslap accumulator layout {pack[0]} {pack[1]}s{pack[2]}p modules={pack[3]} rows={pack[4]} "
                 f"layers={pack[5]}{' turned 90 deg' if rotated else ''} (+1.5 kg mounts ESTIMATE)", inboard_ts=True,
                 cg=np.array([pr, -Wp / 2, pz0]) + pcg))
    inv_l, inv_w, inv_h, inv_m = 153.7, 78.0, 96.4, 1.1          # DTI F-SiC spec V1.4: one dual module
    if p.pack_place == "seatback":
        # behind the seat: the firewall steps over the pack; the rear box carries the
        # inverters (by the rear motors; the front motors' cables run forward in the pods),
        # the HV junction, the LV battery and the pump
        lid = pz1 + 15.0
        fw = Firewall(L.x_mh - rA - 2.0, 760.0, p.sis_hw_main - rB, lid=lid, front_x=pf + 10.0, floor=floor - rB)
        x1 = L.x_mh - rA - 10.0
        zr = max(f.p("mh_bot_L")[2], f.p("rs_bot_L")[2]) + rB + 4.0         # over the rear floor tubes
        for k, s in enumerate((1, -1)):
            y0, y1 = sorted((s * 5.0, s * (5.0 + inv_w)))
            C.append(box(f"inverter_{'front' if k == 0 else 'rear'}_axle", (x1 - inv_l, y0, zr), (x1, y1, zr + inv_h),
                         inv_m, "ts", "DTI F-SiC dual inverter (spec V1.4: 153.7 x 78 x 96.4 mm, 1.1 kg)", inboard_ts=True))
        xs = L.x_rs + rB + 5.0                                          # ahead of the rs station's tubes
        # the vehicle computer stands on the back of the firewall's upper panel, by the main
        # hoop, in its own GLV enclosure above the rear box (user, 2026-12-27; tq #585): 250 wide
        # x 220 high x 60 deep is what fits there with 10 mm to the tubes (rtop_diag_0 and the
        # rbox diagonals below, the main hoop's legs beside) for a 240 x 200 board (outline D)
        C.append(box("vehicle_computer", (fw.x - 65, -125, fw.lid + 5), (fw.x - 5, 125, fw.lid + 225), 1.6, "glv",
                     "hardware/vehicle-computer: MCU + CM5 + Orin NX + switch on one board, enclosure "
                     "250 x 220 x 60 mm with the Orin heatsink ESTIMATE; behind the firewall by the main hoop, "
                     "standing on the firewall's upper panel above the rear box"))
        xb = L.x_rs - rB - 8.0                                          # between rs and the rear bulkhead
        C.append(box("lv_battery", (xb - 70, -75, zr), (xb, 75, zr + 90), 1.5, "glv", "LV battery ESTIMATE"))
        C.append(box("hv_junction", (xb - 70, -55, zr + 100), (xb - 15, 55, zr + 160), 0.8, "ts",
                     "HV distribution / TSMP box ESTIMATE", inboard_ts=True))
        C.append(box("pump", (xb - 90, 85, zr), (xb, 150, zr + 120), 0.7, "cooling",
                     "coolant pump ESTIMATE (motors + inverters, ~10 L/min per DTI inverter spec)"))
    else:
        fw = Firewall(L.x_mh - rA - 2.0, 760.0, p.sis_hw_main - rB, floor=floor - rB)
        x1 = fw.x - 75.0
        for k, s in enumerate((1, -1)):
            y0, y1 = sorted((s * 5.0, s * (5.0 + inv_w)))
            C.append(box(f"inverter_{'front' if k == 0 else 'rear'}_axle", (x1 - inv_l, y0, pz1 + 10),
                         (x1, y1, pz1 + 10 + inv_h), inv_m, "ts",
                         "DTI F-SiC dual inverter (spec V1.4: 153.7 x 78 x 96.4 mm, 1.1 kg)", inboard_ts=True))
        C.append(box("hv_junction", (x1 - 150, -150, pz1 + 10), (x1 - 40, -90, pz1 + 70), 0.8, "ts",
                     "HV distribution / TSMP box ESTIMATE", inboard_ts=True))
        C.append(box("vehicle_computer", (fw.x - 65, -110, pz1 + 30), (fw.x - 5, 110, pz1 + 200), 1.6, "glv",
                     "hardware/vehicle-computer: MCU + CM5 + Orin NX + switch on one board, enclosure "
                     "220 x 170 x 60 mm with the Orin heatsink ESTIMATE; behind the firewall near the main hoop"))
        C.append(box("lv_battery", (x1 - 150, 90, pz1 + 10), (x1, 160, pz1 + 100), 1.5, "glv", "LV battery ESTIMATE"))
        C.append(box("pump", (L.x_rb - rB - 120, -40, 100), (L.x_rb - rB - 30, 40, 220), 0.7, "cooling",
                     "coolant pump ESTIMATE (motors + inverters, ~10 L/min per DTI inverter spec)"))
    C.append(box("front_node", (L.pedal_x + 30, -50, p.fb_top - 60), (L.pedal_x + 130, 50, p.fb_top - 25), 0.25, "glv",
                 "front node by the pedal box (APPS/BSE over CAN FD) 100 x 100 x 35 ESTIMATE"))
    # --- cooling: side pods beside the main hoop, outside the frame ---
    rad = radiator_core()
    for s, side in ((1, "L"), (-1, "R")):
        y0, y1 = sorted((s * (p.sis_hw_main + rB + 15), s * (p.sis_hw_main + rB + 15 + rad["depth"])))
        xr = L.x_mh + 190.0
        C.append(box(f"radiator_{side}", (xr - rad["width"], y0, 140), (xr, y1, 140 + rad["height"]), rad["mass"],
                     "cooling", f"side pod radiator, {rad['width']:.0f} x {rad['height']:.0f} core + fan, "
                     f"{rad['q_kw']:.1f} kW over both (radiator_core) ESTIMATE"))
    # --- controls, driver kit ---
    C.append(box("pedal_box", (L.pedal_x - 60, -130, front_floor + 5), (L.pedal_front, 130, 330), 3.0, "control",
                 "pedals, master cylinders, adjuster ESTIMATE"))
    sw = L.sw
    R = p.steering_wheel_diameter / 2
    C.append(box("steering_wheel", (sw[0] - p.steering_wheel_rim / 2, -R, sw[1] - R),
                 (sw[0] + p.steering_wheel_rim / 2, R, sw[1] + R), 1.2, "control", "ESTIMATE", shape="cyl_x"))
    tri = hp.points(hpd, "front", which=("tr_i",))["tr_i"]
    C.append(box("steering_rack", (tri[0] - 20, -(tri[1] - 25), tri[2] - 20), (tri[0] + 20, tri[1] - 25, tri[2] + 20),
                 1.5, "control", "rack housing, 40 mm, to 25 mm inside the tie rods' inner joints (#495) ESTIMATE"))
    hr_front = t.helmet_back_x - 10.0
    C.append(box("head_restraint", (hr_front - 48, -80, t.head[1] - 140), (hr_front, 80, t.head[1] + 140), 1.0,
                 "driver_kit", "38 mm CF45 pad + backing (T.2.8.7) ESTIMATE"))
    C.append(box("seat", (t.hip[0] - 150, -200, floor + 5), (t.hip[0] + 140, 200, floor + 20), 3.5,
                 "driver_kit", "seat shell + harness ESTIMATE (pan under the hips drawn; the back follows the torso)"))
    ia = Attenuator(bottom_z=p.fb_bottom)
    x_aip = L.x_fb + rB
    C.append(box("impact_attenuator", (x_aip + ia.aip_thickness, -ia.width / 2, ia.bottom_z),
                 (x_aip + ia.aip_thickness + ia.length, ia.width / 2, ia.bottom_z + ia.height), 1.0, "body",
                 "Standard Honeycomb IA (F.8.4.1) envelope ESTIMATE"))
    fbw, fbh = 2 * p.fb_hw + 2 * rB, p.fb_top - p.fb_bottom + 2 * rB
    C.append(box("anti_intrusion_plate", (x_aip, -fbw / 2, p.fb_bottom - rB), (x_aip + ia.aip_thickness, fbw / 2,
                 p.fb_top + rB), fbw * fbh * ia.aip_thickness * fr.STEEL_DENSITY, "body", "1.5 mm steel (F.8.2.1.a)"))
    # --- DV sensors (sim/AUTONOMY.md "Sensors"; DT.2.4.2) ---
    cam_z = L.mh_top - 2 * rA - 45.0
    cam = box("zed_x_camera", (L.x_mh + rA + 5, -87.5, cam_z - 20), (L.x_mh + rA + 50, 87.5, cam_z + 20), 0.25, "dv",
              "ZED X class stereo camera ~175 x 45 x 40 mm ESTIMATE; under the main hoop top, ahead of it")
    lid_r, lid_h = 43.5, 74.0
    lx = x_aip + ia.aip_thickness + 120.0
    lz0 = ia.bottom_z + ia.height + 10.0
    lidar = box("os1_lidar", (lx - lid_r, -lid_r, lz0), (lx + lid_r, lid_r, lz0 + lid_h), 0.75, "dv",
                "Ouster OS1 ~87 mm dia x 74 mm, 0.45 kg + mount ESTIMATE; on the nose over the IA (DT.2.4.2.b, "
                "low like AMZ's front-wing lidar; the front box top carries the dampers)", shape="cyl_z")
    C += [cam, lidar]
    sensors = [Sensor("zed_x_camera", cam, np.array([cam.hi[0], 0, cam_z]), 110.0, 70.0, 10.0),
               Sensor("os1_lidar", lidar, np.array([lx, 0, lz0 + 36]), 360.0, 45.0, 0.0)]
    # --- corners: 10 in wheels with hub motors ---
    mot = {"dti": (3.7, "DTI F-MOT (dti_fmot.toml)"), "amk": (3.6, "AMK DD5 (amk_dd5.toml, mass ESTIMATE)")}[motor]
    corner = 5.5 + mot[0] + 2.0 + 1.5 + 1.2      # wheel+tire, motor, planetary, upright/hub/bearings, brake
    for axle, x, trk in (("front", 0.0, p.track_front), ("rear", L.x_ra, p.track_rear)):
        for s, side in ((1, "L"), (-1, "R")):
            y = s * trk / 2
            C.append(box(f"wheel_{axle}_{side}", (x - p.tire_radius, y - p.tire_width / 2, 0),
                         (x + p.tire_radius, y + p.tire_width / 2, 2 * p.tire_radius), corner, "wheel",
                         f"10 in rim + 16 in tire 5.5, {mot[1]} {mot[0]}, planetary 2.0, upright/hub 1.5, "
                         "brake 1.2 kg ESTIMATE", shape="cyl_y"))
    # --- the rest, as point masses (ESTIMATE); x follows the frame's ends ---
    mid = (L.x_fb + L.x_rb) / 2
    x_wing_f, x_wing_r = L.x_fb + 250.0, L.x_ra - 250.0
    C += [
        box("suspension_links", (L.x_ra - 100, -500, 80), (100, 500, 450), 9.0, "body",
            "wishbones, pushrods, rockers, dampers, ARBs ESTIMATE", cg=np.array([L.x_ra / 2, 0, 230])),
        box("bodywork_floor_firewall", (L.x_rb, -350, 60), (L.x_fb + 250, 350, 700), 9.0, "body",
            "nose, sidepods, floor closeout, firewall ESTIMATE", cg=np.array([mid, 0, 300])),
        box("aero", (L.x_ra - 400, -600, 60), (900, 600, 1200), 12.0, "body",
            "front + rear wing and mounts ESTIMATE: 4.5 kg front wing, 7.5 kg rear", cg=np.array(
                [(4.5 * x_wing_f + 7.5 * x_wing_r) / 12.0, 0, 520])),
        box("wiring", (L.x_rb, -300, 60), (L.x_fb, 300, 600), 6.0, "body", "LV + HV harness ESTIMATE",
            cg=np.array([mid, 0, 280])),
    ]
    d = Design(p, f, body, ia, fw, C, sensors, harness_points=6,
               lap_mount=(f.p("h_bot_L")[0], f.p("h_bot_L")[2] + rB),
               column_rear_x=sw[0] - 40.0, seat_bottom_z=floor + 5, hardpoints=hpd, pack=lay_pack)
    return d


POINT_MASS = ("suspension_links", "bodywork_floor_firewall", "aero", "wiring")


def mass_items(d: Design) -> list[tuple[str, float, np.ndarray]]:
    items = [("frame", d.frame.mass, d.frame.cg), ("driver (95th template body)", d.body.mass, d.body.cg)]
    items += [(c.name, c.mass, c.centre) for c in d.components]
    return items


def mass_properties(d: Design) -> dict:
    """Total mass (kg), CG (mm), front weight fraction, inertia about the CG (kg m^2; boxes
    as solid, the frame as rods, the driver as point masses at its capsules)."""
    items = mass_items(d)
    m = sum(i[1] for i in items)
    cg = sum(i[1] * np.asarray(i[2]) for i in items) / m
    I = np.zeros(3)
    for c in d.components:
        size = (c.hi - c.lo) * (0 if c.name in POINT_MASS else 1)
        r = c.centre - cg
        for k in range(3):
            o = [i for i in range(3) if i != k]
            I[k] += c.mass * (sum(size[i] ** 2 for i in o) / 12 + sum(r[i] ** 2 for i in o))
    If = d.frame.inertia()
    r = d.frame.cg - cg
    for k in range(3):
        o = [i for i in range(3) if i != k]
        I[k] += If[k] + d.frame.mass * sum(r[i] ** 2 for i in o)
    for cap in d.body.parts:
        r = (cap.a + cap.b) / 2 - cg
        for k in range(3):
            o = [i for i in range(3) if i != k]
            I[k] += cap.mass * sum(r[i] ** 2 for i in o)
    wb = d.params.wheelbase
    return {"mass": m, "cg": cg, "front_weight": 1 + cg[0] / wb, "inertia": I * 1e-6}


# ---- clashes ---------------------------------------------------------------------------

ALLOWED = {  # pairs that touch by design
    ("arm", "steering_wheel"), ("foot", "pedal_box"), ("shin", "pedal_box"), ("torso", "seat"), ("thigh", "seat"),
    ("head", "head_restraint"), ("anti_intrusion_plate", "impact_attenuator"),
}


def _allowed(a, b):
    return any((a.startswith(x) and b.startswith(y)) or (b.startswith(x) and a.startswith(y)) for x, y in ALLOWED)


def clashes(d: Design, clearance: float = 0.0) -> list[tuple[str, str, float]]:
    """Every pair closer than `clearance` (negative gap: overlap): components (boxes) with
    each other, with the frame tubes and with the driver's body; the body with the tubes.
    The point-mass items and the frame-side bracket points are left out."""
    out = []
    comps = [c for c in d.components if c.name not in POINT_MASS]
    f = d.frame
    for i, a in enumerate(comps):
        for b in comps[i + 1:]:
            g = box_box_gap(a.lo, a.hi, b.lo, b.hi)
            if g < clearance and not _allowed(a.name, b.name):
                out.append((a.name, b.name, g))
        for m in f.members:
            g = seg_box_dist(f.p(m.a), f.p(m.b), a.lo, a.hi) - m.tube.r
            if g < clearance and not (a.name == "anti_intrusion_plate" and m.roles[0] == "front_bulkhead"):
                out.append((a.name, m.name, g))
        for cap in d.body.parts:
            g = seg_box_dist(cap.a, cap.b, a.lo, a.hi) - cap.r
            if g < clearance and not _allowed(cap.name, a.name):
                out.append((cap.name, a.name, g))
    for cap in d.body.parts:
        for m in f.members:
            g = seg_seg_dist_3d(cap.a, cap.b, f.p(m.a), f.p(m.b)) - cap.r - m.tube.r
            if g < clearance:
                out.append((cap.name, m.name, g))
    return sorted(out, key=lambda t: t[2])


# ---- DV sensors -------------------------------------------------------------------------

def dv_volume_points(d: Design) -> np.ndarray:
    """DT.2.4.2.a: the volume formed by the outside surfaces of the chassis and tires
    (convex hull of the frame nodes and the tire outlines)."""
    pts = [v for v in d.frame.nodes.values()]
    for w in d.wheels():
        c = w.centre
        r = (w.hi[2] - w.lo[2]) / 2
        for y in (w.lo[1], w.hi[1]):
            for a in np.linspace(0, 2 * math.pi, 24, endpoint=False):
                pts.append(np.array([c[0] + r * math.cos(a), y, c[2] + r * math.sin(a)]))
    return np.array(pts)


def in_aero_zone(d: Design, c: Component) -> bool:
    """DT.2.4.2.b: the permitted Aerodynamic Device locations (T.7.5-T.7.7), boxed."""
    p, L = d.params, d.lay
    hr_plane = d.comp("head_restraint").lo[0]
    front_tire_front, rear_tire_rear = p.tire_radius, L.x_ra - p.tire_radius
    out_f = p.track_front / 2 + p.tire_width / 2
    in_f = p.track_front / 2 - p.tire_width / 2
    in_r = p.track_rear / 2 - p.tire_width / 2
    ok = True
    for q in c.corners():
        x, y, z = q[0], abs(q[1]), q[2]
        if x > front_tire_front + 700 or x < rear_tire_rear - 250:          # T.7.5
            return False
        if x >= 0:
            ok &= y <= out_f and z <= (250 if y > in_f else 500)            # T.7.6.1, T.7.7.1.b-c
        elif x >= L.x_ra:
            rear_zone = x <= hr_plane and y <= in_r
            ok &= z <= (1200 if rear_zone else 500)                          # T.7.6.2 (boxed), T.7.7.1
        else:
            ok &= x <= hr_plane and y <= in_r and z <= 1200                  # T.7.6.3, rear zone
    return bool(ok)


def fov(d: Design, s: Sensor) -> dict:
    """Forward view on the centreline: the steepest-down ray that clears the helmet, the
    front hoop top, the bulkhead/nose and the IA; where it meets the ground and a cone top.
    Distances are ahead of the front axle (x = 0)."""
    o = s.optical
    L, p = d.lay, d.params
    t = d.template
    obstacles = []                                        # (name, depression angle to clear it)
    hd = np.array([t.head[0], t.head[1]])
    dx, dz = hd[0] - o[0], o[2] - hd[1]
    if dx > 0:
        dist = math.hypot(dx, dz)
        obstacles.append(("helmet", math.degrees(math.atan2(dz, dx) - math.asin(min(1, drv.HEAD_D / 2 / dist)))))
    ia = d.comp("impact_attenuator")
    for name, (x, z) in (("front hoop top", (L.x_fh, L.fh_top)), ("bulkhead top", (L.x_fb, p.fb_top + 13)),
                         ("nose (IA top + 20)", (ia.hi[0], ia.hi[2] + 20)), ("steering wheel", (L.sw[0], L.sw[1] + 125))):
        if x - o[0] > 1:
            obstacles.append((name, math.degrees(math.atan2(o[2] - z, x - o[0]))))
    own = s.pitch + s.vfov / 2
    lim = min([own] + [a for _, a in obstacles])
    by = "sensor FOV" if lim == own else min(obstacles, key=lambda t: t[1])[0]
    tan = math.tan(math.radians(lim))
    ground = o[0] + o[2] / tan if lim > 0 else math.inf
    cone = o[0] + (o[2] - CONE_HEIGHT) / tan if lim > 0 and o[2] > CONE_HEIGHT else (
        o[0] if o[2] <= CONE_HEIGHT else math.inf)
    return {"depression_deg": lim, "limited_by": by, "ground_from_mm": ground, "cone_top_from_mm": cone,
            "obstacles": obstacles}


def report(d: Design) -> str:
    """A text summary: key dimensions, mass/CG, components, clashes, sensors, hardpoint
    attachments."""
    from kmslap.chassis.geom import hull_contains as _hc
    p, L, f = d.params, d.lay, d.frame
    mp = mass_properties(d)
    t = d.template
    lines = [
        f"frame: wheelbase {p.wheelbase:.0f}, track {p.track_front:.0f}/{p.track_rear:.0f}, "
        f"{len(f.members)} members, {f.mass:.1f} kg, CG ({f.cg[0]:.0f}, {f.cg[1]:.0f}, {f.cg[2]:.0f}) mm",
        f"  stations x: bulkhead {L.x_fb:.0f}, front hoop {L.x_fh:.0f}, main hoop {L.x_mh:.0f}, rear bulkhead "
        f"{L.x_rb:.0f} (front axle 0, rear axle {L.x_ra:.0f}); frame length {L.x_fb - L.x_rb + 25.4:.0f}",
        f"  hoops: front top {L.fh_top:.0f}, main top {L.mh_top:.0f}; upper SIS top {L.z_sis + 12.7:.0f}; "
        f"helmet top {t.helmet_top:.0f}",
        f"  driver: hip ({t.hip[0]:.0f}, {t.hip[1]:.0f}), torso {t.torso_angle:.0f} deg "
        f"({'reclined' if t.reclined else 'upright'}), pedal face {L.pedal_x:.0f}",
        f"car: {mp['mass']:.1f} kg with driver, CG ({mp['cg'][0]:.0f}, {mp['cg'][1]:.0f}, {mp['cg'][2]:.0f}) mm, "
        f"front {mp['front_weight'] * 100:.1f}%, inertia (xx, yy, zz) "
        f"({mp['inertia'][0]:.0f}, {mp['inertia'][1]:.0f}, {mp['inertia'][2]:.0f}) kg m^2",
    ]
    lines.append("clashes (gap < 0 mm):")
    cl = clashes(d)
    lines += [f"  {a} x {b}: {g:.0f} mm" for a, b, g in cl] or ["  none"]
    lines.append("sensors:")
    hull = dv_volume_points(d)
    for s in d.sensors:
        v = fov(d, s)
        inside = bool(_hc(hull, s.comp.corners()).all())
        zone = in_aero_zone(d, s.comp)
        lines.append(f"  {s.name}: DT.2.4.2 {'a (chassis+tires volume)' if inside else ''}"
                     f"{' b (aero zone)' if zone else ''}{'' if inside or zone else 'OUTSIDE both'}; "
                     f"lowest clear ray {v['depression_deg']:.1f} deg down ({v['limited_by']}): ground from "
                     f"{v['ground_from_mm'] / 1e3:.2f} m, cone tops from {v['cone_top_from_mm'] / 1e3:.2f} m ahead of the "
                     "front axle")
    g = hp.geometry(d.hardpoints)
    diff = {k: getattr(p, k) - v for k, v in g.items() if abs(getattr(p, k) - v) > 0.5}
    lines.append("hardpoints (frame side, left; how each lands on the frame)"
                 + (": frame differs from the suspension's geometry by " +
                    ", ".join(f"{k} {v:+.0f} mm" for k, v in diff.items()) if diff else
                    f": frame uses the suspension's wheelbase {g['wheelbase']:.0f}, tracks "
                    f"{g['track_front']:.0f}/{g['track_rear']:.0f}"))
    for k, (node, off, how) in sorted(d.frame.attachments.items()):
        if k.endswith("_L"):
            what = "on a node" if how == "node" else (
                f"new node on {how.split()[1]}, bracket {off:.0f} mm" if how.startswith("member") else
                f"OFF FRAME: new node + 2 stub tubes, {how.split()[1]} mm total (structure to design)")
            lines.append(f"  {k[:-2]:22s} {what}")
    return "\n".join(lines)
