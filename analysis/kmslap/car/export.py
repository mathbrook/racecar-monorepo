"""Vehicle parameters and reference vectors for the car's C++ (ksu_daq), which ports
models from here and checks itself against them:

    kmslap export-params                       # every drivetrain variant
    kmslap export-params rwd_emrax --out DIR

writes, per variant (the names are protocols/can's spec/cars.toml's):

  vehicle_params/<vehicle>.toml   every Car field ([car.*]) and the pack's ([pack.*], as
                                  models/twotrack.py runs it): value (SI), unit, source, note
  vectors/wheel_loads_<vehicle>.csv
                                  torque_control.wheel_loads over a grid (standstill to
                                  40 m/s, braking to launch, both ways round, the
                                  FZ_MIN clamp) and seeded random points
  vectors/pack_solve_<vehicle>.csv
                                  Pack.solve_at: bus voltage and current for a power at a
                                  SOC and temperature, into each current and voltage limit
  vectors/pack_step_<vehicle>.csv Pack.step: SOC, temperature and the charge peak's time
                                  after dt at a current

ksu_daq commits the output; neither repo builds the other. Floats are written with
repr, so they read back to the same double.
"""
import csv
import dataclasses
import json
import subprocess
from pathlib import Path

import numpy as np

from kmslap import dirs
from kmslap.car.drivetrain import NEXTGEN, VARIANTS, base_car, variant
from kmslap.car.params import SOURCES, Car, provenance

SCHEMA = 1
# what a drivetrain variant changes from the current car besides its VARIANTS entry
DERIVED = ("mass", "front_weight", "cg_height")
VX = (0.0, 1.0, 5.0, 10.0, 15.0, 20.0, 25.0, 30.0, 35.0, 40.0)                  # m/s
AX = (-20.0, -15.0, -10.0, -5.0, -2.0, 0.0, 2.0, 5.0, 10.0, 15.0)              # m/s^2
AY = (-30.0, -25.0, -20.0, -15.0, -10.0, -5.0, -1.0, 0.0, 1.0, 5.0, 10.0, 15.0, 20.0, 25.0, 30.0)
N_RANDOM = 200


def _rev() -> str:
    """This checkout's commit, -dirty with uncommitted changes to tracked files."""
    def git(*a):
        return subprocess.run(["git", "-C", str(dirs.REPO), *a], capture_output=True, text=True).stdout.strip()
    rev = git("rev-parse", "--short", "HEAD") or "unknown"
    return rev + ("-dirty" if git("status", "--porcelain", "--untracked-files=no") else "")


def _toml(v) -> str:
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, float):
        return repr(v)                      # shortest round-trip form; inf / nan are TOML too
    if isinstance(v, int):
        return str(v)
    if isinstance(v, str):
        return json.dumps(v)                # a TOML basic string
    if isinstance(v, (list, tuple)):
        return "[" + ", ".join(_toml(x) for x in v) + "]"
    raise TypeError(f"no TOML for {v!r}")


def params_toml(name: str, car: Car | None = None, pack=None) -> str:
    """The variant's parameters file."""
    car = car or variant(name)
    pack = pack or default_pack()
    base = base_car(name)
    ng = name in NEXTGEN
    lines = [f"schema = {SCHEMA}", f"vehicle = {_toml(name)}",
             f"generated_by = {_toml(f'kmslap export-params, python-data-analysis {_rev()}')}", "",
             "# what each field's source means", "[sources]"]
    lines += [f"{k} = {_toml(v)}" for k, v in SOURCES.items()]
    for f in dataclasses.fields(Car):
        value = getattr(car, f.name)
        if value is None:
            raise ValueError(f"{f.name} is None: export a car with every field set")
        meta = provenance(f.name, type(base))
        if ng and f.name in DERIVED + ("yaw_inertia",) and value != getattr(base, f.name):
            meta["note"] += f" (with {car.hub_motor} hubs: car/nextgen.py budget({car.hub_motor!r}))"
        elif f.name in DERIVED and value != getattr(base, f.name):
            meta["source"] = "estimate"
            meta["note"] = (f"the {name} variant's, from the current car's and its parts' masses "
                            f"(car/drivetrain.py mass_breakdown; part masses ESTIMATE). Current car: "
                            f"{getattr(base, f.name)!r}, {provenance(f.name)['note']}")
        lines += ["", f"[car.{f.name}]", f"value = {_toml(value)}", f"unit = {_toml(meta['unit'])}",
                  f"source = {_toml(meta['source'])}", f"note = {_toml(meta['note'])}"]
    for field, value, unit, source, note in _pack(pack):
        assert source in SOURCES, field
        lines += ["", f"[pack.{field}]", f"value = {_toml(value)}", f"unit = {_toml(unit)}",
                  f"source = {_toml(source)}", f"note = {_toml(note)}"]
    return "\n".join(lines) + "\n"


def default_pack():
    """The pack the sim drives every variant with (drive()'s default)."""
    from kmslap.car.powertrain import PACKS, Pack
    return Pack(PACKS["cosmx600v"])


def _pack(pack) -> list[tuple]:
    """(field, value, unit, source, note) of the pack, as models/twotrack.py runs it
    (Pack.solve_at / Pack.step)."""
    sheet = pack.datasheet
    cells = pack.series * pack.parallel
    cell_mass = sheet["mass_kg"]
    ds = f"datasheets/cosmx_95b0d0hd.toml ({sheet['model']} 13 Ah pouch)"
    curve = ("the cell's OCV against SOC, linear between points (Pack.ocv). NOT measured: "
             "kmslap/car/battery_soc_curves/COSMXahCurve.csv is the LG HE2 curve adjusted by hand, "
             "fitted with an 8th-order polynomial and sampled here; below SOC ~0.05 it's under "
             "v_cell_min, so the pack gives nothing there")
    return [
        ("name", pack.name, "", "config", "the pack every variant drives with (drive()'s default)"),
        ("series", pack.series, "1", "config", "cells in series"),
        ("parallel", pack.parallel, "1", "config", "cells in parallel"),
        ("capacity_ah", pack.capacity_ah, "A h", "datasheet", f"the pack's: cell 13 Ah x parallel; {ds}"),
        ("soc_breakpoints", [float(x) for x in pack.ocv_soc], "1", "estimate", "breakpoints of ocv_v"),
        ("ocv_v", [float(x) for x in pack.ocv_cell], "V", "estimate", curve),
        ("cell_resistance", pack.resistance * pack.parallel / pack.series, "ohm", "datasheet",
         f"at 25 C. DCIR <= 1.5 mOhm (90% SOC, 25 C, 30C 10 s): an upper bound (ACIR <= 2, DCIR at 0.5C "
         f"<= 5 mOhm); {ds}. Pack R = cell R x series / parallel"),
        ("resistance_temp_coeff", pack.resistance_temp_coeff, "1/K", "estimate",
         "R(T) = R25 exp(-coeff (T - 25 C))"),
        ("v_cell_min", pack.v_cell_min, "V", "datasheet",
         f"loaded cell voltage the BMS holds: discharge current limited to keep it; {ds}"),
        ("v_cell_max", pack.v_cell_max, "V", "datasheet",
         f"loaded cell voltage the BMS holds: charge current limited to keep it; {ds}"),
        ("discharge_continuous_a", sheet["discharge"]["continuous_a"], "A", "datasheet",
         f"per cell (pack: x parallel); the model's discharge limit; {ds}"),
        ("discharge_peak_a", sheet["discharge"]["peak_a"], "A", "datasheet",
         f"per cell, for discharge_peak_s at 50% SOC, 25 C; NOT used by the model; {ds}"),
        ("discharge_peak_s", sheet["discharge"]["peak_s"], "s", "datasheet", ds),
        ("charge_continuous_a", sheet["charge"]["continuous_a"], "A", "datasheet",
         f"per cell (pack: x parallel); the charge limit once the peak's time is used; {ds}"),
        ("charge_peak_a", sheet["charge"]["peak_a"], "A", "datasheet",
         f"per cell, for charge_peak_s at 50% SOC, 25 C; the model's charge limit while the peak "
         f"lasts; {ds}"),
        ("charge_peak_s", sheet["charge"]["peak_s"], "s", "datasheet", ds),
        ("charge_peak_recovery", pack.CHARGE_PEAK_RECOVERY, "1", "estimate",
         "the charge peak's time comes back at this share of the rate it's used"),
        ("cell_mass", cell_mass, "kg", "datasheet", ds),
        ("cell_heat_capacity", pack.thermal_mass / (cell_mass * cells), "J/(kg K)", "estimate",
         "typical Li-ion pouch"),
        ("thermal_mass", pack.thermal_mass, "J/K", "estimate", "cell_mass x cells x cell_heat_capacity"),
        ("h_a", pack.h_a, "W/K", "estimate",
         "pack to ambient, no active cooling. (validation/pack_thermal.py fits the KS6e pack, a "
         "different pack with fans or not; not used here)"),
        ("ambient_c", pack.ambient_c, "degC", "config", "ambient temperature"),
        *[(f"temp_max_{k}_c", float(v), "degC", "datasheet", ds) for k, v in sheet["temperature_max_c"].items()],
    ]


def pack_solve_vectors(pack) -> list[tuple]:
    """(soc, temp_c, power_w, charge_peak, bus_v, current_a) over a grid that reaches the
    discharge current limit, the voltage floor (low SOC) and ceiling (regen near full),
    and both charge limits."""
    socs = (0.0, 0.02, 0.05, 0.1, 0.2, 0.35, 0.5, 0.65, 0.8, 0.9, 0.95, 0.98, 1.0)
    temps = (-10.0, 0.0, 10.0, 25.0, 40.0, 55.0, 60.0)
    powers = (-150e3, -100e3, -60e3, -30e3, -15e3, -5e3, -1e3, 0.0, 1e3, 5e3, 15e3, 30e3, 50e3, 80e3,
              100e3, 150e3)
    return [(s, t, p, float(cp), *pack.solve_at(s, t, p, cp))
            for s in socs for t in temps for p in powers for cp in (True, False)]


def pack_step_vectors(pack, coulombic_eff: float) -> list[tuple]:
    """(soc, temp_c, current_a, dt, charge_peak_used, soc_next, temp_next,
    charge_peak_used_next)."""
    rows = []
    for s in (0.1, 0.5, 0.9, 1.0):
        for t in (0.0, 25.0, 45.0):
            for i in (-300.0, -234.0, -100.0, -65.5, -65.0, -10.0, 0.0, 10.0, 100.0, 149.5):
                for dt in (2e-4, 1e-3, 0.01, 0.1):
                    for used in (0.0, 1.0, 2.05):
                        rows.append((s, t, i, dt, used, *pack.step(s, t, i, dt, coulombic_eff, used)))
    return rows


def _csv(path: Path, header, rows):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as fh:
        w = csv.writer(fh, lineterminator="\n")
        w.writerow(header)
        w.writerows([repr(float(x)) for x in row] for row in rows)


def wheel_load_vectors(car: Car, seed: int = 0) -> np.ndarray:
    """[vx, ax, ay, fz_fl, fz_fr, fz_rl, fz_rr] rows: the grid, then random points."""
    from kmslap.vcu.torque_control import wheel_loads
    vx, ax, ay = (a.ravel() for a in np.meshgrid(VX, AX, AY, indexing="ij"))
    rng = np.random.default_rng(seed)
    vx = np.concatenate([vx, rng.uniform(0, 40, N_RANDOM)])
    ax = np.concatenate([ax, rng.uniform(-20, 15, N_RANDOM)])
    ay = np.concatenate([ay, rng.uniform(-30, 30, N_RANDOM)])
    return np.column_stack([vx, ax, ay, wheel_loads(car, vx, ax, ay).T])


def write(names, out: Path) -> list[Path]:
    paths = []
    for name in names:
        car, pack = variant(name), default_pack()
        p = out / "vehicle_params" / f"{name}.toml"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(params_toml(name, car, pack))
        vec = out / "vectors"
        _csv(vec / f"wheel_loads_{name}.csv", ["vx", "ax", "ay", "fz_fl", "fz_fr", "fz_rl", "fz_rr"],
             wheel_load_vectors(car))
        _csv(vec / f"pack_solve_{name}.csv", ["soc", "temp_c", "power_w", "charge_peak", "bus_v", "current_a"],
             pack_solve_vectors(pack))
        _csv(vec / f"pack_step_{name}.csv", ["soc", "temp_c", "current_a", "dt", "charge_peak_used", "soc_next",
                                             "temp_next", "charge_peak_used_next"],
             pack_step_vectors(pack, car.regen_coulombic_eff))
        paths += [p, *(vec / f"{k}_{name}.csv" for k in ("wheel_loads", "pack_solve", "pack_step"))]
        print(f"  {name}: {p.relative_to(out)}, vectors/{{wheel_loads,pack_solve,pack_step}}_{name}.csv")
    return paths


def run(names=None, out: str | None = None):
    return write(names or list(VARIANTS), Path(out) if out else dirs.out("export-params"))
