"""The driverless trackdrive plan (#537): ac18's coned course as a DV plan, for the stack's driver
(big-sim --mission trackdrive, ten laps).

The autodrive plan (plans/ac18_<drivetrain>, kmslap export-plan) is a minimum-time racing line at
0.85 of the tyres' grip, which the plant's own driver laps on the truth with no lag. Driven by the
stack (its pose a CAN frame old, its steering through the stub actuator and the VCU) it spun both
cars at the same corners every lap (ac18 s ~700 and ~1035 m, on its own estimate and on the raw
VectorNav alike). Trackdrive takes the DV plans' line and limits instead, as autocross does
(export_plant.write_dv, DV_PROFILES["conservative"]): the track's centreline, its speeds from 0.7 of
the lateral peak, the follower's 6 m/s^2 (or the power cap), braking at 0.6 of its 16, the
steady-state feedforward and DV_STEER_PREVIEW. The centreline is smoothed first (smoothed_line):
ac18's has kinks of R 2.3-2.9 m, the car's full-lock turn. The line is a loop: its speeds are the profile of
the lap flying (three laps end to end, the middle one's), and the follower launches from the line
at its own limit. The stop after the last lap is the stack's (ksu_autonomy Driver, a stop zone past
the line), not the plan's.

    kmslap export-trackdrive -d ng_4wd_dti      # plans/ac18_trackdrive_ng_4wd_dti.{csv,json}
"""

from pathlib import Path
from types import SimpleNamespace

import numpy as np

from kmslap.car.drivetrain import variant
from kmslap.car.export_plant import DV_PROFILES, DV_STEER_PREVIEW, _hub_pedal, plan_files

TRACK = "ac18"
LAPS = 10                   # FSAE DV trackdrive (the FS Germany handbook's; DD.4.6: not run in 2027)


def periodic_speed_profile(line, a_lat: float, a_long, brake: float) -> np.ndarray:
    """speed_profile on a loop: three laps end to end, the middle one's speeds, so the braking into
    the first corner and the speed carried over the line are a flying lap's."""
    from kmslap.driving.paths import speed_profile
    n, length = len(line.s), line.length
    three = SimpleNamespace(s=np.concatenate([line.s, line.s + length, line.s + 2 * length]),
                            k=np.tile(line.k, 3))
    return speed_profile(three, a_lat, a_long, brake)[n:2 * n].copy()


# m: the tightest turn the line may ask for: the car's full-lock turn (3.1 m) with 0.9 m to spare.
# ac18's edges keep a smoothed line to 4.2 m (the next smoothing leaves the track), short of
# DD.4.4.1's 4.5 m (a 9 m diameter): ac18 isn't a DV course
R_MIN = 4.0
SMOOTHING = (0.05, 0.1, 0.15, 0.2, 0.3, 0.4, 0.6, 0.8)   # m rms from the centreline, tried in turn


def smoothed_line(track, step: float = 0.5):
    """The track's centreline, smoothed (a periodic smoothing spline) until no turn is tighter than
    R_MIN or the next smoothing would put the car's side within the track's margin of an edge
    (Track.limits). ac18's centreline, through its gates' middles, has kinks no FSAE course has: R
    2.3 m at s 679 (the course 7.5 m wide there) and 2.9 m at s 184 and 203, about the car's
    full-lock turn (3.1 m); the hub car, at full lock there, put down a cone (#537). Returns the
    line and the largest offset from the centreline it takes (m)."""
    from scipy.interpolate import splev, splprep
    from scipy.spatial import cKDTree
    from kmslap.driving.paths import Path as Line
    from kmslap.events.track import normals
    c = track.center
    lo, hi = track.limits()
    nx, ny = normals(c)
    tree = cKDTree(np.column_stack([c.x, c.y]))
    best, best_offset = c, 0.0
    for rms in SMOOTHING:
        tck, _ = splprep([c.x, c.y], s=len(c.x) * rms ** 2, per=1)
        x, y = splev(np.linspace(0, 1, int(round(c.length / step)), endpoint=False), tck)
        line = Line(np.asarray(x), np.asarray(y), closed=True)
        _, j = tree.query(np.column_stack([line.x, line.y]))
        offset = (line.x - c.x[j]) * nx[j] + (line.y - c.y[j]) * ny[j]
        if np.any(offset < lo[j]) or np.any(offset > hi[j]):
            break
        best, best_offset = line, float(np.abs(offset).max())
        if 1 / np.abs(line.k).max() >= R_MIN:
            break
    return best, best_offset


def trackdrive_plan(drivetrain: str, grip: float | None = None) -> SimpleNamespace:
    """The trackdrive plan, not written: the car, the smoothed line and its largest offset from the
    centreline, the speeds, the limits, and the follower's settings (follower_kw: PathFollower's
    keywords past the line, the speeds and the car). write_trackdrive writes it; the endurance
    prediction (events/endurance.trackdrive_endurance) drives it."""
    from kmslap.driving.follower import PathFollower, peak_lateral_accel, power_limited_accel, steady_state_feedforward
    from kmslap.events import track as T
    car = variant(drivetrain)
    limits = DV_PROFILES["conservative"]
    grip = limits["grip"] if grip is None else grip
    a_lat = grip * peak_lateral_accel(car, v=15.0)
    a_long = power_limited_accel(car, PathFollower.accel_max)
    brake = limits["brake"] * PathFollower.brake_max
    line, offset = smoothed_line(T.TRACK_NAMES[TRACK]())
    r_min = float(1 / np.abs(line.k).max())
    if r_min < R_MIN:
        raise ValueError(f"export-trackdrive: the smoothed line still turns at {r_min:.2f} m, under R_MIN "
                         f"{R_MIN} m (the car's full lock is 3.1 m): not written")
    v = periodic_speed_profile(line, a_lat, a_long, brake)
    steer_ff, beta_ff, yaw_ff = steady_state_feedforward(car, line.k, v)
    follower_kw = dict(lateral="lqr", steer_ff=steer_ff, beta_ff=beta_ff, yaw_ff=yaw_ff, **_hub_pedal(car),
                       steer_preview=DV_STEER_PREVIEW, k_lateral=0.08, k_heading=1.0)
    return SimpleNamespace(car=car, line=line, offset=offset, v=v, grip=grip, a_lat=a_lat, brake=brake,
                           steer_ff=steer_ff, beta_ff=beta_ff, yaw_ff=yaw_ff, follower_kw=follower_kw)


def write_trackdrive(drivetrain: str, out: Path, grip: float | None = None) -> list[Path]:
    """plans/ac18_trackdrive_<drivetrain>.{csv,json}: the closed DV plan on ac18's centreline."""
    from kmslap.driving.follower import PathFollower
    p = trackdrive_plan(drivetrain, grip)
    car, line, offset, v, grip, a_lat, brake = p.car, p.line, p.offset, p.v, p.grip, p.a_lat, p.brake
    steer_ff, beta_ff, yaw_ff = p.steer_ff, p.beta_ff, p.yaw_ff
    f = PathFollower(line, speed=v, car=car, **p.follower_kw)
    ds = np.diff(np.append(line.s, line.length))
    lap_time = float(np.sum(ds / np.maximum(v, 0.05)))
    info = {"grip": grip, "regen": False, "soc": 1.0, "lap_time_s": lap_time, "converged": True,
            "solver": "kmslap speed_profile (quasi-steady, periodic), steady-state feedforward",
            "closed": True, "line_length_m": float(line.length), "kind": "trackdrive", "laps": LAPS,
            "limits": {"lateral_accel": a_lat, "brake": brake},
            "line": {"from": "the centreline, smoothed", "offset_max_m": offset,
                     "radius_min_m": float(1 / np.abs(line.k).max())}}
    name = f"{TRACK}_trackdrive"
    paths = plan_files(Path(out) / "plans" / f"{name}_{drivetrain}", TRACK, drivetrain, car, f, line, v,
                       steer_ff, beta_ff, yaw_ff, info)
    print(f"  plans/{name}_{drivetrain}.csv, .json ({line.length:.0f} m a lap, {v.min():.1f}-{v.max():.1f} m/s, "
          f"a flying lap about {lap_time:.1f} s; up to {offset:.2f} m off the centreline, no turn under "
          f"{1 / np.abs(line.k).max():.1f} m)")
    return paths


# The endurance plan (#575): trackdrive's line, its speeds the fastest within an energy budget a lap
ENDURANCE_LAPS = 19             # D.12.2.1's ~22 km: 19 laps of ac18 (big-sim --mission endurance)
SOC_END = 0.15                  # the charge to finish with: 10 % over where the pack gives out (the floor, ~5 %).
#                                 Down to it the plan costs no lap time in kmslap; 10 % spends ~4 % more for none (#575)
PACK = "cosmx600v"              # the BMS sim's pack (ksu_daq_bms_sim: kmslap's, cell by cell): 144s1p 13 Ah
PACE_MIN, PACE_MAX = 0.85, 1.15  # the stack's pacer's bounds on the plan's speeds (never past trackdrive's)
REGEN_EFF = 0.6                 # of the braking work back in the pack, regen first (#557): a first guess


def pack_energy(soc_end: float, soc=None, loss: float = 0.0, pack: str = PACK):
    """kWh the pack gives at its terminals from each SOC in soc (default a grid from soc_end to 1) down to
    soc_end: its open-circuit voltage over the charge (the cells' OCV curve x series x capacity, the
    curve the BMS sim's cells have), less `loss` of it in the cells' resistance. Returns (soc, kWh, the
    SOC under which the pack gives nothing: the OCV at the cells' v_cell_min, EV.8.4.2's 3.0 V, ~5 %)."""
    from kmslap.car.powertrain import PACKS, Pack
    p = Pack(PACKS[pack])
    grid = np.linspace(0.0, 1.0, 2001)
    ocv = p.series * np.interp(grid, p.ocv_soc, p.ocv_cell)
    above = np.concatenate([[0.0], np.cumsum(0.5 * (ocv[1:] + ocv[:-1]) * np.diff(grid))]) * p.capacity_ah * 3600 / 3.6e6
    soc = np.linspace(soc_end, 1.0, 19) if soc is None else np.asarray(soc, float)
    kwh = (np.interp(soc, grid, above) - np.interp(soc_end, grid, above)) * (1 - loss)
    floor = float(np.interp(p.v_cell_min, p.ocv_cell, p.ocv_soc))
    return soc, kwh, floor


def _follower_kw(tp, v) -> dict:
    """trackdrive's follower settings with the feedforward at the speeds v."""
    from kmslap.driving.follower import steady_state_feedforward
    steer_ff, beta_ff, yaw_ff = steady_state_feedforward(tp.car, tp.line.k, v)
    return {**tp.follower_kw, "steer_ff": steer_ff, "beta_ff": beta_ff, "yaw_ff": yaw_ff}


def endurance_plan(drivetrain: str, soc_end: float = SOC_END, laps: int = ENDURANCE_LAPS,
                   regen: bool | None = None, regen_eff: float = REGEN_EFF,
                   calibrate: bool = True) -> SimpleNamespace:
    """The driverless endurance plan (big-sim --mission endurance, #575): trackdrive's line (the smoothed
    centreline, the conservative DV limits) with its speeds the fastest that spend at most the pack's
    usable energy over the laps (models/mintime.solve_on_line): from full down to soc_end, at its
    terminals, over `laps`. The optimizer lifts and coasts into the braking zones first.

    The OCP's energy is its own model's (the force through the motors' and the driveline's
    efficiency); kmslap's car spends more on the same speeds (the inverters, the pack's resistance, the
    follower's tracking). calibrate: drive two laps of the plan in kmslap, scale the OCP's budget by what
    the flying lap spent over what the OCP said, and solve again, so kmslap's car is on budget. What's
    left on the car (or the big sim) the stack's pacer closes, from the BMS.

    regen: the driverless car's regen first (#557, RegenPolicy blend="first": the stack asks the hub
    motors first, the VCU bounds them, the hydraulics take the rest; rwd_emrax's EMRAX its rear
    share, #580); None: the hub cars (rwd_emrax's rear share is nil in this braking). With it the OCP counts regen_eff of the braking
    work back (a first guess), and the calibration lap measures it (what came back over the OCP's
    braking work) for the final solve. Returns trackdrive_plan's fields with the budgeted speeds (v),
    trackdrive's as v_max (the pacer's ceiling), the energy along the lap (e_cum, kWh) and the
    budget's numbers."""
    from kmslap.driving.follower import PathFollower, power_limited_accel, steady_state_feedforward
    from kmslap.driving.policies import RegenPolicy
    from kmslap.models.mintime import solve_on_line
    tp = trackdrive_plan(drivetrain)
    if regen is None:
        # The hub cars. rwd_emrax's EMRAX regenerates too (#580), but held under the rear's ideal
        # share it gives nothing in this plan's braking (over 0.59 g), so its plan is budgeted without
        regen = bool(tp.car.hub_front or tp.car.hub_rear)
    r_eff = regen_eff if regen else None
    a_long = power_limited_accel(tp.car, PathFollower.accel_max)
    _, usable, floor = pack_energy(soc_end, [1.0])
    loss = 0.025     # of the pack's OCV energy lost in its cells at endurance currents: a first guess
    scale = 1.08     # kmslap's car over the OCP's model on trackdrive's plan: a first guess
    lap_budget = float(usable[0]) * (1 - loss) / laps

    def solve(kwh):
        return solve_on_line(tp.line, tp.v, car=tp.car, a_long=a_long, brake=tp.brake, energy_kwh=kwh,
                             regen_eff=r_eff, label=f"endurance plan, {drivetrain}")
    r = solve(lap_budget / scale)
    driven = None
    # Twice with regen: its share back depends on how the plan brakes, which the first solve changes
    for _ in range((2 if regen else 1) if calibrate else 0):
        from kmslap.events.endurance import endurance
        res = endurance(tp.car, laps=2, path=tp.line, speed=r.v, driver_change=False, log_period=0.02,
                        label=f"endurance plan calibration, {drivetrain}", torque_mode="load",
                        follower_kw=_follower_kw(tp, r.v), regen=RegenPolicy(blend="first") if regen else None)
        if len(res.lap_times) == 2:
            flying = res.df[res.df.t > res.lap_times[0]]
            power = flying.bus_v * flying.bus_i
            terminal = float(power.sum() * 0.02 / 3.6e6)
            cells = float((flying.pack_v_oc * flying.bus_i).clip(lower=0).sum() * 0.02 / 3.6e6)
            back = float(-power.clip(upper=0).sum() * 0.02 / 3.6e6)
            # the OCP's lap in its model with the regen measured (its first guess's taken back out)
            model = r.energy_kwh
            if regen and r.braking_kwh > 0:
                model += (r_eff or 0.0) * r.braking_kwh
                r_eff = min(max(back / r.braking_kwh, 0.0), 0.85)
                model -= r_eff * r.braking_kwh
            scale = terminal / model
            loss = max(0.0, 1 - float(power.clip(lower=0).sum() * 0.02 / 3.6e6) / cells) if cells > 0 else loss
            lap_budget = float(usable[0]) * (1 - loss) / laps
            driven = {"lap_s": float(res.lap_times[1]), "kwh": terminal, "regen_kwh": back, "ocp_kwh": r.energy_kwh}
            r = solve(lap_budget / scale)
    steer_ff, beta_ff, yaw_ff = steady_state_feedforward(tp.car, tp.line.k, r.v)
    out = SimpleNamespace(**vars(tp))
    out.__dict__.update(v=r.v, v_max=tp.v, a=r.a, e_cum=r.e_cum, ocp=r, steer_ff=steer_ff, beta_ff=beta_ff,
                        yaw_ff=yaw_ff, follower_kw=_follower_kw(tp, r.v), laps=laps, soc_end=soc_end,
                        soc_floor=floor, loss=loss, scale=scale, lap_budget_kwh=lap_budget,
                        usable_kwh=float(usable[0]) * (1 - loss), calibration=driven, regen=regen,
                        regen_eff=r_eff)
    return out


def write_endurance(drivetrain: str, out: Path, soc_end: float = SOC_END, laps: int = ENDURANCE_LAPS,
                    regen: bool | None = None, plan: SimpleNamespace | None = None) -> list[Path]:
    """plans/ac18_endurance_<drivetrain>.{csv,json}: endurance_plan, with trackdrive's speeds as the column
    v_max, the energy along the lap as e_cum (kWh), and plan.pacer: what the stack's pacer (ksu_autonomy
    pacer.hpp) works to: the laps, the SOC to finish with, the pack's energy above it at each SOC, the
    budget a lap and its bounds on the pace."""
    import csv
    import json
    from kmslap.car.export import _csv
    from kmslap.driving.follower import PathFollower
    p = plan or endurance_plan(drivetrain, soc_end, laps, regen)
    car, line, v = p.car, p.line, p.v
    f = PathFollower(line, speed=v, car=car, **p.follower_kw)
    ds = np.diff(np.append(line.s, line.length))
    lap_time = float(np.sum(ds / np.maximum(v, 0.05)))
    td_lap = float(np.sum(ds / np.maximum(p.v_max, 0.05)))
    soc, kwh, floor = pack_energy(p.soc_end, None, p.loss)
    info = {"grip": p.grip, "regen": bool(p.regen), "soc": 1.0, "lap_time_s": lap_time,
            "converged": bool(p.ocp.stats["success"]),
            "solver": "kmslap models/mintime.solve_on_line (trackdrive's line, an energy budget a lap; convex in "
                      "v^2, Ipopt)",
            "closed": True, "line_length_m": float(line.length), "kind": "endurance", "laps": p.laps,
            "limits": {"lateral_accel": p.a_lat, "brake": p.brake},
            "line": {"from": "trackdrive's: the centreline, smoothed", "offset_max_m": p.offset,
                     "radius_min_m": float(1 / np.abs(line.k).max())},
            "energy": {"lap_budget_kwh": p.lap_budget_kwh, "ocp_lap_kwh": p.ocp.energy_kwh,
                       "kmslap_over_ocp": p.scale, "coasting": p.ocp.coasting, "trackdrive_lap_s": td_lap,
                       "calibration_lap": p.calibration, "regen_eff": p.regen_eff},
            "pacer": {"laps": p.laps, "soc_end": p.soc_end, "soc_floor": floor, "pack_loss": p.loss,
                      "usable_kwh": p.usable_kwh, "lap_kwh": p.lap_budget_kwh,
                      "pace_min": PACE_MIN, "pace_max": PACE_MAX,
                      "energy_above_end": {"soc": soc.tolist(), "kwh": kwh.tolist()},
                      "what": "kWh the pack gives at its terminals from each SOC down to soc_end (its OCV curve, "
                              "less pack_loss in the cells); the pacer spends usable_kwh over the laps"}}
    base = Path(out) / "plans" / f"{TRACK}_endurance_{drivetrain}"
    paths = plan_files(base, TRACK, drivetrain, car, f, line, v, p.steer_ff, p.beta_ff, p.yaw_ff, info)
    # the pacer's columns beside the plan's: trackdrive's speeds (its ceiling) and the energy along the lap
    with base.with_suffix(".csv").open() as fh:
        rows = list(csv.reader(fh))
    _csv(base.with_suffix(".csv"), rows[0] + ["v_max", "e_cum"],
         [row + [vm, e] for row, vm, e in zip(rows[1:], p.v_max, p.e_cum)])
    doc = json.loads(base.with_suffix(".json").read_text())
    doc["columns"].update({"v_max": "m/s, trackdrive's speed here: the most the pacer may ask for",
                           "e_cum": "kWh, the plan's battery energy from the line's start to here (the OCP's)"})
    base.with_suffix(".json").write_text(json.dumps(doc, indent=1) + "\n")
    print(f"  plans/{TRACK}_endurance_{drivetrain}.csv, .json ({p.laps} laps to {p.soc_end:.0%} SOC: "
          f"{p.usable_kwh:.2f} kWh, {p.lap_budget_kwh:.3f} kWh a lap; the plan's lap {lap_time:.1f} s against "
          f"trackdrive's {td_lap:.1f} s, coasting {p.ocp.coasting:.0%} of it)")
    return paths
