"""JSON of a packaged chassis (no extra dependencies): nodes, members with roles and tubes,
components, mass properties (for kmslap's car model), torsional stiffness, rules results."""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np

from kmslap.chassis import packaging as pk
from kmslap.chassis import rules, stiffness


def as_dict(d: pk.Design) -> dict:
    f = d.frame
    mp = pk.mass_properties(d)
    tor = stiffness.torsion(f)
    return {
        "axes": "ISO 8855: x forward, y left, z up, mm; origin on the ground under the front axle",
        "params": {k: v for k, v in vars(d.params).items() if isinstance(v, (int, float, tuple, type(None)))},
        "nodes": {k: [round(float(c), 2) for c in v] for k, v in f.nodes.items()},
        "members": [{"name": m.name, "a": m.a, "b": m.b, "roles": list(m.roles), "piece": m.piece,
                     "tube": {"od": m.tube.od, "wall": m.tube.wall, "shape": m.tube.shape,
                              "material": m.tube.material},
                     "length": round(f.length(m), 1)} for m in f.members],
        "frame": {"mass_kg": f.mass, "cg_mm": f.cg.tolist(), "inertia_kgm2": (f.inertia() * 1e-6).tolist()},
        "torsion": {"stiffness_nm_per_deg": float(tor["stiffness_nm_per_deg"]), "torque_nm": float(tor["torque_nm"]),
                    "front_nodes": tor["front_nodes"], "rear_nodes": tor["rear_nodes"]},
        "car": {"mass_kg": mp["mass"], "cg_mm": mp["cg"].tolist(), "front_weight": mp["front_weight"],
                "inertia_kgm2": mp["inertia"].tolist(),
                "items": [{"name": n, "mass_kg": m, "at_mm": np.asarray(p).tolist()} for n, m, p in pk.mass_items(d)]},
        "components": [{"name": c.name, "kind": c.kind, "lo": c.lo.tolist(), "hi": c.hi.tolist(), "mass_kg": c.mass,
                        "source": c.source} for c in d.components],
        "attachments": {k: {"node": n, "offset_mm": o, "how": h} for k, (n, o, h) in f.attachments.items()},
        "rules": [{"rule": r.rule, "status": r.status, "reason": r.reason} for r in rules.check(d)],
    }


def write_json(d: pk.Design, path: Path) -> Path:
    path = Path(path)
    path.write_text(json.dumps(as_dict(d), indent=1, default=float))
    return path
