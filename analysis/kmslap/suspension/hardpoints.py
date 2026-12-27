"""The hardpoints file: the suspension's points for the chassis (tq #494) and the CAD.

Schema "kmslap.suspension.hardpoints/1" (TOML), defined here because the chassis package
had none yet; the chassis reads the same file:

    schema = "kmslap.suspension.hardpoints/1"
    units = "mm"
    frame = "..."                  # x forward from the front axle (the rear axle is at
                                   # x = -wheelbase), y left, z up from the ground, static
                                   # ride height with the driver, rack centred
    wheelbase = 1615.4
    hub_motor = "dti"              # the motor the uprights were packaged for
    [front] / [rear]               # one table per axle; the LEFT corner, the right mirrors y
    actuation = "pushrod"          # or "pullrod"
    rod_on = "lca"                 # the push/pullrod's outer end: on the lower (lca) or
                                   # upper (uca) wishbone, or the upright
    steered = true
    loaded_radius = 203.0
    half_track = 610.0             # contact patch centre's y
    spin_axis = [x, y, z]          # unit, outboard, static
    rocker_axis = [x, y, z]        # unit, through rocker_pivot
    chassis_points = [...]         # the points the frame must carry (nodes or brackets)
    [front.points]                 # every point [x, y, z]:
      uca_f, uca_r, uca_o          #   upper wishbone: front and rear chassis pickups, ball joint
      lca_f, lca_r, lca_o          #   lower wishbone
      tr_i, tr_o                   #   tie rod (front: rack end) / toe link (rear), inner, outer
      wc                           #   wheel centre
      rod_o, rod_i                 #   push/pullrod: on the arm, on the rocker
      rocker_pivot                 #   rocker's pivot (on the chassis)
      spring_rocker, spring_chassis  # damper eyes

Anything else in a table (e.g. [front.measured]: the design's numbers at static) is
information, not read back.
"""
from __future__ import annotations

import tomllib
from pathlib import Path

import numpy as np

from kmslap.suspension.geometry import CHASSIS_POINTS, POINTS, Corner

SCHEMA = "kmslap.suspension.hardpoints/1"
FRAME = ("x forward from the front axle (rear axle at x = -wheelbase), y left, z up from the ground; "
         "static ride height with the driver, rack centred; left corners, the right ones mirror y")
PATH = Path(__file__).resolve().parent / "hardpoints.toml"
NOTES = {
    "uca_f": "upper wishbone, front chassis pickup", "uca_r": "upper wishbone, rear chassis pickup",
    "uca_o": "upper ball joint", "lca_f": "lower wishbone, front chassis pickup",
    "lca_r": "lower wishbone, rear chassis pickup", "lca_o": "lower ball joint",
    "tr_i": "tie rod inner (rack end) / toe link chassis end", "tr_o": "tie rod / toe link outer, on the upright",
    "wc": "wheel centre", "rod_o": "push/pullrod outer end", "rod_i": "push/pullrod on the rocker",
    "rocker_pivot": "rocker pivot (chassis)", "spring_rocker": "damper eye on the rocker",
    "spring_chassis": "damper eye on the chassis",
}


def _vec(v):
    return "[" + ", ".join(f"{x:.3f}" for x in v) + "]"


def _val(v):
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, str):
        return f'"{v}"'
    if isinstance(v, (int, float, np.floating)):
        return f"{float(v):.6g}"
    if isinstance(v, (list, tuple, np.ndarray)):
        return _vec(v)
    raise TypeError(v)


def dumps(corners: dict, wheelbase: float, hub_motor: str, measured: dict | None = None, header: str = "") -> str:
    lines = [f"# {ln}" if ln else "#" for ln in header.splitlines()]
    lines += [f'schema = "{SCHEMA}"', 'units = "mm"', f'frame = "{FRAME}"', f"wheelbase = {wheelbase:.3f}",
              f'hub_motor = "{hub_motor}"', ""]
    for name, c in corners.items():
        lines += [f"[{name}]", f'actuation = "{c.actuation}"', f'rod_on = "{c.rod_on}"',
                  f"steered = {_val(c.steered)}", f"loaded_radius = {c.loaded_radius:.3f}",
                  f"half_track = {_half_track(c):.3f}", f"x_axle = {c.x_axle:.3f}",
                  f"spin_axis = [{', '.join(f'{x:.8f}' for x in c.spin_axis)}]",
                  f"rocker_axis = [{', '.join(f'{x:.8f}' for x in c.rocker_axis)}]",
                  "chassis_points = [" + ", ".join(f'"{k}"' for k in CHASSIS_POINTS) + "]", "",
                  f"[{name}.points]"]
        for k in POINTS:
            lines.append(f"{k} = {_vec(c.p[k])}".ljust(52) + f"  # {NOTES[k]}")
        if measured and name in measured:
            lines += ["", f"[{name}.measured]  # the design's numbers at static (information only)"]
            for k, v in measured[name].items():
                lines.append(f"{k} = {_val(v)}")
        lines.append("")
    return "\n".join(lines)


def _half_track(c: Corner) -> float:
    from kmslap.suspension.geometry import solve
    return float(solve(c).pts["cp"][1])


def loads(text: str) -> dict:
    d = tomllib.loads(text)
    if d.get("schema") != SCHEMA:
        raise ValueError(f"not a {SCHEMA} file (schema = {d.get('schema')!r})")
    out = {}
    for name in ("front", "rear"):
        t = d[name]
        out[name] = Corner(name, {k: np.array(t["points"][k], float) for k in POINTS}, np.array(t["spin_axis"]),
                           t["loaded_radius"], t["actuation"], t["rod_on"], np.array(t["rocker_axis"]),
                           t["steered"], t.get("x_axle", 0.0))
    out["_meta"] = {k: d[k] for k in ("wheelbase", "hub_motor", "units", "frame")}
    return out


def load(path: Path | str = PATH) -> dict:
    return loads(Path(path).read_text())
