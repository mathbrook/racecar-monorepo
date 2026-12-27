"""The double-track car model (models/twotrack.py) as plain C for the car computer's
plant node (ksu_daq), with what it needs to run it the way kmslap does, and the tracks:

    kmslap export-plant                        # every drivetrain variant, every track
    kmslap export-plant rwd_emrax --out DIR

writes:

  plant/car_step_<hub>.c, .h      CasADi-generated C of the step (state, inputs, params) ->
                                  (next state, outputs); one per hub motor kind (its
                                  tables are compiled in): dti serves rwd_emrax,
                                  awd_emrax_dti and 4wd_dti, amk the AMK variants
  plant/<vehicle>.json            the vector layouts (names, units, meaning), the param
                                  vector and initial state, dt, which C file
  vectors/plant_<vehicle>.csv     a scripted 3 s drive through that C file, compiled
                                  here: inputs held for 10 steps (2 ms) at a time, the
                                  state at the start of each hold and the first step's
                                  outputs
  tracks/<track>.json             centerline, edge widths and cones (side, start chute)

The vectors come from the exported C itself (compiled with -O2 -ffp-contract=off), and
a test checks that C steps exactly as drive()'s plant does.
"""
import ctypes
import json
import math
import subprocess
import tempfile
from pathlib import Path

import casadi as ca
import numpy as np

from kmslap import dirs
from kmslap.car.drivetrain import VARIANTS, base_car, variant
from kmslap.car.params import provenance

CFLAGS = ["-O2", "-ffp-contract=off", "-fPIC", "-shared"]
BEST_LATERAL = {"ac18": "lqr", "michigan2026": "pid"}
DV_STEER_PREVIEW = 0.1      # s: the DV plans' steer looks this far ahead (the stack's steering lag)
# The DV plans' limits, by profile (#499). conservative, the default: a fraction `grip` of the tyres'
# lateral peak, the follower's 6 m/s^2 at most (or the power cap), braking at 0.6 of the follower's
# 16 m/s^2. fast: what a hub car can do, from kmslap's grip envelope (gg_envelope, the steady-state
# double-track car), with the margin an autonomous car wants: 0.8 of the lateral peak, 0.8 of the
# envelope's straight-line acceleration at each speed (traction, then power), braking at 0.7 of the
# follower's, and the two shared on a friction ellipse (speed_profile's combined: without it the
# plain 0.8 lateral with 10 m/s^2 into and out of corners slid the car 13 deg on the VCU's load
# split alone and put down 12 cones on dv_autocross_1). On ng_4wd_dti that is about 12.7 m/s^2 lateral, 10.2 m/s^2 accelerating to 16 m/s
# (12.8 in the envelope, power-limited above) and 11.2 braking, against 11.1, 6 and 9.6. Its
# plans are <event>_<drivetrain>_fast (big-sim --plans fast). `mapped`: the stack's own planner's
# limits on an unmapped track (ksu_autonomy PlannerConfig: top speed, lateral, accelerating,
# braking), kept further inside the envelope, as its line is laid from a map still being built;
# none keeps the planner's own (12 m/s, 5.5, 4.5, 6)
DV_PROFILES = {
    "conservative": {"grip": 0.7, "accel_margin": None, "brake": 0.6, "combined": False, "suffix": "", "mapped": None},
    "fast": {"grip": 0.8, "accel_margin": 0.8, "brake": 0.7, "combined": True, "suffix": "_fast",
             "mapped": {"speed_max": 15.0, "lateral_accel": 8.0, "accel": 7.0, "brake": 8.0}},
}
HOLD = 10                   # steps each scripted input is held (2 ms at the sim's dt)
SECONDS = 3.0

# (unit, meaning) of every vector entry; Car params take theirs from Car's provenance
STATE_DOC = {
    "X": ("m", "position, world frame (track frame: x east, y north)"),
    "Y": ("m", "position, world frame"),
    "psi": ("rad", "heading, counter-clockwise from +X"),
    "vx": ("m/s", "velocity along the body x axis (forward)"),
    "vy": ("m/s", "velocity along the body y axis (left)"),
    "r": ("rad/s", "yaw rate, + counter-clockwise"),
    **{f"omega_{w}": ("rad/s", f"wheel speed, {w}") for w in ("fl", "fr", "rl", "rr")},
    **{f"kappa_{w}": ("1", f"longitudinal slip (relaxation-length state), {w}") for w in ("fl", "fr", "rl", "rr")},
    **{f"alpha_{w}": ("rad", f"slip angle (relaxation-length state), {w}") for w in ("fl", "fr", "rl", "rr")},
    "ax_filt": ("m/s^2", "ax lagged by pitch_tau: drives longitudinal load transfer"),
    "ay_filt": ("m/s^2", "ay lagged by roll_tau: drives lateral load transfer"),
    "t_lagged": ("N m", "the EMRAX's torque after the inverter lag (torque_tau), before limits"),
    "bus_v": ("V", "DC bus voltage, from the step before (the motor map reads it)"),
    "soc": ("1", "pack state of charge"),
    "pack_temp": ("degC", "pack temperature (lumped)"),
    **{f"hub_t_{w}": ("N m", f"hub motor torque after the inverter lag, {w}") for w in ("fl", "fr", "rl", "rr")},
    "charge_peak_used": ("s", "seconds of the cells' charge peak used (Pack.step)"),
}
INPUT_DOC = {
    "torque_cmd": ("N m", "the EMRAX inverter's torque command at the motor shaft, BEFORE its lag "
                          "(the model lags it by torque_tau, then applies the motor map, 80 kW and the "
                          "pack). Negative generates when regen_enabled. The VCU's command goes here"),
    "steer": ("rad", "road wheel angle, + left (the driver's: steering wheel angle / steer_ratio)"),
    "brake_torque": ("N m", "hydraulic brake torque summed over the wheels (the driver's: pedal x "
                            "max_brake_torque), split front/rear by brake_bias_front"),
    "drs": ("1", "wing position 0 closed .. 1 open (aero blends between closed and drs_*_open)"),
    **{f"hub_cmd_{w}": ("N m", f"hub motor torque command at the motor, before its lag, {w}; "
                               "ignored where the variant has no hub motor") for w in ("fl", "fr", "rl", "rr")},
}
OUTPUT_DOC = {
    "ax": ("m/s^2", "body x acceleration, what an IMU at the CG reads (no gravity)"),
    "ay": ("m/s^2", "body y acceleration, + left, IMU at the CG"),
    **{f"fx_{w}": ("N", f"tire longitudinal force, wheel frame, {w}") for w in ("fl", "fr", "rl", "rr")},
    **{f"fy_{w}": ("N", f"tire lateral force, wheel frame, {w}") for w in ("fl", "fr", "rl", "rr")},
    **{f"fz_{w}": ("N", f"tire normal load, {w}") for w in ("fl", "fr", "rl", "rr")},
    "motor_torque": ("N m", "the EMRAX's delivered torque (after map, 80 kW, pack limits, regen)"),
    "bus_i": ("A", "DC bus current, + out of the pack: what the BMS sim takes"),
    "motor_rpm": ("rpm", "EMRAX speed (diff carrier x final_drive)"),
    "drag": ("N", "aero drag"),
    "diff_torque": ("N m", "LSD locking torque across the rear wheels"),
    "pack_heat": ("W", "I^2 R in the pack"),
    "pack_v_oc": ("V", "pack open-circuit voltage used this step"),
    "pack_resistance": ("ohm", "pack resistance used this step"),
    **{f"hub_torque_{w}": ("N m", f"hub motor delivered torque, {w}") for w in ("fl", "fr", "rl", "rr")},
    "hub_power": ("W", "hub motors' electrical power"),
    "drive_power": ("W", "all motors' electrical drive power"),
}
PARAM_DOC = {
    "relaxation_length": ("m", "tire longitudinal relaxation length"),
    "relaxation_length_lat": ("m", "tire lateral relaxation length"),
    "tire_scale": ("1", "grip scale on the Pacejka table (default_tire: 0.6, ESTIMATE)"),
    "rotor_inertia": ("kg m^2", "EMRAX rotor"),
    "pack_series": ("1", "cells in series"), "pack_capacity_ah": ("A h", "pack capacity"),
    "pack_resistance_25c": ("ohm", "pack resistance at 25 C"),
    "pack_max_current": ("A", "continuous discharge limit"), "pack_thermal_mass": ("J/K", ""),
    "pack_h_a": ("W/K", ""), "pack_ambient_c": ("degC", ""), "pack_resistance_temp_coeff": ("1/K", ""),
    "pack_v_cell_min": ("V", ""), "pack_v_cell_max": ("V", ""),
    "pack_max_charge_current": ("A", "continuous charge limit"),
    "pack_peak_charge_current": ("A", "charge peak"), "pack_peak_charge_s": ("s", ""),
    "regen_enabled": ("1", "1: a negative torque_cmd generates; 0: motoring only"),
    "regen_max_torque": ("N m", "the inverter's regen torque limit"),
    "pack_ext": ("1", "1: use pack_ext_v_oc / pack_ext_r (an external pack, e.g. the BMS sim) "
                      "instead of the model's own OCV(SOC) and R(T); set soc / pack_temp states from it too"),
    "pack_ext_v_oc": ("V", "external pack open-circuit voltage (pack_ext = 1)"),
    "pack_ext_r": ("ohm", "external pack resistance (pack_ext = 1)"),
    "central_drive": ("1", "1: the EMRAX drives the rear axle through chain + LSD"),
    **{f"hub_{w}": ("1", f"1: a hub motor at {w}") for w in ("fl", "fr", "rl", "rr")},
    "hub_ratio": ("1", "hub gearbox reduction"), "hub_gear_eff": ("1", ""),
    "hub_rotor_inertia": ("kg m^2", "hub motor rotor"),
    "dt": ("s", "the step's time step (the sim's: 2e-4, no substeps)"),
}


def _parts(name: str):
    from kmslap.car.export import default_pack
    from kmslap.car.powertrain import MotorMap
    from kmslap.car.tire import default_tire
    from kmslap.driving.policies import RegenPolicy
    from kmslap.models import twotrack
    car, pack = variant(name), default_pack()
    motor, tire = MotorMap("228HV"), default_tire()
    params = twotrack.params(car, motor, pack, tire, regen=RegenPolicy())
    return car, motor, tire, pack, params, twotrack.initial_state(car, pack)


def generate_c(hub_kind: str, out: Path) -> Path:
    """plant/car_step_<hub_kind>.c and .h: twotrack.step_function (the drive() plant's) as
    C, the function named car_step_<hub_kind>."""
    from kmslap.car.export import default_pack
    from kmslap.car.powertrain import MotorMap
    from kmslap.car.tire import default_tire
    from kmslap.models import twotrack
    f = twotrack.step_function(MotorMap("228HV"), default_tire(), default_pack(), hub_kind)
    name = f"car_step_{hub_kind}"
    args = f.sx_in()
    g = ca.Function(name, args, f(*args), f.name_in(), f.name_out())
    out.mkdir(parents=True, exist_ok=True)
    cg = ca.CodeGenerator(f"{name}.c", {"with_header": True, "casadi_int": "long long int"})
    cg.add(g)
    cg.generate(str(out) + "/")
    return out / f"{name}.c"


class CStep:
    """A generated step, compiled and loaded: step(state, inputs) -> (next, outputs)."""

    def __init__(self, c_file: Path, params):
        self._dir = tempfile.TemporaryDirectory()
        so = Path(self._dir.name) / (c_file.stem + ".so")
        subprocess.run(["cc", *CFLAGS, "-o", str(so), str(c_file), "-lm"], check=True)
        lib = ctypes.CDLL(str(so))
        self._fn = getattr(lib, c_file.stem)
        self._fn.restype = ctypes.c_int
        self._fn.argtypes = [ctypes.c_void_p] * 4 + [ctypes.c_int]
        work = getattr(lib, f"{c_file.stem}_work")
        sz = [ctypes.c_longlong() for _ in range(4)]
        work(*[ctypes.byref(z) for z in sz])
        n_arg, n_res, n_iw, n_w = (z.value for z in sz)
        sparsity = getattr(lib, f"{c_file.stem}_sparsity_out")
        sparsity.restype = ctypes.POINTER(ctypes.c_longlong)
        self.n_state, self.n_out = sparsity(0)[0], sparsity(1)[0]
        n_in = getattr(lib, f"{c_file.stem}_sparsity_in")
        n_in.restype = ctypes.POINTER(ctypes.c_longlong)
        self._x = (ctypes.c_double * self.n_state)()
        self._u = (ctypes.c_double * n_in(1)[0])()
        self._p = (ctypes.c_double * len(params))(*params)
        self._nx = (ctypes.c_double * self.n_state)()
        self._y = (ctypes.c_double * self.n_out)()
        self._arg = (ctypes.c_void_p * max(n_arg, 3))(*map(ctypes.addressof, (self._x, self._u, self._p)))
        self._res = (ctypes.c_void_p * max(n_res, 2))(*map(ctypes.addressof, (self._nx, self._y)))
        self._iw = (ctypes.c_longlong * max(n_iw, 1))()
        self._w = (ctypes.c_double * max(n_w, 1))()

    def __call__(self, state, inputs):
        self._x[:] = list(state)
        self._u[:] = list(inputs)
        if self._fn(self._arg, self._res, self._iw, self._w, 0):
            raise RuntimeError("step failed")
        return self._nx[:], self._y[:]


def scripted_inputs(car, t: float) -> list:
    """The parity drive's inputs at t: launch, a steer sine, DRS open, braking, regen."""
    hubs = [car.hub_front, car.hub_front, car.hub_rear, car.hub_rear]
    if t < 0.3:
        tq, hub, brake = 0.0, 0.0, 0.0
    elif t < 2.0:
        tq, hub, brake = 150.0, 18.0, 0.0
    elif t < 2.5:
        tq, hub, brake = 0.0, 0.0, 900.0
    else:
        tq, hub, brake = -80.0, -8.0, 0.0                    # regen
    steer = 0.06 * math.sin(2 * math.pi * 0.7 * (t - 0.8)) if t > 0.8 else 0.0
    drs = 1.0 if 1.0 <= t < 1.6 else 0.0
    return [tq if car.central_drive else 0.0, steer, brake, drs, *[hub * h for h in hubs]]


def parity_rows(step: CStep, car, state0, dt: float) -> list:
    """[t, inputs..., state at the start of the hold..., the hold's first outputs...]."""
    rows, x, n = [], list(state0), int(round(SECONDS / dt))
    for k in range(0, n, HOLD):
        u = scripted_inputs(car, k * dt)
        first = None
        for _ in range(HOLD):
            nx, y = step(x, u)
            if first is None:
                first = (x, y)
            x = nx
        rows.append([k * dt, *u, *first[0], *first[1]])
    rows.append([n * dt, *[0.0] * len(u), *x, *[0.0] * len(first[1])])   # the final state
    return rows


def _doc(names, doc):
    return [{"index": i, "name": k, "unit": doc[k][0], "meaning": doc[k][1]} for i, k in enumerate(names)]


def plant_json(name: str, hub_kind: str, params, state0) -> dict:
    from kmslap.car.export import _rev
    from kmslap.models import twotrack
    cls = type(base_car(name))
    pdoc = {**PARAM_DOC, **{k: (provenance(k, cls)["unit"], provenance(k, cls)["note"]) for k in twotrack.CAR_PARAMS}}
    return {
        "schema": 1, "vehicle": name,
        "generated_by": f"kmslap export-plant, python-data-analysis {_rev()}, CasADi {ca.__version__}",
        "c_file": f"car_step_{hub_kind}.c", "function": f"car_step_{hub_kind}",
        "call": ("int f(const double** arg, double** res, long long* iw, double* w, int mem); "
                 "arg = {state, inputs, params}, res = {next_state, outputs}; sizes from f_work(); "
                 "returns 0 on success. casadi_int = long long"),
        "dt": float(params[twotrack.PARAMS.index("dt")]), "substeps": 1,
        "rates": "kmslap steps at 1/dt (5 kHz). The driver and VCU commands change at their own "
                 "rates (driver 100 Hz in drive()) and are held between",
        "pack": "The model has its own pack (soc, pack_temp states; OCV(SOC), R(T)). To use the BMS "
                "sim instead: params pack_ext = 1, pack_ext_v_oc / pack_ext_r from it each exchange, "
                "and write its soc / pack_temp into the state; give it outputs.bus_i",
        "regen": "regen_enabled = 1 here (RegenPolicy() defaults, 230 N m), so a negative torque_cmd "
                 "generates; set 0 for a motoring-only car",
        "state": _doc(twotrack.STATES, STATE_DOC),
        "inputs": _doc(twotrack.INPUTS, INPUT_DOC),
        "outputs": _doc(twotrack.OUTPUTS, OUTPUT_DOC),
        "params": [{"index": i, "name": k, "value": float(params[i]), "unit": pdoc[k][0], "meaning": pdoc[k][1]}
                   for i, k in enumerate(twotrack.PARAMS)],
        "initial_state": {k: float(v) for k, v in zip(twotrack.STATES, state0)},
        "inputs_from": {"driver": ["steer", "brake_torque", "drs"],
                        "vcu_to_inverters": ["torque_cmd", "hub_cmd_fl", "hub_cmd_fr", "hub_cmd_rl", "hub_cmd_rr"]},
        "driver_mapping": "drive(): road wheel steer = steering wheel angle / steer_ratio; brake_torque = "
                          "brake pedal (0..1) x max_brake_torque; the pedal goes to the VCU, whose pedal "
                          "map without TC is pedal x 240 N m (MAX_TORQUE_LIMIT_NM, the EMRAX datasheet peak)",
    }


def track_json(name: str) -> dict:
    """Centerline (x, y, s, heading), widths, edges and cones of a track, in its frame
    (x east, y north, m, from origin lon / lat)."""
    from kmslap.events import track as T
    t = T.TRACK_NAMES[name]()
    c = t.center
    nx, ny = T.normals(c)
    doc = {"name": name, "title": t.name, "kind": t.kind, "closed": bool(t.closed),
           "frame": "x east, y north, m, from origin (lon, lat), WGS84 equirectangular",
           "origin_lon_lat": list(t.origin) if t.origin else None,
           "centerline": {"x": c.x.tolist(), "y": c.y.tolist(), "s": c.s.tolist(),
                          "heading": c.heading.tolist()},
           "w_left": np.asarray(t.w_left).tolist(), "w_right": np.asarray(t.w_right).tolist(),
           "left_edge": {"x": (c.x + t.w_left * nx).tolist(), "y": (c.y + t.w_left * ny).tolist()},
           "right_edge": {"x": (c.x - t.w_right * nx).tolist(), "y": (c.y - t.w_right * ny).tolist()},
           "cones": [], "cone_radius_m": T.CONE_RADIUS,
           "note": ""}
    if name == "ac18":
        feats = json.loads((T.TRACKS / "michigan_ac18_cones.geojson").read_text())["features"]
        pts = [f for f in feats if f["geometry"]["type"] == "Point"]
        ll = np.array([f["geometry"]["coordinates"][:2] for f in pts], float)
        cx, cy = T._project(ll, t.origin)
        idx = T._nearest(c, cx, cy)
        off = (cx - c.x[idx]) * nx[idx] + (cy - c.y[idx]) * ny[idx]
        doc["cones"] = [{"x": float(x), "y": float(y), "side": "left" if o > 0 else "right",
                         "role": f.get("properties", {}).get("role", "course")}
                        for x, y, o, f in zip(cx, cy, off, pts)]
        doc["note"] = ("Assetto Corsa fsae_michigan18 coned course (not the 2026 layout). Cone side is "
                       "from the centerline; the data has no cone colours (FSAE Michigan uses orange). "
                       "role 'start chute': not on the lap. Widths are to the cone centres")
    else:
        doc["note"] = "A line only (traced from the official map); the width is a guess (TRACK_WIDTH), no cones"
    return doc


def write(names, out: Path, tracks=None) -> list[Path]:
    from kmslap.car.export import _csv
    from kmslap.events import track as T
    from kmslap.models import twotrack
    paths, c_files = [], {}
    for name in names:
        car, motor, tire, pack, params, state0 = _parts(name)
        kind = car.hub_motor
        if kind not in c_files:
            c_files[kind] = generate_c(kind, out / "plant")
            paths += [c_files[kind], c_files[kind].with_suffix(".h")]
        j = out / "plant" / f"{name}.json"
        j.write_text(json.dumps(plant_json(name, kind, params, state0), indent=1) + "\n")
        step = CStep(c_files[kind], params)
        v = out / "vectors" / f"plant_{name}.csv"
        _csv(v, ["t", *twotrack.INPUTS, *twotrack.STATES, *twotrack.OUTPUTS],
             parity_rows(step, car, state0, float(params[twotrack.PARAMS.index("dt")])))
        paths += [j, v]
        print(f"  {name}: plant/{c_files[kind].name}, plant/{name}.json, vectors/plant_{name}.csv")
    for tname in tracks if tracks is not None else list(T.TRACK_NAMES):
        p = out / "tracks" / f"{tname}.json"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(json.dumps(track_json(tname)) + "\n")
        paths.append(p)
        print(f"  track {tname}: tracks/{tname}.json")
    return paths


def write_plan(track_name: str, drivetrain: str, grip: float, margin: float, step: float, out: Path,
               lateral: str | None = None, soc: float = 1.0) -> list[Path]:
    """plans/<track>_<drivetrain>.csv: the lap plan per line point (0.5 m): s, x, y,
    heading, curvature, speed, the speed profile's acceleration, and the driver's
    feedforward (steer and body slip re-trimmed to the car's tires, yaw rate); and .json:
    the plan's settings and the follower's gains (PathFollower.for_plan), with the
    speed-scheduled LQR gains, so a driver can be built the same way. As kmslap laptime
    plans and drives it: a car with hub motors with regen (the brake pedal's first 0.9
    regen only), at the pack's soc; the rear-drive car without."""
    from kmslap.driving.follower import PathFollower
    from kmslap.events import track as T
    from kmslap.events.laptime import plan
    from kmslap.events.laptime import regen_power, regen_wheel_torque
    # the lateral feedback that drove each track best: LQR on ac18 (59.11 s, clean), PID
    # at Michigan (the LQR slides at its speeds)
    lateral = lateral or BEST_LATERAL.get(track_name, "pid")
    car = variant(drivetrain)
    regen = bool(car.hub_front or car.hub_rear)
    p = plan(T.TRACK_NAMES[track_name](), grip, margin, step, car, regen=regen, soc=soc,
             label=f"{track_name} {drivetrain}")
    kw = {}
    if regen:
        from kmslap.car.powertrain import PACKS, Pack
        from kmslap.driving.policies import RegenPolicy
        pol = RegenPolicy(regen_travel=0.9)
        kw = dict(regen_travel=0.9, regen_wheel_torque=regen_wheel_torque(car, pol),
                  regen_power=regen_power(car, Pack(PACKS["cosmx600v"]), soc))
    f = PathFollower.for_plan(p, car=car, lateral=lateral, **kw)
    info = {"grip": grip, "margin_m": margin, "node_step_m": step, "regen": regen, "soc": soc,
            "lap_time_s": p.lap_time,
            "converged": bool(p.stats["success"]), "solver": "models/mintime_dt (double-track min-time OCP)",
            "closed": bool(p.line.closed), "line_length_m": float(p.line.length)}
    driven = ("ac18 rwd_emrax grip 0.85, margin 0.25, 1 m nodes, LQR: plan 57.64 s, driven flying lap 59.11 s, "
              "0 cones" if (track_name, drivetrain, grip, margin, step, lateral)
              == ("ac18", "rwd_emrax", 0.85, 0.25, 1.0, "lqr") else None)
    paths = plan_files(out / "plans" / f"{track_name}_{drivetrain}", track_name, drivetrain, car, f, p.line, p.v,
                       p.steer_full, p.beta_full, p.yaw_ff, info, driven)
    print(f"  plans/{track_name}_{drivetrain}.csv, .json (plan {p.lap_time:.2f} s, converged {p.stats['success']})")
    return paths


def plan_files(base: Path, track_name: str, drivetrain: str, car, f, line, v, steer_ff, beta_ff, yaw_ff,
               info: dict, driven: str | None = None) -> list[Path]:
    """A plan's two files, as ksu_daq's PlanFollower reads them: <base>.csv, the line and its
    speeds and feedforward per point; <base>.json, the plan's settings (info) and the
    follower's gains, with the speed-scheduled LQR's."""
    from kmslap.car.export import _csv, _rev
    from kmslap.driving.follower import lateral_lqr_gains, peak_lateral_accel
    _csv(base.with_suffix(".csv"), ["s", "x", "y", "heading", "curvature", "v", "a_target", "steer_ff",
                                    "beta_ff", "yaw_ff"],
         zip(line.s, line.x, line.y, line.heading, line.k, v, f._a_target, steer_ff, beta_ff, yaw_ff))
    gains = {k: getattr(f, k) for k in ("steer_preview", "k_lateral", "k_lateral_i", "k_heading", "k_yaw",
                                        "speed_preview", "max_steering_wheel", "speed_kp", "speed_ki",
                                        "accel_max", "brake_max", "peak_torque", "slide_lift", "lateral",
                                        "regen_travel", "regen_wheel_torque", "regen_power")}
    lqr_v, lqr_f = np.linspace(3.0, 40.0, 38), np.array([0.0, 0.3, 0.5, 0.7, 0.8, 0.9])
    doc = {
        "schema": 1, "track": track_name, "drivetrain": drivetrain,
        "generated_by": f"kmslap export-plan, python-data-analysis {_rev()}",
        "plan": info,
        "columns": {
            "s": "m, arc length along the line", "x": "m, track frame (x east, y north)", "y": "m",
            "heading": "rad, the line's tangent, unwrapped", "curvature": "1/m, + left",
            "v": "m/s, planned speed", "a_target": "m/s^2, v dv/ds to the next point (the speed feedforward)",
            "steer_ff": "rad, road wheel angle that drives the plan on the car's own tires",
            "beta_ff": "rad, planned body slip (velocity angle from the body x axis)",
            "yaw_ff": "rad/s, planned yaw rate"},
        "follower": {"gains": gains, "units": "rad per m, rad per (m s), rad per rad, rad per rad/s, s, rad, "
                                              "m/s^2 per m/s, ..., N m (pedal map peak), rad (rear slip lift band)",
                     "lqr": {"speeds_m_s": lqr_v.tolist(), "ay_fractions": lqr_f.tolist(),
                             "gains": lateral_lqr_gains(car, lqr_v, lqr_f).tolist(),
                             "gains_order": "[speed][ay fraction][k_e_lat, k_e_lat_rate, k_e_head, k_yaw_err]",
                             "ay_peak_speeds_m_s": lqr_v[::6].tolist(),
                             "ay_peak_m_s2": [float(peak_lateral_accel(car, v=v)) for v in lqr_v[::6]]},
                     "law": "kmslap/driving/follower.py PathFollower.__call__ at 100 Hz: nearest line point i "
                            "(searching forward); e_lat = left offset from it; ratio = clamp(vx / v[i], 0, 1.5), "
                            "slip = ratio^2; beta = lr k + (beta_ff - lr k) slip (lr = front_weight x wheelbase); "
                            "e_head = wrap(psi - (heading - beta)); delta_ff = L k + (steer_ff - L k) slip (no "
                            "preview with a plan); yaw_ref = yaw_ff ratio; fb = LQR(e_lat, e_lat_rate, e_head, "
                            "r - yaw_ref) + integral (or the PID gains); delta = delta_ff - fb; steering wheel = "
                            "delta x steer_ratio within max_steering_wheel. Speed: min target over speed_preview "
                            "s ahead, a = a_ff + kp err + integral, pedal / brake from m a + drag + rolling "
                            "through the gearing and max_brake_torque; pedal lifted as rear slip passes "
                            "slide_lift. Hub-motor cars: the pedal asks for a fraction of ALL motors' torque "
                            "(peak_torque is their total in EMRAX-equivalent N m: wheel torque / (final_drive x "
                            "driveline_eff)), split per motor by kmslap/vcu/torque_control.TorqueController "
                            "(qp mode in kmslap laptime); braking: brake_t = -force x tire_radius; up to "
                            "regen_wheel_torque (less regen_power x r / v at speed) it's regen only, brake = "
                            "regen_travel x brake_t / regen_wheel_torque, past it regen_travel + (1 - regen_travel) "
                            "x the rest / max_brake_torque"},
        "driven_in_kmslap": driven,
    }
    base.with_suffix(".json").write_text(json.dumps(doc, indent=1) + "\n")
    return [base.with_suffix(".csv"), base.with_suffix(".json")]


def dv_track_json(t, origin) -> dict:
    """A DV track (events/dv_tracks.py) as tracks/<name>.json: track_json's fields, its
    centerline being the line the car drives from where it's staged (so the plant starts
    the car there), each cone's colour, and the event's timing lines and stop."""
    from kmslap.events import dv_tracks as D
    from kmslap.events import track as T
    c = t.line
    nx, ny = T.normals(c)
    return {"name": t.name, "title": t.name.replace("_", " "), "kind": t.kind, "closed": False,
            "frame": "x east, y north, m, from origin (lon, lat), WGS84 equirectangular",
            "origin_lon_lat": list(origin),
            "centerline": {"x": c.x.tolist(), "y": c.y.tolist(), "s": c.s.tolist(), "heading": c.heading.tolist()},
            "w_left": t.w_left.tolist(), "w_right": t.w_right.tolist(),
            "left_edge": {"x": (c.x + t.w_left * nx).tolist(), "y": (c.y + t.w_left * ny).tolist()},
            "right_edge": {"x": (c.x - t.w_right * nx).tolist(), "y": (c.y - t.w_right * ny).tolist()},
            "cones": [{"x": k.x, "y": k.y, "color": k.color, "role": k.role,
                       "side": {"blue": "left", "yellow": "right"}.get(k.color, "")} for k in t.cones],
            "cone_radius_m": 0.114,
            "lines": [{"name": ln.name, "a": list(ln.a), "b": list(ln.b), "s": list(ln.s)} for ln in t.lines],
            "s_finish": t.s_finish, "stop_within_m": t.stop_within,
            **({"s_ebs_m": t.s_ebs, "ebs_speed_ms": D.EBS_SPEED} if t.s_ebs >= 0 else {}),
            "note": f"{t.note}. The centerline is the line driven, from where the car's staged to past "
                    "where it must have stopped; s along it"}


def _hub_pedal(car) -> dict:
    """A hub car's pedal scale, as PathFollower.for_plan has it: full pedal is all its motors'
    torque, in N m at the wheels / (final_drive x driveline_eff) (the next-gen car's 1 x 1:
    wheel N m, the VCU's units). {} for the rear-drive car (its 240 N m)."""
    if not (car.hub_front or car.hub_rear):
        return {}
    from kmslap.car.drivetrain import HubMotor
    n_hub = 2 * car.hub_front + 2 * car.hub_rear
    wheel = n_hub * HubMotor(car.hub_motor).peak_torque * car.hub_ratio * car.hub_gear_eff
    return {"peak_torque": wheel / (car.final_drive * car.driveline_eff)}


def write_dv(seeds, drivetrain: str, grip: float | None, out: Path, profile: str = "conservative") -> list[Path]:
    """The DV tracks (acceleration, skidpad, an autocross course per seed) and a plan for
    each: tracks/dv_<event>.json and plans/dv_<event>_<drivetrain>[_fast].{csv,json}, within
    DV_PROFILES[profile]'s limits (grip, if given, in place of the profile's).

    The plans aren't minimum-time (the solvers want a loop): the line as the track gives
    it, its speeds from the car's grip (kmslap's speed_profile: from a standstill, braking
    to a stop halfway into the stop zone), and the feedforward the steady-state
    single-track car on its tires at those speeds (steady_state_feedforward: the understeer on
    top of the kinematic L k). The follower's gains are the plans' usual, with its LQR, but its
    steer looks DV_STEER_PREVIEW ahead: a steady-state steer doesn't lead, as a minimum-time
    plan's does, and the stack's steering lags (the CAN round trip, the actuator's rate)."""
    from kmslap.driving.follower import PathFollower, peak_lateral_accel, power_limited_accel, steady_state_feedforward
    from kmslap.driving.paths import speed_profile
    from kmslap.events import dv_tracks as D
    from kmslap.events import track as T
    car = variant(drivetrain)
    origin = T.michigan_ac18().origin      # the DV tracks sit at the ac18 course's place on the earth
    limits = DV_PROFILES[profile]
    grip = limits["grip"] if grip is None else grip
    a_lat = grip * peak_lateral_accel(car, v=15.0)
    if limits["accel_margin"] is None:
        accel_max = PathFollower.accel_max
        a_long = power_limited_accel(car, accel_max)
    else:
        # The envelope's straight-line acceleration (angle 0) at each speed, with the margin
        from kmslap.models.envelope import gg_envelope
        env = gg_envelope(car)
        ax_env = limits["accel_margin"] * env.rho[:, 0]
        accel_max = float(ax_env.max())

        def a_long(v, speeds=env.speeds, ax=ax_env):
            return float(np.interp(v, speeds, ax))
    brake = limits["brake"] * PathFollower.brake_max
    suffix = limits["suffix"]
    tracks = [D.acceleration(car), D.ebs_test(car), D.inspection(car), D.skidpad(car)] + [D.autocross(car, s) for s in seeds]
    paths = []
    for t in tracks:
        p = out / "tracks" / f"{t.name}.json"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(json.dumps(dv_track_json(t, origin)) + "\n")
        paths.append(p)
        if t.kind == "inspection":      # the car doesn't go anywhere: no plan
            print(f"  {t.name}: tracks/{t.name}.json ({len(t.cones)} cones)")
            continue

        line = t.line
        stop_at = t.s_finish + t.stop_within / 2
        v = speed_profile(line, a_lat, a_long, brake, v_start=0.0, combined=limits["combined"])
        if t.kind == "ebs-test":
            v = np.minimum(v, D.EBS_PLAN_SPEED)        # accelerate to 40 km/h and hold it
        v[line.s >= stop_at] = 0.0
        for i in range(len(v) - 2, -1, -1):        # brake to that stop
            v[i] = min(v[i], np.sqrt(v[i + 1] ** 2 + 2 * brake * (line.s[i + 1] - line.s[i])))
        steer_ff, beta_ff, yaw_ff = steady_state_feedforward(car, line.k, v)
        f = PathFollower(line, speed=v, car=car, lateral="lqr", steer_ff=steer_ff, beta_ff=beta_ff, yaw_ff=yaw_ff,
                         **_hub_pedal(car), accel_max=max(accel_max, PathFollower.accel_max),
                         steer_preview=DV_STEER_PREVIEW, k_lateral=0.08, k_heading=1.0)
        moving = v > 0.05
        run_time = float(np.sum(np.diff(line.s)[moving[:-1]] / np.maximum(v[:-1][moving[:-1]], 0.05)))
        info = {"grip": grip, "regen": False, "soc": 1.0, "lap_time_s": run_time, "converged": True,
                "solver": "kmslap speed_profile (quasi-steady), steady-state feedforward",
                "closed": False, "line_length_m": float(line.length), "kind": t.kind,
                "s_finish": t.s_finish, "s_stop": t.s_stop}
        if suffix:      # the default plans' files stay as they were
            info["profile"] = profile
            info["limits"] = {"lateral_accel": a_lat, "accel_max": accel_max, "brake": brake}
        if limits["mapped"]:
            info["mapped"] = limits["mapped"]
        paths += plan_files(out / "plans" / f"{t.name}_{drivetrain}{suffix}", t.name, drivetrain, car, f, line, v,
                            steer_ff, beta_ff, yaw_ff, info)
        print(f"  {t.name}: tracks/{t.name}.json, plans/{t.name}_{drivetrain}{suffix}.csv, .json "
              f"({len(t.cones)} cones, {line.length:.0f} m driven, about {run_time:.1f} s)")
    return paths


def run(names=None, out: str | None = None):
    return write(names or list(VARIANTS), Path(out) if out else dirs.out("export-plant"))
