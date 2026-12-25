"""Read the suspension hardpoints (#495's file, schema "kmslap.suspension.hardpoints/1",
defined in kmslap/suspension/hardpoints.py): mm, x forward from the front axle (rear axle
at x = -wheelbase), y left, z up from the ground; left corners, the right mirrors y. Each
axle table has `chassis_points` (what the frame carries), `half_track`, `loaded_radius`
and [axle.points].

Read-only here, with no import of kmslap.suspension: the chassis reads
kmslap/suspension/hardpoints.toml when it exists, else hardpoints_snapshot.toml (a copy
at #495's 1ed7933, until that branch merges).
"""
from __future__ import annotations

import tomllib
from pathlib import Path

import numpy as np

SCHEMA = "kmslap.suspension.hardpoints/1"
SUSPENSION = Path(__file__).resolve().parent.parent / "suspension" / "hardpoints.toml"
SNAPSHOT = Path(__file__).with_name("hardpoints_snapshot.toml")
DEFAULT_CHASSIS_POINTS = ("uca_f", "uca_r", "lca_f", "lca_r", "tr_i", "rocker_pivot", "spring_chassis")


def default_path() -> Path:
    return SUSPENSION if SUSPENSION.exists() else SNAPSHOT


def load(path: str | Path | None = None) -> dict:
    d = tomllib.loads(Path(path or default_path()).read_text())
    if d.get("schema") != SCHEMA:
        raise ValueError(f"hardpoints schema {d.get('schema')!r}, this reader wants {SCHEMA!r}")
    return d


def points(d: dict, axle: str, side: str = "L", which=None) -> dict[str, np.ndarray]:
    """{name: xyz} of one axle's corner (side R mirrors y)."""
    s = 1.0 if side == "L" else -1.0
    return {k: np.array([v[0], s * v[1], v[2]], float) for k, v in d[axle]["points"].items()
            if which is None or k in which}


def frame_points(d: dict) -> dict[str, np.ndarray]:
    """The points the frame carries, both axles and sides: <axle>_<point>_<side>."""
    return {f"{axle}_{k}_{side}": v for axle in ("front", "rear") for side in "LR"
            for k, v in points(d, axle, side, d[axle].get("chassis_points", DEFAULT_CHASSIS_POINTS)).items()}


def geometry(d: dict) -> dict:
    """Wheelbase, tracks and loaded radius the suspension was designed for (mm)."""
    return {"wheelbase": float(d["wheelbase"]), "track_front": 2 * float(d["front"]["half_track"]),
            "track_rear": 2 * float(d["rear"]["half_track"]), "tire_radius": float(d["front"]["loaded_radius"])}
