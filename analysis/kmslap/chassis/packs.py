"""Where the accumulator goes (tq #504): the three placements refitted with both packs.

  rear       behind the main hoop over the rear axle (rev 1): the rear box is sized around
             the pack (longer, wider than the pickups need), its tubes size B (F.11.2);
  seatback   behind the seat, between the driver's back and the main hoop, inside the side
             impact structure (rev 2's choice): the rear box carries only the suspension,
             the inverters and the low voltage;
  side       split in two beside the driver, between the hips and the side impact
             structure.

For each placement and pack (COSMX 140s1p pouch, Molicel P50B 142s3p) the
`kmslap accumulator layout` options (Modules 6 / 8 / 10 / fewest, 1-4 rows, 1-2 layers,
turned or not) are tried against the placement's envelope and the one with the lowest CG
that fits is built into the whole car (packaging.design) for its mass, CG, front weight,
yaw inertia, frame mass, torsional stiffness and rules result. The side placement is
not built: no Module is narrow enough for the side pocket (reported with what widening
the cockpit would take).
"""
from __future__ import annotations

from dataclasses import dataclass

import numpy as np

from kmslap.chassis import frame as fr
from kmslap.chassis import hardpoints as hp
from kmslap.chassis import packaging as pk
from kmslap.chassis import rules, stiffness

PACKS = {"cosmx": ("cosmx", 140, 1), "p50b": ("p50b", 142, 3)}
MODULES = (None, 6, 8, 10)
HIP_HW = 190.0              # half hip breadth (rules.hips_in_major ESTIMATE) + 10 mm seat side


@dataclass
class Option:
    place: str
    cell: str
    layout: tuple | None        # (cell, s, p, modules, rows, layers)
    rotated: bool
    envelope: tuple             # as placed, mm
    pack_mass: float
    pack_kwh: float
    numbers: dict
    note: str = ""


def _candidates(cell: str):
    from kmslap.accumulator import cells, layout
    name, s, p = PACKS[cell]
    seen = set()
    for mods in MODULES:
        for rows in (1, 2, 3, 4):
            for layers in (1, 2):
                try:
                    lay = layout.generate(cells.load(name), s, p, mods, rows, layers)
                except Exception:
                    continue
                key = tuple(round(v * 1e3) for v in lay.envelope)
                if key in seen:
                    continue
                seen.add(key)
                for rot in (False, True):
                    L, W, H = (v * 1e3 for v in lay.envelope)
                    yield (name, s, p, mods, rows, layers), rot, ((W, L, H) if rot else (L, W, H)), lay


def _seatback_fits(p: fr.Params, env) -> bool:
    """Behind the seat: the pack's front top edge clears the driver's torso (capsule + seat
    shell + firewall) and it fits between the side impact tubes with the F.11.4.2 25 mm."""
    L, W, H = env
    lay = fr.layout(p.with_(pack_size=env))
    if W / 2 + p.pack_clearance + p.tubes["B"].r > min(p.sis_hw_main, p.mh_bottom_hw) + 0.5:
        return False
    if lay.pack_z[1] > lay.z_sis - p.tubes["B"].r - 30:                  # under the lid, under the SIS
        return False
    t = lay.template
    if lay.pack_x[1] > t.hip[0] - 100.0 - fr.SEAT_SHELL:                # behind the buttocks
        return False
    hip, sh = np.array(t.hip), np.array(t.shoulder)
    need = fr.TORSO_R + fr.SEAT_SHELL + 10.0
    for z in (lay.pack_z[0], lay.pack_z[1]):
        q = np.array([lay.pack_x[1], z])
        u = np.clip(np.dot(q - hip, sh - hip) / np.dot(sh - hip, sh - hip), 0, 1)
        if np.linalg.norm(q - (hip + u * (sh - hip))) < need:
            return False
    return True


def _rear_fits(p: fr.Params, env) -> bool:
    """Behind the main hoop: under the rear box's top rail (25 mm), the rockers and dampers
    above it; the rear box widens and lengthens around it as needed."""
    lay = fr.layout(p.with_(pack_size=env, pack_place="rear"))
    return lay.pack_z[1] <= lay.z_sis - p.tubes["B"].r - 25 and env[1] <= 2 * 300.0


def _built(place: str, layout_: tuple, rot: bool, hpd: dict) -> dict:
    p = pk.aligned_params(hpd, pack_place=place)
    d = pk.design(p=p, hardpoints=hpd, pack=layout_, rotated=rot)
    mp = pk.mass_properties(d)
    res = rules.check(d)
    return {"car_mass": mp["mass"], "cg_z": mp["cg"][2], "front": mp["front_weight"], "izz": mp["inertia"][2],
            "frame_mass": d.frame.mass, "stiffness": stiffness.torsion(d.frame)["stiffness_nm_per_deg"],
            "fails": [r.rule for r in res if r.status == rules.FAIL],
            "reviews": [r.rule for r in res if r.status == rules.REVIEW], "clashes": len(pk.clashes(d)),
            "frame_length": d.lay.x_fb - d.lay.x_rb + 2 * p.tubes["B"].r}


def options(hardpoints=None) -> list[Option]:
    hpd = hardpoints if isinstance(hardpoints, dict) else hp.load(hardpoints)
    out = []
    for place, fits in (("seatback", _seatback_fits), ("rear", _rear_fits)):
        p = pk.aligned_params(hpd, pack_place=place)
        for cell in PACKS:
            best = None
            for lay_args, rot, env, lay in _candidates(cell):
                if not fits(p, env):
                    continue
                cg_z = (lay.cg[2] * 1e3)
                key = (round(cg_z / 5), env[0])            # lowest CG (5 mm bins), then shortest
                if best is None or key < best[0]:
                    best = (key, lay_args, rot, env, lay)
            if best is None:
                note = "no layout fits the envelope"
                if place == "seatback":         # how much longer the cockpit would have to be
                    for extra in range(10, 310, 10):
                        q = p.with_(hip_to_main_hoop=p.hip_to_main_hoop + extra)
                        if any(fits(q, env) for _, _, env, _ in _candidates(cell)):
                            note += f" (fits with the main hoop {extra} mm further behind the hip)"
                            break
                out.append(Option(place, cell, None, False, (0, 0, 0), 0, 0, {}, note))
                continue
            _, lay_args, rot, env, lay = best
            note = "" if place == "seatback" else ("indicative: the rev-2 rear box stretched and widened around the "
                                                   "pack, not detailed for it (rev 1 is the worked rear design)")
            out.append(Option(place, cell, lay_args, rot, env, lay.mass, lay.electrical["energy_kwh"],
                              _built(place, lay_args, rot, hpd), note))
    out += [_side(hpd, cell) for cell in PACKS]
    return out


def _side(hpd: dict, cell: str) -> Option:
    """Two half packs beside the driver: the pocket between the hips (+-190 mm + seat side)
    and the side impact tubes (less F.11.4.2's 25 mm) is checked against the narrowest
    Module row of each cell; not built."""
    p = pk.aligned_params(hpd)
    pocket = p.sis_hw_main - p.tubes["B"].r - p.pack_clearance - (HIP_HW + 10.0)
    narrow = min(env[1] for _, rot, env, _ in _candidates(cell) if not rot)
    need = HIP_HW + 10.0 + narrow + p.pack_clearance + p.tubes["B"].r
    return Option("side", cell, None, False, (0, narrow, 0), 0, 0, {},
                  f"pocket {pocket:.0f} mm wide, narrowest Module row {narrow:.0f} mm: the side impact tubes would "
                  f"move out to +-{need:.0f} mm (now +-{p.sis_hw_main:.0f}), the pack sits in the side-impact crush "
                  "zone, T.1.6 heat gap and T.1.2 template beside the hips to show")


def table(opts: list[Option]) -> str:
    rows = ["| placement | pack | layout (modules, rows x layers) | envelope x*y*z mm | pack kg | kWh | car kg | CG z mm "
            "| front % | Izz kg m^2 | frame kg | N m/deg | frame length | rules |",
            "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for o in opts:
        if not o.numbers:
            rows.append(f"| {o.place} | {o.cell} | - | - | - | - | - | - | - | - | - | - | - | {o.note} |")
            continue
        n = o.numbers
        a = o.layout
        lay = f"{a[3] or 'fewest'}, {a[4]} x {a[5]}{', turned' if o.rotated else ''}"
        res = ("pass" if not n["fails"] else "FAIL " + " ".join(n["fails"])) + \
            (f"; review {' '.join(n['reviews'])}" if n["reviews"] else "") + \
            (f"; {n['clashes']} clashes" if n["clashes"] else "") + (f"; {o.note}" if o.note else "")
        rows.append(f"| {o.place} | {o.cell} {a[1]}s{a[2]}p | {lay} | {o.envelope[0]:.0f} x {o.envelope[1]:.0f} x "
                    f"{o.envelope[2]:.0f} | {o.pack_mass:.1f} | {o.pack_kwh:.2f} | {n['car_mass']:.1f} | {n['cg_z']:.0f} | "
                    f"{100 * n['front']:.1f} | {n['izz']:.0f} | {n['frame_mass']:.1f} | {n['stiffness']:.0f} | "
                    f"{n['frame_length']:.0f} | {res} |")
    return "\n".join(rows)


