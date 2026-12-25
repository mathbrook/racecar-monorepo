"""CAD of a generated layout with build123d (OpenCascade): a STEP assembly with named
parts, an STL, a binary glTF (colours kept, opens in any browser viewer) and PNG renders.

Needs build123d, which isn't in the locked environment (see cad.sh); from analysis/:

    kmslap/accumulator/cad.sh -m kmslap.accumulator.cad cosmx 140 1
    kmslap accumulator cad cosmx 140 1            # the same, through the CLI

Parts, in mm: the container (floor, external walls, lid at the rules' thicknesses, an
intermediate floor per extra layer), the internal walls around each Module and the
IR-bay barrier, each Module's cells (pouch stacks with tabs, or 21700s standing in holder
plates with their holes cut), busbars as plates, the BMS board, the IR / fuse / MSD bay
contents, and the eight mounting tabs with their bolt holes. Geometry comes from
layout.generate; this module only draws it.
"""
from __future__ import annotations

import argparse
from collections import defaultdict
from pathlib import Path

import build123d as bd

from kmslap.accumulator import cells, layout
from kmslap.accumulator.export import write_json

MM = 1e3
COLORS = {
    "cell_a": (0.20, 0.35, 0.75), "cell_b": (0.35, 0.55, 0.90), "tab": (0.85, 0.75, 0.45),
    "holder": (0.15, 0.15, 0.15), "busbar": (0.80, 0.45, 0.20), "bms": (0.10, 0.55, 0.25),
    "wall": (0.70, 0.72, 0.75), "floor": (0.55, 0.57, 0.60), "lid": (0.80, 0.82, 0.85),
    "ir": (0.85, 0.15, 0.15), "fuse": (0.95, 0.85, 0.20), "msd": (0.95, 0.50, 0.05), "mount": (0.40, 0.40, 0.45),
}


def _box(b: layout.Box, label: str, color: str) -> bd.Solid:
    s = bd.Box(*(v * MM for v in b.size), align=bd.Align.MIN).moved(bd.Location(tuple(v * MM for v in b.origin)))
    return _tag(s, label, color)


def _tag(shape, label, color):
    shape.label = label
    shape.color = bd.Color(*COLORS[color])
    return shape


def _module_parts(lay: layout.Layout, geom: layout.ModuleGeom, items: list) -> bd.Compound:
    cell = lay.cell
    parts = []
    group_of = {i: g for g, members in enumerate(geom.groups) for i in members}
    cell_boxes = [i.box for i in items if i.box.kind == "cell"]
    if cell.form == "cylindrical":
        r, h = cell.size[0] / 2 * MM, cell.size[1] * MM
        proto = bd.Cylinder(r, h, align=(bd.Align.CENTER, bd.Align.CENTER, bd.Align.MIN))
        for k, b in enumerate(cell_boxes):
            x, y, z = (v * MM for v in b.origin)
            parts.append(_tag(proto.moved(bd.Location((x + r, y + r, z))), f"{geom.name}_cell{k}",
                              "cell_a" if group_of[k] % 2 == 0 else "cell_b"))
        for i in items:
            if i.box.kind == "holder":
                plate = _box(i.box, "", "holder")
                z0 = i.box.origin[2] * MM
                holes = [bd.Cylinder(r + 0.2, i.box.size[2] * MM + 2, align=(bd.Align.CENTER, bd.Align.CENTER, bd.Align.MIN))
                         .moved(bd.Location((b.origin[0] * MM + r, b.origin[1] * MM + r, z0 - 1))) for b in cell_boxes]
                plate = plate.cut(*holes)
                parts.append(_tag(plate, i.box.name.replace("/", "_"), "holder"))
    else:
        t, w, h = (v * MM for v in cell.size)
        tab_w, tab_h, tab_t = min(35.0, w * 0.3), 12.0, 0.4
        for k, b in enumerate(cell_boxes):
            x, y, z = (v * MM for v in b.origin)
            body = bd.Box(t, w, h, align=bd.Align.MIN).moved(bd.Location((x, y, z)))
            parts.append(_tag(body, f"{geom.name}_cell{k}", "cell_a" if group_of[k] % 2 == 0 else "cell_b"))
            for side, yy in (("pos", y + w * 0.2), ("neg", y + w * 0.8 - tab_w)):
                tab = bd.Box(tab_t, tab_w, tab_h, align=bd.Align.MIN).moved(bd.Location((x + t / 2 - tab_t / 2, yy, z + h)))
                parts.append(_tag(tab, f"{geom.name}_cell{k}_tab_{side}", "tab"))
        for i in items:
            if i.box.kind == "holder" and "endplate" in i.box.name:
                parts.append(_box(i.box, i.box.name.replace("/", "_"), "holder"))
    for i in items:
        if i.box.kind == "busbar":
            parts.append(_box(i.box, i.box.name.replace("/", "_"), "busbar"))
        elif i.box.kind == "bms":
            parts.append(_box(i.box, f"{geom.name}_bms", "bms"))
    return bd.Compound(children=parts, label=geom.name)


def _ir_bay(b: layout.Box) -> bd.Compound:
    """Two IRs, the main fuse, the precharge/discharge board and the MSD in the IR bay."""
    (x, y, z), (sx, sy, sz) = (tuple(v * MM for v in b.origin), tuple(v * MM for v in b.size))
    parts = []
    for k, yy in enumerate((y + 15, y + sy - 15 - 45)):
        relay = bd.Box(60, 45, min(60, sz - 5), align=bd.Align.MIN).moved(bd.Location((x + 15, yy, z)))
        parts.append(_tag(relay, f"isolation_relay_{'pos' if k == 0 else 'neg'}", "ir"))
    fuse = bd.Cylinder(12, min(90, sy * 0.4), rotation=(90, 0, 0)).moved(bd.Location((x + sx / 2, y + sy / 2, z + 15)))
    parts.append(_tag(fuse, "main_fuse", "fuse"))
    pc = bd.Box(sx * 0.6, 60, 1.6, align=bd.Align.MIN).moved(bd.Location((x + 10, y + sy / 2 - 30, z + min(70, sz - 10))))
    parts.append(_tag(pc, "precharge_discharge_board", "bms"))
    msd = bd.Box(40, 50, min(45, sz - 5), align=bd.Align.MIN).moved(bd.Location((x + sx - 45, y + sy / 2 + 50, z)))
    parts.append(_tag(msd, "msd", "msd"))
    return bd.Compound(children=parts, label="ir_fuse_msd_bay")


def build(lay: layout.Layout) -> bd.Compound:
    by_module = defaultdict(list)
    container, tabs = [], []
    ir_box = None
    for i in lay.items:
        k, name = i.box.kind, i.box.name
        if k in ("cell", "holder", "busbar", "bms") and "/" in name:
            by_module[name.split("/")[0]].append(i)
        elif k in ("wall", "floor", "lid"):
            container.append(_box(i.box, name, k))
        elif k == "busbar":
            container.append(_box(i.box, name, "busbar"))
        elif k == "tab":
            tab = _box(i.box, f"mount_{name}", "mount")
            cx, cy, _ = (v * MM for v in i.box.center)
            hole = bd.Cylinder(4.25, i.box.size[2] * MM + 2).moved(bd.Location((cx, cy, i.box.center[2] * MM)))
            tabs.append(_tag(tab.cut(hole), f"mount_{name}", "mount"))
        elif k == "ir":
            ir_box = i.box
    modules = [_module_parts(lay, g, by_module[g.name]) for g in lay.modules]
    children = [bd.Compound(children=container, label="container"),
                bd.Compound(children=tabs, label="mounting_tabs"), *modules]
    if ir_box is not None:
        children.append(_ir_bay(ir_box))
    return bd.Compound(children=children, label=f"accumulator_{lay.cell.name}_{lay.series}s{lay.parallel}p")


def _hidden_for_render(label: str, lay: layout.Layout) -> bool:
    """Lid and the near external walls off, so the inside shows."""
    return label in ("lid", "wall_y0", "wall_x1")


def render(asm: bd.Compound, lay: layout.Layout, path: Path, view=(28, -60), title=""):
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
        if _hidden_for_render(node.label, lay):
            return
        verts, tris = node.tessellate(1.5, 0.6)
        col = tuple(node.color) if node.color is not None else (0.6, 0.6, 0.6, 1)
        for t in tris:
            polys.append([tuple(verts[j]) for j in t])
            colors.append(col)
    walk(asm)
    L, W, H = (v * MM for v in lay.envelope)
    fig = plt.figure(figsize=(12, 6), dpi=150)
    ax = fig.add_subplot(projection="3d")
    ax.add_collection3d(Poly3DCollection(polys, facecolors=colors, edgecolors="none", linewidths=0))
    ax.set_xlim(0, L)
    ax.set_ylim(0, W)
    ax.set_zlim(0, H)
    ax.set_box_aspect((L, W, H))
    ax.view_init(*view)
    ax.set_xlabel("x mm")
    ax.set_ylabel("y mm")
    ax.set_zlabel("z mm")
    ax.set_title(title, fontsize=9)
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


def export(lay: layout.Layout, out: Path, png: bool = True) -> list[Path]:
    out.mkdir(parents=True, exist_ok=True)
    stem = f"accumulator_{lay.cell.name}_{lay.series}s{lay.parallel}p_{len(lay.modules)}m"
    asm = build(lay)
    paths = [out / f"{stem}.step", out / f"{stem}.stl", out / f"{stem}.glb", out / f"{stem}.json"]
    bd.export_step(asm, paths[0])
    bd.export_stl(asm, paths[1], tolerance=0.2, angular_tolerance=0.3)
    bd.export_gltf(asm, str(paths[2]), binary=True, linear_deflection=0.2, angular_deflection=0.3)
    write_json(lay, paths[3])
    (out / f"{stem}.txt").write_text(layout.describe(lay) + "\n")
    paths.append(out / f"{stem}.txt")
    if png:
        e = lay.electrical
        title = (f"{lay.cell.model} {lay.series}s{lay.parallel}p, {len(lay.modules)} Modules: {e['v_max']:.0f} V, "
                 f"{e['energy_kwh']:.1f} kWh, {lay.mass:.1f} kg (lid and near walls hidden)")
        for name, view in (("iso", (28, -60)), ("top", (89, -90))):
            p = out / f"{stem}_{name}.png"
            render(asm, lay, p, view, title)
            paths.append(p)
    return paths


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cell", help=f"one of {', '.join(cells.CELLS)} or a datasheet path")
    ap.add_argument("series", type=int)
    ap.add_argument("parallel", type=int)
    ap.add_argument("--modules", type=int, default=None)
    ap.add_argument("--rows", type=int, default=2)
    ap.add_argument("--layers", type=int, default=1)
    ap.add_argument("--out", default="out/accumulator")
    ap.add_argument("--no-png", action="store_true")
    a = ap.parse_args(argv)
    lay = layout.generate(cells.load(a.cell), a.series, a.parallel, a.modules, a.rows, a.layers)
    for p in export(lay, Path(a.out), png=not a.no_png):
        print(p)


if __name__ == "__main__":
    main()
