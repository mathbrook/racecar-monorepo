"""CAD of the suspension from the hardpoints file, with build123d: wishbones, tie rods and
pushrods as tubes, simple uprights (the bearing housing with an ear to each joint),
rockers, dampers, and the wheel's envelope (tyre, rim barrel, rim centre), hub motor,
gearbox housing and brake disc as bodies. STEP (named parts), glTF (.glb) and PNG renders.

Needs build123d, outside the locked environment (accumulator/cad.sh); from analysis/:

    kmslap/accumulator/cad.sh -m kmslap.suspension.cad [--hardpoints kmslap/suspension/hardpoints.toml]
"""
from __future__ import annotations

import argparse
import math
from pathlib import Path

import build123d as bd
import numpy as np

from kmslap.suspension import hardpoints, packaging
from kmslap.suspension.geometry import heading, mirror, solve

COLORS = {"arm": (0.17, 0.47, 0.84), "rod": (0.1, 0.1, 0.1), "upright": (0.55, 0.57, 0.6),
          "rocker": (0.3, 0.3, 0.32), "damper": (0.92, 0.41, 0.2), "tyre": (0.12, 0.12, 0.12),
          "rim": (0.75, 0.76, 0.78), "motor": (0.11, 0.69, 0.48), "gearbox": (0.42, 0.44, 0.48),
          "disc": (0.62, 0.3, 0.3), "caliper": (0.9, 0.2, 0.2)}


def _tag(shape, label, color):
    shape.label = label
    shape.color = bd.Color(*COLORS[color])
    return shape


def _tube(a, b, r, label, color):
    a, b = np.asarray(a, float), np.asarray(b, float)
    L = float(np.linalg.norm(b - a))
    pl = bd.Plane(origin=tuple(a), z_dir=tuple((b - a) / L))
    cyl = bd.Cylinder(r, L, align=(bd.Align.CENTER, bd.Align.CENTER, bd.Align.MIN))
    return _tag(cyl.moved(bd.Location(pl)), label, color)


def _ring(r0, r1, u0, u1, label, color):
    """A solid of revolution about the wheel's axis (wheel frame: z = u)."""
    s = bd.Cylinder(r1, u1 - u0, align=(bd.Align.CENTER, bd.Align.CENTER, bd.Align.MIN))
    if r0 > 0:
        s = s - bd.Cylinder(r0, u1 - u0 + 2, align=(bd.Align.CENTER, bd.Align.CENTER, bd.Align.MIN)).moved(
            bd.Location((0, 0, -1)))
    return _tag(s.moved(bd.Location((0, 0, u0))), label, color)


def corner_parts(c, side: str, w: packaging.Wheel, h: packaging.HubDrive, clock: float):
    s = solve(c)
    P = {k: (v if side == "left" else mirror(v)) for k, v in s.pts.items()}
    axis = s.axis if side == "left" else mirror(s.axis)
    n = f"{c.name}_{side}"
    parts = []
    for a, b in (("uca_o", "uca_f"), ("uca_o", "uca_r"), ("lca_o", "lca_f"), ("lca_o", "lca_r")):
        parts.append(_tube(P[a], P[b], 8, f"{n}_{a[:3]}_{b[-1]}", "arm"))
    # the cross tube the pushrod sits on
    arm = c.rod_on
    if arm in ("lca", "uca"):
        f, r = P[f"{arm}_f"], P[f"{arm}_r"]
        o = P[f"{arm}_o"]
        t = np.dot(P["rod_o"] - o, ((f + r) / 2 - o)) / np.dot((f + r) / 2 - o, (f + r) / 2 - o)
        parts.append(_tube(o + t * (f - o), o + t * (r - o), 7, f"{n}_{arm}_rod_crossmember", "arm"))
    parts.append(_tube(P["tr_o"], P["tr_i"], 7, f"{n}_tie_rod", "rod"))
    parts.append(_tube(P["rod_o"], P["rod_i"], 8, f"{n}_{c.actuation}", "rod"))
    for a, b in (("rocker_pivot", "rod_i"), ("rocker_pivot", "spring_rocker"), ("rod_i", "spring_rocker")):
        parts.append(_tube(P[a], P[b], 7, f"{n}_rocker_{b}", "rocker"))
    parts.append(_tube(P["spring_rocker"], P["spring_chassis"], 18, f"{n}_damper", "damper"))
    # the wheel and what's inside it, in the wheel frame
    v = heading(axis) if side == "left" else -heading(axis)
    wl = bd.Location(bd.Plane(origin=tuple(P["wc"]), x_dir=tuple(v), z_dir=tuple(axis)))
    m0, m1 = h.motor_u
    wheel = [
        _ring(w.bead_r, w.tyre_od / 2, -w.tyre_width / 2, w.tyre_width / 2, f"{n}_tyre", "tyre"),
        _ring(w.barrel_inner_r, w.barrel_inner_r + 4, -w.flange_half, w.flange_half, f"{n}_rim_barrel", "rim"),
        _ring(0, w.barrel_inner_r, h.hub_flange_u, h.hub_flange_u + 8, f"{n}_rim_centre", "rim"),
        _ring(0, h.motor_od / 2, m0, m1, f"{n}_motor_{h.brand}", "motor"),
        _ring(0, h.housing_r, m1, h.hub_flange_u - 6, f"{n}_bearing_gearbox_housing", "gearbox"),
        _ring(h.disc_id / 2, h.disc_od / 2, h.disc_u - h.disc_t / 2, h.disc_u + h.disc_t / 2, f"{n}_brake_disc",
              "disc"),
    ]
    rc = sum(h.caliper_r) / 2
    cal = bd.Box(h.caliper_r[1] - h.caliper_r[0], 2 * rc * math.sin(math.radians(h.caliper_half_angle)),
                 h.caliper_u[1] - h.caliper_u[0], align=(bd.Align.CENTER, bd.Align.CENTER, bd.Align.MIN))
    cal = cal.moved(bd.Location((rc * math.cos(math.radians(clock)), rc * math.sin(math.radians(clock)),
                                 h.caliper_u[0]), (0, 0, 1), clock))
    wheel.append(_tag(cal, f"{n}_caliper", "caliper"))
    parts += [p.moved(wl) for p in wheel]
    # the upright: ears from the bearing housing to each joint, a ball at each
    wc = P["wc"]
    for j in ("uca_o", "lca_o", "tr_o"):
        d = P[j] - wc
        u = float(np.dot(d, axis))
        radial = d - u * axis
        base = wc + u * axis + radial / np.linalg.norm(radial) * (h.housing_r - 5)
        parts.append(_tube(base, P[j], 9, f"{n}_upright_ear_{j}", "upright"))
        parts.append(_tag(bd.Sphere(12).moved(bd.Location(tuple(P[j]))), f"{n}_joint_{j}", "upright"))
    return bd.Compound(children=parts, label=n)


def build(hp: dict, w: packaging.Wheel, h: packaging.HubDrive, clocks=(0.0, 0.0)):
    kids = []
    for (name, clock) in zip(("front", "rear"), clocks):
        for side in ("left", "right"):
            kids.append(corner_parts(hp[name], side, w, h, clock))
    return bd.Compound(children=kids, label="suspension")


def render(asm, path: Path, view=(22, -55), title="", hide=()):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from mpl_toolkits.mplot3d.art3d import Poly3DCollection
    polys, cols = [], []

    def walk(node):
        kids = getattr(node, "children", ())
        if kids:
            for k in kids:
                walk(k)
            return
        if any(x in node.label for x in hide):
            return
        verts, tris = node.tessellate(2.0, 0.6)
        col = tuple(node.color) if node.color is not None else (0.6, 0.6, 0.6, 1)
        for t in tris:
            polys.append([tuple(verts[j]) for j in t])
            cols.append(col)
    walk(asm)
    P = np.array([p for poly in polys for p in poly])
    lo, hi = P.min(axis=0), P.max(axis=0)
    fig = plt.figure(figsize=(12, 7), dpi=150)
    ax = fig.add_subplot(projection="3d")
    ax.add_collection3d(Poly3DCollection(polys, facecolors=cols, edgecolors="none", linewidths=0))
    ax.set_xlim(lo[0], hi[0])
    ax.set_ylim(lo[1], hi[1])
    ax.set_zlim(lo[2], hi[2])
    ax.set_box_aspect(tuple(hi - lo))
    ax.view_init(*view)
    ax.set_xlabel("x mm")
    ax.set_ylabel("y mm")
    ax.set_zlabel("z mm")
    ax.set_title(title, fontsize=9)
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


def export(hp_path: Path, out: Path, png=True):
    out.mkdir(parents=True, exist_ok=True)
    hp = hardpoints.load(hp_path)
    brand = hp["_meta"]["hub_motor"]
    w, h = packaging.Wheel(), packaging.hub_drive(brand)
    asm = build(hp, w, h)
    stem = f"suspension_{brand}"
    paths = [out / f"{stem}.step", out / f"{stem}.glb"]
    bd.export_step(asm, paths[0])
    bd.export_gltf(asm, str(paths[1]), binary=True, linear_deflection=0.5, angular_deflection=0.4)
    if png:
        title = f"Suspension, 10-inch wheels, {brand.upper()} hub motors (tyres hidden in the corner view)"
        p = out / f"{stem}_iso.png"
        render(asm, p, (22, -55), title)
        paths.append(p)
        # the front left corner with its tyre and rim off, to see inside the wheel
        corner = asm.children[0]
        p = out / f"{stem}_front_left_corner.png"
        render(corner, p, (15, -35), title, hide=("tyre", "rim_barrel"))
        paths.append(p)
    return paths


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--hardpoints", default=str(hardpoints.PATH))
    ap.add_argument("--out", default="out/suspension")
    ap.add_argument("--no-png", action="store_true")
    a = ap.parse_args(argv)
    for p in export(Path(a.hardpoints), Path(a.out), png=not a.no_png):
        print(p)


if __name__ == "__main__":
    main()
