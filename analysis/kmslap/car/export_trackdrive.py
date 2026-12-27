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
