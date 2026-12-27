"""The FSAE Driverless 2026 tracks (sim/AUTONOMY.md, step 2): acceleration and skidpad from
the rules' layouts, and autocross courses generated within DD.4.4.1. Each is the course's
cones, coloured by DD.1.1, and the line the car drives from where it's staged to where it
must have stopped, with the timing lines on it.

The layouts (FSAE Rules 2024, which the DV supplement's "setup per D.9.1 / D.10.1" points
at; the 2026 main rules weren't to hand):
  - Acceleration (D.9.1, DD.4.2): 75 m from the starting line to the finish line, at least
    4.9 m wide between the cones' inner edges, cones about every 6 m. Staged with the
    car's foremost part 0.30 m behind the starting line; stopped within 75 m past the
    finish, in the exit lane.
  - Skidpad (D.10.1, DD.4.3): two pairs of concentric circles in a figure of eight, centres
    18.25 m apart, inner circles 15.25 m and outer 21.25 m across, the 3 m path between.
    The line between the centres is the start/stop line; the entry and exit lanes are
    3 m wide, tangent where the circles meet. 17 cones inside each inner circle (DD.4.3.1)
    and 13 outside each outer. Run (D.10.2.3): in perpendicular, two laps of the right
    circle, two of the left, out the same way. Staged 15 m from the starting line; stopped
    within 25 m past the finish.
  - EBS test (DI.2.2): a straight, laid like the acceleration track. The car accelerates to
    40 km/h within 20 m of where it's staged, then the remote stop is pressed and it must stop
    within 8.5 m. The plan holds 41 km/h on to the line's finish so the speed is there when
    the plant presses Stop; the plant's decision, not the track's.
  - Inspection (DO.1.3): the car on stands, going nowhere: a short line to stand on, no cones.
  - Autocross (DD.4.4): one lap of 200-500 m, straights at most 80 m, at least 3 m wide,
    turns down to a 9 m diameter. Staged with the front wheels 6 m behind the starting
    line; stopped within 30 m past the finish, on the track.

Spare cones (DD.1.2.1): a spare and a few loose cones lie beside the course, well off the
driven line and the cones, for perception to ignore. Role "spare"; they aren't course
cones, so the scorer doesn't count them.

Cone colours (DD.1.1): blue on the car's left, yellow on its right, small orange for the
entry and exit lanes, large orange before and after the start, finish and timing lines.
Cone positions are their centres. Small cones are 228 mm square at the base (DD.1.3.2).
"""
import math
import zlib
from dataclasses import dataclass, field

import numpy as np
from scipy.interpolate import splev, splprep

from kmslap.driving.paths import Path

SMALL_CONE_BASE = 0.228     # m, DD.1.3.2
LARGE_CONE_BASE = 0.285
BLUE, YELLOW, ORANGE, ORANGE_LARGE = "blue", "yellow", "orange", "orange_large"

ACCEL_LENGTH = 75.0         # m, start to finish (D.9.1.1)
ACCEL_WIDTH = 4.9           # m, between the cones' inner edges (D.9.1.2)
ACCEL_CONE_STEP = 6.0       # m, about (D.9.1.3)
ACCEL_STAGE = 0.30          # m, foremost part behind the starting line (DD.4.2.2)
ACCEL_STOP = 75.0           # m past the finish (DD.4.2.4)

SKIDPAD_CENTRES = 18.25     # m apart (D.10.1.1)
SKIDPAD_INNER = 15.25 / 2   # m, radii
SKIDPAD_OUTER = 21.25 / 2
SKIDPAD_LANE = 3.0          # m wide (D.10.1.3)
SKIDPAD_INNER_CONES = 17    # DD.4.3.1
SKIDPAD_OUTER_CONES = 13    # D.10.1.2
SKIDPAD_STAGE = 15.0        # m, foremost part from the starting line (DD.4.3.2)
SKIDPAD_STOP = 25.0         # m past the finish (DD.4.3.4)
SKIDPAD_CROSSOVER = 10.0    # m of line easing from one circle to the other (|x| < 5 m)

EBS_SPEED = 40 / 3.6         # m/s, reached within EBS_ACCEL_WITHIN (DI.2.2)
EBS_ACCEL_WITHIN = 20.0     # m from where the car's staged
EBS_STOP = 8.5              # m from where the remote stop is pressed
EBS_PLAN_SPEED = 41 / 3.6   # m/s, what the plan holds: a km/h over, for the follower's lag
EBS_RUN = 50.0              # m, the starting line to where the plan brakes

INSPECTION_LINE = 10.0      # m, the place the car stands on (DO.1.3)

AUTOX_LENGTH = (200.0, 500.0)   # m, a lap (DD.4.4.1)
AUTOX_MAX_STRAIGHT = 80.0       # m
AUTOX_MIN_WIDTH = 3.0           # m
AUTOX_MIN_RADIUS = 4.5          # m, the centreline: a 9 m turning diameter
AUTOX_STAGE = 6.0               # m, front wheels behind the starting line (DD.4.4.3)
AUTOX_STOP = 30.0               # m past the finish (DD.4.4.4)
STRAIGHT_K = 1 / 100.0          # 1/m: flatter than this counts as straight

SPARE_OFF_LINE = 3.0        # m, spares' centres beyond the track's edge from the driven line
SPARE_OFF_CONES = 2.5       # m, from any course cone
SPARE_NEAR = 12.0           # m, no further than this from the line
SPARE_LOOSE = 3             # cones lying about, beside the first


@dataclass
class Cone:
    x: float
    y: float
    color: str
    role: str = "course"    # course, lane (entry and exit), timing, spare (DD.1.2.1: not the course)


@dataclass
class TimingLine:
    """A line across the track: its two ends, and where along the driven line the car
    crosses it (each time, for skidpad's start/stop line)."""
    name: str
    a: tuple
    b: tuple
    s: list


@dataclass
class DvTrack:
    """A DV event's course: its cones, and the line the car drives (open, from where it's
    staged to where it must have stopped), with the track's width either side of it."""
    name: str
    kind: str                   # acceleration, ebs-test, inspection, skidpad, autocross
    line: Path
    w_left: np.ndarray
    w_right: np.ndarray
    cones: list[Cone]
    lines: list[TimingLine]
    s_finish: float             # along the line: the finish
    stop_within: float          # m past the finish the car must have stopped by
    note: str = ""
    lap: Path | None = field(default=None)  # autocross: the closed course itself
    s_ebs: float = -1.0         # ebs-test: along the line, where 40 km/h must have been reached

    def __post_init__(self):
        if not any(c.role == "spare" for c in self.cones):
            self.cones = self.cones + spare_cones(self)

    @property
    def s_stop(self) -> float:
        return self.s_finish + self.stop_within


def nose_ahead(car) -> float:
    """m from the car's centre of gravity (where the plant puts it) to its foremost part."""
    return (1 - car.front_weight) * car.wheelbase + car.overhang_front


def front_axle_ahead(car) -> float:
    return (1 - car.front_weight) * car.wheelbase


def spare_cones(t: DvTrack) -> list[Cone]:
    """The spares near a track (DD.1.2.1), the same for the same track: one cone and a few
    loose ones together elsewhere, beside the course, clear of the line and of its cones. A
    track with no course (inspection, on stands) has none."""
    if not t.cones:
        return []
    rng = np.random.default_rng(zlib.crc32(t.name.encode()))
    line = t.line
    edge = max(t.w_left.max(), t.w_right.max()) + SMALL_CONE_BASE / 2
    far = edge + SPARE_OFF_LINE
    course = np.array([(c.x, c.y) for c in t.cones])
    placed = []
    colors = [BLUE, YELLOW, ORANGE]

    def clear(x, y, extra=0.0):
        if np.hypot(line.x - x, line.y - y).min() < far + extra:
            return False
        if np.hypot(course[:, 0] - x, course[:, 1] - y).min() < SPARE_OFF_CONES + extra:
            return False
        return all(math.hypot(x - px, y - py) > 0.4 for px, py in placed)

    # Two spots beside the course, near the start first, anywhere along it if that's crowded
    anchors = []
    for tries in range(4000):
        i = int(rng.integers(0, len(line.x) if tries > 1000 else min(len(line.x), 60)))
        ang = rng.uniform(0, 2 * math.pi)
        r = far + rng.uniform(0.5, SPARE_NEAR)
        x, y = line.x[i] + r * math.cos(ang), line.y[i] + r * math.sin(ang)
        if clear(x, y, 0.5) and all(math.hypot(x - ax, y - ay) > 4.0 for ax, ay in anchors):
            anchors.append((x, y))
            if len(anchors) == 2:
                break
    if len(anchors) < 2:
        raise RuntimeError(f"no room for spare cones by {t.name}")
    out = [Cone(float(anchors[0][0]), float(anchors[0][1]), colors[int(rng.integers(0, 3))], "spare")]
    placed.append(anchors[0])
    for _ in range(SPARE_LOOSE):
        for _ in range(100):
            x, y = anchors[1][0] + rng.normal(0, 0.6), anchors[1][1] + rng.normal(0, 0.6)
            if clear(x, y):
                break
        else:
            continue
        out.append(Cone(float(x), float(y), colors[int(rng.integers(0, 3))], "spare"))
        placed.append((x, y))
    return out


def _normals(path: Path):
    return -np.sin(path.heading), np.cos(path.heading)


def _edge_cones(path: Path, offset: float, color: str, step: float, s0: float, s1: float,
                role: str = "course") -> list[Cone]:
    """Cones `offset` to the left (- right) of the line, about every `step` m from s0 to s1."""
    n = max(math.ceil((s1 - s0) / step), 1)
    nx, ny = _normals(path)
    out = []
    for s in np.linspace(s0, s1, n + 1):
        x = np.interp(s, path.s, path.x) + offset * np.interp(s, path.s, nx)
        y = np.interp(s, path.s, path.y) + offset * np.interp(s, path.s, ny)
        out.append(Cone(float(x), float(y), color, role))
    return out


def _timing_cones(x: float, y: float, heading: float, half_width: float) -> list[Cone]:
    """Large orange cones before and after a line across the track at (x, y)."""
    out = []
    cx, cy = math.cos(heading), math.sin(heading)
    nx, ny = -cy, cx
    for along in (-0.5, 0.5):
        for side in (-1, 1):
            out.append(Cone(x + along * cx + side * half_width * nx, y + along * cy + side * half_width * ny,
                            ORANGE_LARGE, "timing"))
    return out


def acceleration(car) -> DvTrack:
    """Along +x: the starting line at x = 0, the finish at 75 m, the exit lane to 150 m.
    The line starts where the car's staged."""
    half = ACCEL_WIDTH / 2 + SMALL_CONE_BASE / 2      # to the cone centres
    x0 = -ACCEL_STAGE - nose_ahead(car)
    end = ACCEL_LENGTH + ACCEL_STOP + 10.0
    line = Path.from_segments([("straight", end - x0)], start=(x0, 0.0), step=0.5)
    s_start, s_finish = -x0, ACCEL_LENGTH - x0
    cones = (_edge_cones(line, half, BLUE, ACCEL_CONE_STEP, s_start, s_finish)
             + _edge_cones(line, -half, YELLOW, ACCEL_CONE_STEP, s_start, s_finish)
             + _edge_cones(line, half, ORANGE, ACCEL_CONE_STEP, s_finish + ACCEL_CONE_STEP, s_finish + ACCEL_STOP,
                           "lane")
             + _edge_cones(line, -half, ORANGE, ACCEL_CONE_STEP, s_finish + ACCEL_CONE_STEP,
                           s_finish + ACCEL_STOP, "lane")
             + _timing_cones(0.0, 0.0, 0.0, half + 0.5) + _timing_cones(ACCEL_LENGTH, 0.0, 0.0, half + 0.5))
    n = len(line.s)
    return DvTrack("dv_acceleration", "acceleration", line, np.full(n, half), np.full(n, half), cones,
                   [TimingLine("start", (0.0, half), (0.0, -half), [s_start]),
                    TimingLine("finish", (ACCEL_LENGTH, half), (ACCEL_LENGTH, -half), [s_finish])],
                   s_finish, ACCEL_STOP, "FSAE D.9.1 and DV DD.4.2")


def ebs_test(car) -> DvTrack:
    """DI.2.2: along +x, staged as acceleration is (nose 0.30 m behind the starting line at x = 0).
    The car must reach 40 km/h within 20 m of where it's staged; the remote stop is pressed
    once it has, and it must stop within 8.5 m of that. The cones run on to where it can
    stop; s_finish is where the plan brakes to a stop of its own, were the Stop never pressed."""
    half = ACCEL_WIDTH / 2 + SMALL_CONE_BASE / 2
    x0 = -ACCEL_STAGE - nose_ahead(car)
    s_start = -x0
    s_finish = s_start + EBS_RUN
    line = Path.from_segments([("straight", s_finish + EBS_STOP + 10.0)], start=(x0, 0.0), step=0.5)
    cones = (_edge_cones(line, half, BLUE, ACCEL_CONE_STEP, s_start, s_finish + EBS_STOP)
             + _edge_cones(line, -half, YELLOW, ACCEL_CONE_STEP, s_start, s_finish + EBS_STOP)
             + _timing_cones(0.0, 0.0, 0.0, half + 0.5))
    n = len(line.s)
    return DvTrack("dv_ebs_test", "ebs-test", line, np.full(n, half), np.full(n, half), cones,
                   [TimingLine("start", (0.0, half), (0.0, -half), [s_start])],
                   s_finish, EBS_STOP, "DV DI.2.2, laid as FSAE D.9.1", s_ebs=EBS_ACCEL_WITHIN)


def inspection(car) -> DvTrack:
    """DO.1.3: the car stays where it's staged, on stands (wheels off the ground), and turns
    its drivetrain slowly and sweeps its steering. The track is the place: a short line along
    +x with no cones, and no finish or stop (the car goes nowhere)."""
    x0 = -ACCEL_STAGE - nose_ahead(car)
    line = Path.from_segments([("straight", INSPECTION_LINE)], start=(x0, 0.0), step=0.5)
    n = len(line.s)
    half = ACCEL_WIDTH / 2
    return DvTrack("dv_inspection", "inspection", line, np.full(n, half), np.full(n, half), [], [],
                   -1.0, 0.0, "DV DO.1.3")


def skidpad(car) -> DvTrack:
    """The figure of eight with its circles' centres at (0, +-9.125): they meet at the
    origin, where the start/stop line runs between the centres (x = 0). In along +x, two
    laps clockwise round the right circle (centre (0, -9.125)), two anticlockwise round
    the left, out along +x. From one circle to the other the line eases its curvature over
    SKIDPAD_CROSSOVER m: no car turns its steering from right lock to left at once."""
    r = (SKIDPAD_INNER + SKIDPAD_OUTER) / 2          # the driven circle, 9.125 m
    c = SKIDPAD_CENTRES / 2
    x0 = -SKIDPAD_STAGE - nose_ahead(car)
    out_len = SKIDPAD_STOP + 10.0
    # For |x| < a the line blends the two circles (a quintic smoothstep in x): they stay
    # exact outside it, and it crosses the start/stop line at the origin heading +x
    a = SKIDPAD_CROSSOVER / 2
    phi = math.asin(a / r)                            # where each circle is a from the y axis
    right = Path.from_segments([("straight", -x0), ("arc", r, -(720.0 - math.degrees(phi)))],
                               start=(x0, 0.0), step=0.25)
    bx = np.linspace(-a, a, int(2 * a / 0.25) + 1)
    u = (bx + a) / (2 * a)
    w = u ** 3 * (10 - 15 * u + 6 * u ** 2)
    sag = c - np.sqrt(r ** 2 - bx ** 2)               # each circle's distance off the x axis
    by = (2 * w - 1) * sag
    left = Path.from_segments([("arc", r, 720.0 - math.degrees(phi)), ("straight", out_len)],
                              start=(bx[-1], by[-1]), heading=phi, step=0.25)
    line = Path(np.concatenate([right.x, bx[1:], left.x[1:]]), np.concatenate([right.y, by[1:], left.y[1:]]))
    crossings = _crossings_of_y_axis(line)            # in, and the end of each lap
    s_finish = crossings[-1]

    cones = []
    # 17 inside each inner circle, 13 outside each outer. Coloured by the side they're on as
    # the car drives that circle: clockwise round the right one, its inner cones are on the
    # car's right (yellow), its outer on its left (blue); the other way round on the left
    for cy, inner, outer in ((-c, YELLOW, BLUE), (c, BLUE, YELLOW)):
        for a in np.linspace(0, 2 * math.pi, SKIDPAD_INNER_CONES, endpoint=False):
            cones.append(Cone(SKIDPAD_INNER * math.cos(a), cy + SKIDPAD_INNER * math.sin(a), inner))
        # The outer arc away from the middle, its ends clear of the 3 m lanes
        clear = SKIDPAD_LANE / 2 + SMALL_CONE_BASE
        sin_end = (c - clear) / SKIDPAD_OUTER
        end = math.asin(sin_end)
        if cy < 0:     # below the x axis: from the lane's left end round the bottom to its right
            arc = np.linspace(math.pi - end, 2 * math.pi + end, SKIDPAD_OUTER_CONES)
        else:          # above it: from the lane's right end over the top to its left
            arc = np.linspace(-end, math.pi + end, SKIDPAD_OUTER_CONES)
        for a in arc:
            cones.append(Cone(SKIDPAD_OUTER * math.cos(a), cy + SKIDPAD_OUTER * math.sin(a), outer))
    # The entry and exit lanes, small orange, 3 m wide, up to where the outer circles meet
    # their edges: closer in, the circles cross the lanes
    half = SKIDPAD_LANE / 2 + SMALL_CONE_BASE / 2
    x_lane = math.sqrt(SKIDPAD_OUTER ** 2 - (c - half) ** 2)
    entry = Path.from_segments([("straight", -x0 - x_lane)], start=(x0, 0.0), step=0.5)
    cones += _edge_cones(entry, half, ORANGE, 5.0, 0.0, entry.length, "lane")
    cones += _edge_cones(entry, -half, ORANGE, 5.0, 0.0, entry.length, "lane")
    exit_ = Path.from_segments([("straight", SKIDPAD_STOP)], start=(x_lane, 0.0), step=0.5)
    cones += _edge_cones(exit_, half, ORANGE, 5.0, 0.0, exit_.length, "lane")
    cones += _edge_cones(exit_, -half, ORANGE, 5.0, 0.0, exit_.length, "lane")
    # The start/stop line: large orange before and after it, at the lane's edges
    cones += _timing_cones(0.0, 0.0, 0.0, half + 0.3)

    n = len(line.s)
    w = np.full(n, SKIDPAD_LANE / 2)
    return DvTrack("dv_skidpad", "skidpad", line, w, w.copy(), cones,
                   [TimingLine("start/stop", (0.0, c), (0.0, -c), crossings)],
                   s_finish, SKIDPAD_STOP, "FSAE D.10.1-2 and DV DD.4.3")


def _crossings_of_y_axis(path: Path, near: float = 2.0) -> list[float]:
    """Where along `path` it crosses x = 0 heading +x within `near` m of the origin."""
    out = []
    for i in np.flatnonzero((path.x[:-1] < 0) & (path.x[1:] >= 0)):
        f = -path.x[i] / (path.x[i + 1] - path.x[i])
        if abs(path.y[i] + f * (path.y[i + 1] - path.y[i])) < near:
            out.append(float(path.s[i] + f * (path.s[i + 1] - path.s[i])))
    return out


def _closed_spline(px, py, step: float = 0.5, smooth: float = 0.0) -> Path:
    """A periodic spline near the points: within roughly `smooth` m of them (0: through)."""
    tck, _ = splprep([np.r_[px, px[0]], np.r_[py, py[0]]], s=len(px) * smooth ** 2, per=1)
    dense = np.linspace(0, 1, 4000, endpoint=False)
    xs, ys = splev(dense, tck)
    length = np.hypot(np.diff(xs, append=xs[0]), np.diff(ys, append=ys[0])).sum()
    u = np.linspace(0, 1, int(length / step), endpoint=False)
    xs, ys = splev(u, tck)
    return Path(np.asarray(xs), np.asarray(ys), closed=True)


def longest_straight(path: Path, k_straight: float = STRAIGHT_K) -> float:
    """m: the longest run of a closed path flatter than k_straight."""
    flat = np.abs(path.k) < k_straight
    if flat.all():
        return path.length
    ds = np.diff(path.s, append=path.length)
    # Start counting on a bend, so no straight is split by the loop's seam
    first_bend = int(np.argmin(flat))
    flat, ds = np.roll(flat, -first_bend), np.roll(ds, -first_bend)
    best = run = 0.0
    for f, d in zip(flat, ds):
        run = run + d if f else 0.0
        best = max(best, run)
    return best


def min_clearance(path: Path, half_width: float, skip: float = 15.0) -> float:
    """m: how close any two parts of the course come, edge to edge, ignoring points within
    `skip` m of each other along it. Negative: the course crosses or overlaps itself."""
    x, y, s, L = path.x, path.y, path.s, path.length
    best = math.inf
    for i in range(0, len(s), 4):
        d = np.hypot(x - x[i], y - y[i])
        along = np.abs(s - s[i])
        along = np.minimum(along, L - along)
        far = along > skip
        if far.any():
            best = min(best, float(d[far].min()) - 2 * half_width)
    return best


def autocross(car, seed: int, width: float = 3.5) -> DvTrack:
    """A generated course within DD.4.4.1, the same for the same seed: a loop through
    random control points round a rough circle, kept only if it's 200-500 m, no straight
    is over 80 m, no turn is tighter than a 9 m diameter, and no two parts come within 3 m
    of each other. One lap from the starting line, then 30 m to stop in."""
    if width < AUTOX_MIN_WIDTH:
        raise ValueError(f"autocross courses are at least {AUTOX_MIN_WIDTH} m wide (DD.4.4.1)")
    rng = np.random.default_rng(seed)
    theta = np.linspace(0, 2 * math.pi, 1500, endpoint=False)
    for _ in range(2000):
        # The shape: its radius round the centre a sum of a few harmonics, so lobes and bays
        # (the bends, hairpins and chicanes DD.4.4.1 b asks for) and no cusps
        r = np.ones_like(theta)
        for k in range(2, 8):
            r += rng.uniform(0, 0.45 / math.sqrt(k - 1)) * np.cos(k * theta + rng.uniform(0, 2 * math.pi))
        if r.min() < 0.25:
            continue
        unit = Path(r * np.cos(theta), r * np.sin(theta), closed=True)
        # ...then its size: scaling divides its curvature, so as small as the tightest turn
        # (a 9 m diameter) and the lap's length (200-500 m) allow, give or take
        lo = max(AUTOX_MIN_RADIUS * np.abs(unit.k).max(), (AUTOX_LENGTH[0] + 20) / unit.length)
        hi = (AUTOX_LENGTH[1] - 20) / unit.length
        if lo > hi:
            continue
        scale = rng.uniform(lo, min(hi, lo * 1.4))
        loop = _closed_spline(scale * unit.x[::10], scale * unit.y[::10])
        if np.abs(loop.k).max() > 1 / AUTOX_MIN_RADIUS or not AUTOX_LENGTH[0] <= loop.length <= AUTOX_LENGTH[1]:
            continue
        if longest_straight(loop) > AUTOX_MAX_STRAIGHT:
            continue
        if min_clearance(loop, width / 2) < 3.0:
            continue
        break
    else:
        raise RuntimeError(f"no course within the rules from seed {seed}")

    # Anticlockwise, so the left (blue) side is the inside; start on the flattest stretch
    if np.sum(loop.k) < 0:
        loop = Path(loop.x[::-1], loop.y[::-1], closed=True)
    flat = np.convolve(np.abs(np.r_[loop.k, loop.k[:40]]), np.ones(40), "valid")[:len(loop.k)]
    i0 = int(np.argmin(flat))
    loop = Path(np.roll(loop.x, -i0), np.roll(loop.y, -i0), closed=True)
    # Shift so the starting line is at the origin, heading +x
    h0 = loop.heading[0]
    c, s_ = math.cos(-h0), math.sin(-h0)
    dx, dy = loop.x - loop.x[0], loop.y - loop.y[0]
    loop = Path(dx * c - dy * s_, dx * s_ + dy * c, closed=True)

    # The driven line: from the staging point (the front wheels 6 m behind the line), the lap,
    # then on round for the stop
    back = AUTOX_STAGE + front_axle_ahead(car)
    L = loop.length
    s_line = np.arange(L - back, L + L + AUTOX_STOP + 10.0, 0.5)
    xs = np.interp(s_line % L, loop.s, loop.x, period=L)
    ys = np.interp(s_line % L, loop.s, loop.y, period=L)
    line = Path(xs, ys)
    s_start = back
    s_finish = back + L

    half = width / 2 + SMALL_CONE_BASE / 2
    cones = []
    # Cones along each edge, closer in the bends: about 5 m apart on a straight, 2.5 m in
    # the tightest turns
    nx, ny = _normals(loop)
    for side, color in ((1, BLUE), (-1, YELLOW)):
        s = 0.0
        while s < L - 1.0:
            k = abs(np.interp(s, loop.s, loop.k, period=L))
            s_here = s
            x = np.interp(s_here, loop.s, loop.x, period=L) + side * half * np.interp(s_here, loop.s, nx, period=L)
            y = np.interp(s_here, loop.s, loop.y, period=L) + side * half * np.interp(s_here, loop.s, ny, period=L)
            cones.append(Cone(float(x), float(y), color))
            s += float(np.clip(5.0 - 2.5 * k * AUTOX_MIN_RADIUS, 2.5, 5.0))
    cones += _timing_cones(0.0, 0.0, 0.0, half + 0.3)

    n = len(line.s)
    w = np.full(n, width / 2)
    return DvTrack(f"dv_autocross_{seed}", "autocross", line, w, w.copy(), cones,
                   [TimingLine("start/finish", (0.0, half), (0.0, -half), [s_start, s_finish])],
                   s_finish, AUTOX_STOP, f"generated within DV DD.4.4.1, seed {seed}", lap=loop)
