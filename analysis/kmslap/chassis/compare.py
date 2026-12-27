"""The chassis's bottom-up car against kmslap's next-gen car (kmslap/car/nextgen.py, read
only): totals, mass by group, CG height, front weight, yaw inertia, wheelbase and tracks,
and what nextgen.py would change to carry the chassis's numbers (tq #504)."""
from __future__ import annotations

from kmslap.chassis import packaging as pk

GROUPS = ("frame", "driver", "accumulator", "corners + suspension", "aero", "TS / LV / cooling", "body, controls, kit",
          "driverless kit")


def _chassis_group(name: str) -> str:
    if name == "frame":
        return "frame"
    if name.startswith("driver"):
        return "driver"
    if name == "accumulator":
        return "accumulator"
    if name.startswith("wheel_") or name == "suspension_links":
        return "corners + suspension"
    if name == "aero":
        return "aero"
    if name.startswith(("inverter", "hv_junction", "vehicle_computer", "lv_battery", "radiator", "pump", "wiring",
                        "front_node")):
        return "TS / LV / cooling"
    if name in ("zed_x_camera", "os1_lidar"):
        return "driverless kit"
    return "body, controls, kit"


def _nextgen_group(name: str) -> str:
    n = name.lower()
    if n.startswith("frame"):
        return "frame"
    if n == "driver":
        return "driver"
    if n.startswith("accumulator"):
        return "accumulator"
    if any(k in n for k in ("tire", "wheel,", "upright", "brake caliper", "hub motor", "gearbox", "cooling jacket",
                            "hv cabling", "suspension")):
        return "corners + suspension"
    if any(k in n for k in ("wing", "undertray")):
        return "aero"
    if any(k in n for k in ("inverter", "radiator", "lv:")):
        return "TS / LV / cooling"
    if any(k in n for k in ("lidar", "camera", "compute", "ins /", "steering actuator", "ebs", "res module")):
        return "driverless kit"
    return "body, controls, kit"


def comparison(d: pk.Design | None = None, motor: str = "dti") -> dict:
    from kmslap.car import nextgen as ng
    d = d or pk.design(motor=motor)
    mp = pk.mass_properties(d)
    b = ng.budget(motor)
    ch = {g: 0.0 for g in GROUPS}
    for name, m, _ in pk.mass_items(d):
        ch[_chassis_group(name)] += m
    nx = {g: 0.0 for g in GROUPS}
    for part in b["parts"]:
        nx[_nextgen_group(part.name)] += part.mass
    p = d.params
    return {
        "chassis": {"mass": mp["mass"], "driver": d.body.mass, "cg_height": mp["cg"][2] / 1e3,
                    "front_weight": mp["front_weight"], "yaw_inertia": mp["inertia"][2],
                    "cg_x": -mp["cg"][0] / 1e3, "wheelbase": p.wheelbase / 1e3, "track_front": p.track_front / 1e3,
                    "track_rear": p.track_rear / 1e3, "groups": ch},
        "nextgen": {"mass": b["mass"], "driver": ng.DRIVER, "cg_height": b["cg_height"],
                    "front_weight": b["front_weight"], "yaw_inertia": b["yaw_inertia"], "cg_x": b["cg_x"],
                    "wheelbase": ng.WHEELBASE, "track_front": ng.TRACK_FRONT, "track_rear": ng.TRACK_REAR, "groups": nx},
    }


def report(c: dict | None = None) -> str:
    c = c or comparison()
    a, b = c["chassis"], c["nextgen"]
    rows = ["| | chassis bottom-up (rev 2) | kmslap ng_4wd_dti (car/nextgen.py) | change |", "|---|---|---|---|"]
    for k, lab, f in (("mass", "mass with driver, kg", "{:.1f}"), ("driver", "driver, kg", "{:.0f}"),
                      ("cg_height", "CG height, m", "{:.3f}"), ("front_weight", "front weight", "{:.3f}"),
                      ("cg_x", "CG behind the front axle, m", "{:.3f}"), ("yaw_inertia", "yaw inertia, kg m^2", "{:.0f}"),
                      ("wheelbase", "wheelbase, m", "{:.3f}"), ("track_front", "track front, m", "{:.3f}"),
                      ("track_rear", "track rear, m", "{:.3f}")):
        rows.append(f"| {lab} | {f.format(a[k])} | {f.format(b[k])} | {f.replace('{:', '{:+').format(a[k] - b[k])} |")
    for g in GROUPS:
        rows.append(f"| {g}, kg | {a['groups'][g]:.1f} | {b['groups'][g]:.1f} | {a['groups'][g] - b['groups'][g]:+.1f} |")
    return "\n".join(rows)


def nextgen_changes(c: dict | None = None) -> str:
    """What car/nextgen.py would change to carry the rev-2 chassis (described, not applied)."""
    c = c or comparison()
    a = c["chassis"]
    return "\n".join([
        f"- WHEELBASE 1.550 -> {a['wheelbase']:.3f}, TRACK_REAR 1.170 -> {a['track_rear']:.3f} "
        f"(TRACK_FRONT {a['track_front']:.3f}).",
        f"- PARTS: frame 28.0 kg -> {a['groups']['frame']:.1f} kg (steel, rules-sized tubes; see the chassis README), "
        "at x ~0.62 m, z ~0.32 m.",
        f"- the accumulator: 144s1p COSMX (pack_mass(), ~57 kg at x 1.10 m) -> Molicel P50B 142s3p "
        f"({a['groups']['accumulator']:.1f} kg with mounts, 7.67 kWh) behind the seat at x ~1.04 m, z ~0.19 m.",
        "- inverters, LV and the vehicle computer move into the rear box (x ~1.32-1.52 m, z ~0.15-0.28 m); the "
        "radiators into the side pods beside the main hoop (x ~1.14 m).",
        f"- the totals then come out near the chassis's: {a['mass']:.1f} kg with a {a['driver']:.0f} kg driver, "
        f"CG {a['cg_height']:.3f} m, front {a['front_weight']:.3f}, Izz {a['yaw_inertia']:.0f} kg m^2 "
        "(the chassis carries no EBS, steering actuator, INS or RES: add ~8.5 kg of driverless kit as nextgen.py "
        "does).",
    ])
