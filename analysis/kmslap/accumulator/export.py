"""Dependency-free exports of a layout: a JSON description (numbers, Modules, every box)
and an OBJ box model (one object per part, cells as their bounding boxes). The real CAD
(STEP/STL/glTF with cylinders, holders with holes, PNG renders) is cad.py.
"""
from __future__ import annotations

import json
from pathlib import Path

from kmslap.accumulator import rules
from kmslap.accumulator.layout import Layout


def to_dict(lay: Layout) -> dict:
    d = lay.design
    return {
        "cell": lay.cell.model, "cell_name": lay.cell.name, "series": lay.series, "parallel": lay.parallel,
        "units": "m, kg, V, A, ohm, kg m^2; frame: x along the pack, y across, z up, origin at the outer min corner",
        "envelope": lay.envelope, "mass": lay.mass, "mass_by_kind": lay.mass_by_kind(), "cg": lay.cg,
        "inertia_about_cg": lay.inertia, "electrical": lay.electrical,
        "modules": [{"name": m.name, "series": m.series, "parallel": m.parallel, "mass": m.mass,
                     "v_max": dm.v_max, "energy_j": dm.energy_j, "compartment": [m.compartment.origin, m.compartment.size]}
                    for m, dm in zip(lay.modules, d.modules)],
        "rules": [{"rule": r.rule, "status": r.status, "reason": r.reason} for r in lay.results],
        "legal": lay.legal, "rules_summary": rules.summary(lay.results),
        "boxes": [{"name": i.box.name, "kind": i.box.kind, "origin": i.box.origin, "size": i.box.size, "mass": i.mass}
                  for i in lay.items],
    }


def write_json(lay: Layout, path: Path) -> Path:
    path.write_text(json.dumps(to_dict(lay), indent=1))
    return path


def write_obj(lay: Layout, path: Path) -> Path:
    """Every item's box as an OBJ object, in mm."""
    lines, v = [f"# {lay.cell.model} {lay.series}s{lay.parallel}p accumulator, boxes in mm"], 0
    for i in lay.items:
        if not i.box.kind:
            continue
        (x, y, z), (sx, sy, sz) = (c * 1e3 for c in i.box.origin), (c * 1e3 for c in i.box.size)
        lines.append(f"o {i.box.name}")
        for dz in (0, sz):
            for dx, dy in ((0, 0), (sx, 0), (sx, sy), (0, sy)):
                lines.append(f"v {x + dx:.2f} {y + dy:.2f} {z + dz:.2f}")
        f = [(1, 4, 3, 2), (5, 6, 7, 8), (1, 2, 6, 5), (2, 3, 7, 6), (3, 4, 8, 7), (4, 1, 5, 8)]
        lines += ["f " + " ".join(str(v + k) for k in face) for face in f]
        v += 8
    path.write_text("\n".join(lines) + "\n")
    return path
