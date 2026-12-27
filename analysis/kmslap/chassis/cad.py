"""CAD of the packaged chassis with build123d: every tube at its section (hollow round or
square), the 95th-percentile driver (the F.5.6.5 template as thin discs on the centreline
and a translucent capsule body), the packaged components as simple bodies, the wheels.
STEP assembly with named parts, STL, binary glTF (colours), an iso PNG and a side PNG with
the DV sensors' forward rays.

Needs build123d, kept out of the locked environment; run through the accumulator
toolkit's cad.sh, from analysis/:

    kmslap/accumulator/cad.sh -m kmslap.chassis.cad --out out/chassis
    kmslap chassis cad                                   # the same, through the CLI
"""
from __future__ import annotations

import argparse
import math
from pathlib import Path

import build123d as bd
import numpy as np

from kmslap.chassis import driver as drv
from kmslap.chassis import packaging as pk

GROUP_COLOR = {
    "main_hoop": (0.85, 0.15, 0.15), "front_hoop": (0.85, 0.35, 0.10), "shoulder_harness_bar": (0.80, 0.10, 0.40),
    "main_hoop_bracing": (0.95, 0.55, 0.10), "front_hoop_bracing": (0.95, 0.70, 0.10),
    "side_impact": (0.15, 0.35, 0.85), "front_bulkhead": (0.10, 0.60, 0.30), "front_bulkhead_brace": (0.10, 0.60, 0.30),
    "front_bulkhead_support": (0.30, 0.70, 0.45), "harness_attachment": (0.55, 0.20, 0.75),
    "battery_protection": (0.20, 0.55, 0.85), "main_hoop_bracing_support": (0.45, 0.65, 0.90),
    "rear_impact": (0.10, 0.45, 0.65), "structural": (0.55, 0.57, 0.60), "non_primary": (0.68, 0.70, 0.73),
}
KIND_COLOR = {"ts": (0.95, 0.45, 0.05), "glv": (0.10, 0.55, 0.25), "cooling": (0.30, 0.65, 0.90),
              "dv": (0.65, 0.10, 0.75), "control": (0.25, 0.25, 0.28), "driver_kit": (0.15, 0.15, 0.15),
              "wheel": (0.12, 0.12, 0.12), "body": (0.75, 0.75, 0.78)}
SKIN = (0.93, 0.76, 0.62)


def _tag(s, label, rgb, alpha=1.0):
    if isinstance(s, list):             # a boolean that left several solids
        s = bd.Compound(list(s))
    s.label = label
    s.color = bd.Color(*rgb, alpha)
    return s


def _tube(a, b, t) -> bd.Solid:
    a, b = np.asarray(a, float), np.asarray(b, float)
    L = float(np.linalg.norm(b - a))
    plane = bd.Plane(origin=tuple(a), z_dir=tuple((b - a) / L))
    if t.shape == "square":
        outer = bd.Solid.make_box(t.od, t.od, L, plane.shift_origin(plane.origin - plane.x_dir * t.od / 2
                                                                    - plane.y_dir * t.od / 2))
        i = t.od - 2 * t.wall
        inner = bd.Solid.make_box(i, i, L, plane.shift_origin(plane.origin - plane.x_dir * i / 2 - plane.y_dir * i / 2))
    else:
        outer = bd.Solid.make_cylinder(t.r, L, plane)
        inner = bd.Solid.make_cylinder(t.r - t.wall, L, plane)
    return outer.cut(inner)


def _capsule(a, b, r) -> bd.Solid:
    a, b = np.asarray(a, float), np.asarray(b, float)
    s = bd.Solid.make_sphere(r).moved(bd.Location(tuple(a)))
    L = float(np.linalg.norm(b - a))
    if L > 1:
        s = s.fuse(bd.Solid.make_cylinder(r, L, bd.Plane(origin=tuple(a), z_dir=tuple((b - a) / L))),
                   bd.Solid.make_sphere(r).moved(bd.Location(tuple(b))))
    return s


def _component(c: pk.Component) -> bd.Solid:
    lo, hi = c.lo, c.hi
    size = hi - lo
    ctr = (lo + hi) / 2
    if c.shape == "cyl_y":
        r = min(size[0], size[2]) / 2
        s = bd.Solid.make_cylinder(r, size[1], bd.Plane(origin=(ctr[0], lo[1], ctr[2]), z_dir=(0, 1, 0)))
        rim = bd.Solid.make_cylinder(127, size[1] + 2, bd.Plane(origin=(ctr[0], lo[1] - 1, ctr[2]), z_dir=(0, 1, 0)))
        return s.cut(rim).fuse(bd.Solid.make_cylinder(60, size[1], bd.Plane(origin=(ctr[0], lo[1], ctr[2]),
                                                                              z_dir=(0, 1, 0))))
    if c.shape == "cyl_x":
        r = min(size[1], size[2]) / 2
        ring = bd.Solid.make_torus(r - 12, 12, bd.Plane(origin=tuple(ctr), z_dir=(1, 0, 0)))
        return ring
    if c.shape == "cyl_z":
        r = min(size[0], size[1]) / 2
        return bd.Solid.make_cylinder(r, size[2], bd.Plane(origin=(ctr[0], ctr[1], lo[2])))
    return bd.Solid.make_box(*(float(v) for v in size), bd.Plane(origin=tuple(float(v) for v in lo)))


def _suspension(hardpoints, motor: str):
    """The suspension's CAD (kmslap.suspension.cad: links, uprights, rockers, dampers, hub
    motors, wheels) from the same hardpoints file."""
    from kmslap.suspension import cad as scad
    from kmslap.suspension import hardpoints as shp
    from kmslap.suspension import packaging as spk
    return scad.build(shp.load(hardpoints or shp.PATH), spk.Wheel(), spk.hub_drive(motor))


def build(d: pk.Design, suspension: bool = True, motor: str = "dti", hardpoints=None) -> bd.Compound:
    """The frame, the driver, the packaged parts and (`suspension`) the suspension with its
    wheels in place of the wheel envelopes."""
    f = d.frame
    tubes = []
    for m in f.members:
        tubes.append(_tag(_tube(f.p(m.a), f.p(m.b), m.tube), m.name, GROUP_COLOR.get(m.roles[0], (0.5, 0.5, 0.5))))
    comps = [_tag(_component(c), c.name, KIND_COLOR[c.kind]) for c in d.components
             if c.name not in pk.POINT_MASS and not (suspension and c.kind == "wheel")]
    sus = [_suspension(hardpoints, motor)] if suspension else []
    t = d.template
    tpl = []
    for name, (x, z), dia in (("template_hips", t.hip, drv.HIP_D), ("template_shoulders", t.shoulder, drv.SHOULDER_D),
                              ("template_head", t.head, drv.HEAD_D)):
        tpl.append(_tag(bd.Solid.make_cylinder(dia / 2, 6, bd.Plane(origin=(x, -3, z), z_dir=(0, 1, 0))), name,
                        (0.95, 0.85, 0.10)))
    body = [_tag(_capsule(c.a, c.b, c.r), f"driver_{c.name}", SKIN, 0.45) for c in d.body.parts]
    return bd.Compound(children=[bd.Compound(children=tubes, label="frame"),
                                 bd.Compound(children=tpl + body, label="driver_95th"),
                                 bd.Compound(children=comps, label="packaging")] + sus, label="chassis")


def render(asm: bd.Compound, d: pk.Design, path: Path, view=(22, -125), title="", hide=(), zoom=1.5):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from mpl_toolkits.mplot3d.art3d import Poly3DCollection
    polys, colors = [], []

    def walk(node):
        kids = getattr(node, "children", ())
        if kids:
            for c in kids:
                walk(c)
            return
        if any((node.label or "").startswith(h) for h in hide):
            return
        verts, tris = node.tessellate(3.0, 0.8)
        col = tuple(node.color) if node.color is not None else (0.6, 0.6, 0.6, 1)
        for tr in tris:
            polys.append([tuple(verts[j]) for j in tr])
            colors.append(col)
    walk(asm)
    L = d.lay
    x0, x1 = L.x_rb - 300, L.x_fb + 300
    fig = plt.figure(figsize=(14, 7), dpi=150)
    ax = fig.add_subplot(projection="3d")
    ax.add_collection3d(Poly3DCollection(polys, facecolors=colors, edgecolors="none", linewidths=0))
    ax.set_xlim(x0, x1)
    ax.set_ylim(-800, 800)
    ax.set_zlim(0, 1300)
    ax.set_box_aspect((x1 - x0, 1600, 1300), zoom=zoom)
    ax.view_init(*view)
    ax.set_axis_off()
    ax.set_title(title, fontsize=9)
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


def side_view(d: pk.Design, path: Path):
    """2D side view: tubes, template circles, components, sensor rays to the ground."""
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.patches import Circle, Rectangle
    f, t, L = d.frame, d.template, d.lay
    fig, ax = plt.subplots(figsize=(16, 6), dpi=130)
    for m in f.members:
        a, b = f.p(m.a), f.p(m.b)
        ax.plot([a[0], b[0]], [a[2], b[2]], color=GROUP_COLOR.get(m.roles[0], (0.5, 0.5, 0.5)), lw=1.4)
    for c in d.components:
        if c.name in pk.POINT_MASS:
            continue
        if c.kind == "wheel" and c.lo[1] < 0:
            continue
        if c.kind == "wheel":
            ax.add_patch(Circle(((c.lo[0] + c.hi[0]) / 2, (c.lo[2] + c.hi[2]) / 2), (c.hi[0] - c.lo[0]) / 2,
                                fill=False, color="k", lw=1))
            continue
        ax.add_patch(Rectangle((c.lo[0], c.lo[2]), c.hi[0] - c.lo[0], c.hi[2] - c.lo[2], alpha=0.35,
                               color=KIND_COLOR[c.kind]))
        ax.annotate(c.name, ((c.lo[0] + c.hi[0]) / 2, c.hi[2]), fontsize=5, ha="center")
    for (x, z), dia in ((t.hip, drv.HIP_D), (t.shoulder, drv.SHOULDER_D), (t.head, drv.HEAD_D)):
        ax.add_patch(Circle((x, z), dia / 2, fill=False, color=(0.8, 0.6, 0.0), lw=1.5))
    for cap in d.body.parts:
        if cap.a[1] >= 0:
            ax.plot([cap.a[0], cap.b[0]], [cap.a[2], cap.b[2]], color=SKIN, lw=cap.r / 6, alpha=0.5,
                    solid_capstyle="round")
    ax.plot([L.x_mh, L.x_fh], [L.mh_top, L.fh_top], "k--", lw=0.6)
    for s in d.sensors:
        v = pk.fov(d, s)
        o = s.optical
        g = v["ground_from_mm"]
        if math.isfinite(g):
            ax.plot([o[0], g], [o[2], 0], color=KIND_COLOR["dv"], lw=0.8, ls=":")
            ax.annotate(f"{s.name}: ground from {g / 1e3:.2f} m", (min(g, L.x_fb + 1500), 40), fontsize=6,
                        color=KIND_COLOR["dv"])
    ax.axhline(0, color="k", lw=0.5)
    ax.set_aspect("equal")
    ax.set_xlim(L.x_rb - 300, L.x_fb + 3000)
    ax.set_ylim(-50, 1350)
    ax.set_xlabel("x mm (forward; front axle 0)")
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


def export(d: pk.Design, out: Path, png: bool = True, motor: str = "dti", hardpoints=None) -> list[Path]:
    out.mkdir(parents=True, exist_ok=True)
    stem = "chassis_spaceframe"
    asm = build(d, motor=motor, hardpoints=hardpoints)
    paths = [out / f"{stem}.step", out / f"{stem}.stl", out / f"{stem}.glb"]
    bd.export_step(asm, paths[0])
    bd.export_stl(asm, paths[1], tolerance=0.3, angular_tolerance=0.4)
    bd.export_gltf(asm, str(paths[2]), binary=True, linear_deflection=0.3, angular_deflection=0.4)
    from kmslap.chassis import export as ex
    paths.append(ex.write_json(d, out / f"{stem}.json"))
    (out / f"{stem}.txt").write_text(pk.report(d) + "\n")
    paths.append(out / f"{stem}.txt")
    if png:
        mp = pk.mass_properties(d)
        title = (f"Steel spaceframe, wheelbase {d.params.wheelbase:.0f} mm, frame {d.frame.mass:.1f} kg; car "
                 f"{mp['mass']:.0f} kg with driver, CG height {mp['cg'][2]:.0f} mm")
        p = out / f"{stem}_iso.png"
        render(asm, d, p, title=title, zoom=1.2)
        paths.append(p)
        p = out / f"{stem}_side.png"
        side_view(d, p)
        paths.append(p)
        # from behind and to the left, above: the angle of HyTech's rear-bay shop photo
        # (refs/teams/hytech/photos), without the driver
        p = out / f"{stem}_rear34.png"
        render(asm, d, p, view=(30, 150), title=title + " (rear 3/4, driver hidden)",
               hide=("driver_", "template_", "zed_x"), zoom=1.15)
        paths.append(p)
    return paths


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", default="out/chassis")
    ap.add_argument("--hardpoints", default=None)
    ap.add_argument("--motor", default="dti", choices=("dti", "amk"))
    ap.add_argument("--no-png", action="store_true")
    a = ap.parse_args(argv)
    d = pk.design(hardpoints=a.hardpoints, motor=a.motor)
    for p in export(d, Path(a.out), png=not a.no_png, motor=a.motor, hardpoints=a.hardpoints):
        print(p)


if __name__ == "__main__":
    main()
