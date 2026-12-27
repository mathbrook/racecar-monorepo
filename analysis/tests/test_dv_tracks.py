"""The FSAE Driverless tracks (kmslap/events/dv_tracks.py) against the rules they're built
to: each test names its rule."""
import math

import numpy as np
import pytest

from kmslap.car.drivetrain import variant
from kmslap.events import dv_tracks as D

CAR = variant("rwd_emrax")


def cones(t, color=None, role=None):
    """The course's cones (not the spares, DD.1.2.1, unless asked for)."""
    return np.array([(c.x, c.y) for c in t.cones
                     if (color is None or c.color == color) and (c.role == role if role else c.role != "spare")])


def point_at(t, s):
    return np.interp(s, t.line.s, t.line.x), np.interp(s, t.line.s, t.line.y)


def test_acceleration_layout_D_9_1():
    t = D.acceleration(CAR)
    start, finish = t.lines
    assert finish.s[0] - start.s[0] == pytest.approx(D.ACCEL_LENGTH, abs=0.01)     # D.9.1.1
    blue, yellow = cones(t, D.BLUE), cones(t, D.YELLOW)
    # D.9.1.2: at least 4.9 m between the cones' inner edges; blue on the left
    gap = blue[:, 1].min() - yellow[:, 1].max() - D.SMALL_CONE_BASE
    assert gap >= D.ACCEL_WIDTH - 1e-9
    assert (blue[:, 1] > 0).all() and (yellow[:, 1] < 0).all()
    # D.9.1.3: about every 6 m
    assert np.diff(np.sort(blue[:, 0])).max() <= D.ACCEL_CONE_STEP
    # DD.4.2.2: the car's nose 0.30 m behind the starting line
    assert t.line.x[0] + D.nose_ahead(CAR) == pytest.approx(-D.ACCEL_STAGE)
    # DD.4.2.4: an exit lane (orange) for the 75 m stop, and the line runs past it
    lane = cones(t, D.ORANGE, "lane")
    assert lane[:, 0].max() >= D.ACCEL_LENGTH + D.ACCEL_STOP - D.ACCEL_CONE_STEP
    assert t.s_stop < t.line.length
    # DD.1.1 d: large orange before and after both lines
    timing = cones(t, D.ORANGE_LARGE)
    for x in (0.0, D.ACCEL_LENGTH):
        assert (np.abs(timing[:, 0] - x - 0.5) < 1e-9).sum() == 2
        assert (np.abs(timing[:, 0] - x + 0.5) < 1e-9).sum() == 2


def test_skidpad_layout_D_10_1():
    t = D.skidpad(CAR)
    c = D.SKIDPAD_CENTRES / 2
    for cy, inner_color in ((-c, D.YELLOW), (c, D.BLUE)):
        inner = cones(t, inner_color)
        inner = inner[np.abs(np.hypot(inner[:, 0], inner[:, 1] - cy) - D.SKIDPAD_INNER) < 1e-9]
        assert len(inner) == D.SKIDPAD_INNER_CONES                                   # DD.4.3.1
        outer_color = D.BLUE if inner_color == D.YELLOW else D.YELLOW
        outer = cones(t, outer_color)
        outer = outer[np.abs(np.hypot(outer[:, 0], outer[:, 1] - cy) - D.SKIDPAD_OUTER) < 1e-9]
        assert len(outer) == D.SKIDPAD_OUTER_CONES                                   # D.10.1.2
        # ...on the far side, clear of the 3 m lanes through the middle
        assert (np.abs(outer[:, 1]) >= D.SKIDPAD_LANE / 2).all()
    # The driven line: in along +x, and every point on one of the two circles or a lane, but
    # where it eases between the circles at the crossover
    x, y = t.line.x, t.line.y
    on_right = np.abs(np.hypot(x, y + c) - (D.SKIDPAD_INNER + D.SKIDPAD_OUTER) / 2) < 0.05
    on_left = np.abs(np.hypot(x, y - c) - (D.SKIDPAD_INNER + D.SKIDPAD_OUTER) / 2) < 0.05
    on_lane = np.abs(y) < 0.05
    crossing = np.hypot(x, y) < D.SKIDPAD_CROSSOVER / 2
    assert (on_right | on_left | on_lane | crossing).all()
    # D.10.1.3: the lanes run up to the outer circles, not across them; every cone is clear
    # of the driven line by about half the 3 m lane, so a car driving it hits none
    xy = cones(t)
    gaps = np.hypot(xy[:, None, 0] - x[None, :], xy[:, None, 1] - y[None, :]).min(axis=1)
    assert gaps.min() >= D.SKIDPAD_LANE / 2 - 0.1


def test_skidpad_runs_right_twice_then_left_twice_D_10_2_3():
    t = D.skidpad(CAR)
    (line,) = t.lines
    assert len(line.s) == 5                     # in, and the end of each of four laps
    lap = 2 * math.pi * 9.125
    assert np.diff(line.s) == pytest.approx([lap] * 4, abs=0.5)
    for i, turn in enumerate((-1, -1, 1, 1)):  # right (clockwise) twice, then left
        mid = (line.s[i] + line.s[i + 1]) / 2
        k = np.interp(mid, t.line.s, t.line.k)
        assert np.sign(k) == turn
        # each lap comes back through the start/stop line at the origin
        assert np.hypot(*point_at(t, line.s[i + 1])) < 0.2
    # Out the way it came in (D.10.2.3 f), stopping inside 25 m (DD.4.3.4)
    assert math.remainder(t.line.heading[-1], 2 * math.pi) == pytest.approx(0, abs=0.05)
    assert t.stop_within == D.SKIDPAD_STOP
    # DD.4.3.2: the nose 15 m from the starting line
    assert t.line.x[0] + D.nose_ahead(CAR) == pytest.approx(-D.SKIDPAD_STAGE)


def test_skidpad_crossover_eases_from_circle_to_circle():
    # Right round one circle to left round the other, the steering never has to jump: the
    # curvature changes smoothly, no faster than a 2/r swing over 1.5 m (at once, before), and tightens
    # past the circle's by at most half (staying on both circles, it has to, a little)
    t = D.skidpad(CAR)
    r = (D.SKIDPAD_INNER + D.SKIDPAD_OUTER) / 2
    (line,) = t.lines
    turning = (t.line.s > line.s[0] + 1) & (t.line.s < line.s[-1] - 1)  # not the lanes' ends
    dk_ds = np.abs(np.diff(t.line.k)) / np.diff(t.line.s)
    assert dk_ds[turning[1:]].max() <= (2 / r) / 1.5
    assert np.abs(t.line.k[turning]).max() <= 1.5 / r
    # ...and the crossover is where the laps cross the start/stop line
    i = np.searchsorted(t.line.s, line.s[2])
    assert t.line.k[i] == pytest.approx(0, abs=0.01)


@pytest.mark.parametrize("seed", [1, 2, 3, 7, 11])
def test_autocross_courses_keep_to_DD_4_4_1(seed):
    t = D.autocross(CAR, seed)
    lap = t.lap
    assert D.AUTOX_LENGTH[0] <= lap.length <= D.AUTOX_LENGTH[1]                  # e
    assert D.longest_straight(lap) <= D.AUTOX_MAX_STRAIGHT                        # a
    assert (t.w_left + t.w_right).min() >= D.AUTOX_MIN_WIDTH                     # c
    assert np.abs(lap.k).max() <= 1 / D.AUTOX_MIN_RADIUS                         # d
    assert D.min_clearance(lap, t.w_left[0]) >= 3.0                               # no overlap
    # DD.4.4.3: the front wheels 6 m behind the line; the lap starts at it
    start, finish = t.lines[0].s
    assert start == pytest.approx(D.AUTOX_STAGE + D.front_axle_ahead(CAR), abs=0.5)
    assert finish - start == pytest.approx(lap.length, rel=0.01)
    assert t.s_stop < t.line.length                                              # DD.4.4.4


def test_autocross_cones_blue_left_yellow_right_DD_1_1():
    t = D.autocross(CAR, 3)
    lap = t.lap
    nx, ny = -np.sin(lap.heading), np.cos(lap.heading)
    for c in t.cones:
        if c.color not in (D.BLUE, D.YELLOW):
            continue
        i = int(np.argmin(np.hypot(lap.x - c.x, lap.y - c.y)))
        left = (c.x - lap.x[i]) * nx[i] + (c.y - lap.y[i]) * ny[i] > 0
        assert left == (c.color == D.BLUE)
    # ...no more than 5 m apart along each side
    blue = cones(t, D.BLUE)
    gaps = np.hypot(*np.diff(np.r_[blue, blue[:1]], axis=0).T)
    assert gaps.max() <= 5.5


def test_autocross_is_the_same_for_the_same_seed():
    a, b = D.autocross(CAR, 5), D.autocross(CAR, 5)
    assert np.array_equal(a.line.x, b.line.x)
    assert D.autocross(CAR, 6).lap.length != a.lap.length


def test_autocross_narrower_than_the_rules_is_refused():
    with pytest.raises(ValueError):
        D.autocross(CAR, 1, width=2.5)


def test_dv_plans_feedforward_is_the_steady_state_car():
    # The DV plans' feedforward: kinematic when slow; at small slip the single-track model
    # (Milliken, RCVD ch. 5): steer L k + K_us a_y, body slip lr k - a_r, the rear tires
    # making their share of m a_y. At speed the body slip falls well below lr k
    from kmslap.driving.follower import cornering_stiffness, steady_state_feedforward
    L, lr = CAR.wheelbase, CAR.front_weight * CAR.wheelbase
    k, v = np.array([1 / 50.0, 1 / 50.0, 1 / 9.125]), np.array([0.1, 5.0, 10.0])
    steer, beta, yaw = steady_state_feedforward(CAR, k, v)
    assert steer[0] == pytest.approx(L * k[0], rel=1e-3)
    assert beta[0] == pytest.approx(lr * k[0], rel=1e-3)
    cf, cr = cornering_stiffness(CAR, v=v[1])
    a_y = v[1] ** 2 * k[1]
    k_us = CAR.mass / L * (lr / (2 * cf) - (L - lr) / (2 * cr))
    assert steer[1] == pytest.approx(L * k[1] + k_us * a_y, abs=1e-3 * L * k[1])
    assert beta[1] == pytest.approx(lr * k[1] - CAR.mass * a_y * (L - lr) / L / (2 * cr), rel=0.05)
    assert beta[2] < 0.5 * lr * k[2]                        # skidpad, 1.1 g
    assert np.allclose(yaw, v * k)
    # ...and the same the other way round
    assert steady_state_feedforward(CAR, -k, v)[1] == pytest.approx(-beta)


@pytest.mark.parametrize("make", [D.acceleration, D.skidpad, lambda car: D.autocross(car, 1)])
def test_spare_cones_beside_the_course_DD_1_2_1(make):
    t = make(CAR)
    spares = cones(t, role="spare")
    course = np.array([(c.x, c.y) for c in t.cones if c.role != "spare"])
    assert len(spares) >= 2
    # Not the course: well outside the track's edges from the driven line, and off its cones
    edge = max(t.w_left.max(), t.w_right.max())
    for x, y in spares:
        assert np.hypot(t.line.x - x, t.line.y - y).min() > edge + D.SMALL_CONE_BASE + 1.0
        assert np.hypot(course[:, 0] - x, course[:, 1] - y).min() >= D.SPARE_OFF_CONES
    # ...in the usual colours, and the same every time
    assert {c.color for c in t.cones if c.role == "spare"} <= {D.BLUE, D.YELLOW, D.ORANGE}
    assert (cones(make(CAR), role="spare") == spares).all()


def test_spare_cones_add_nothing_to_the_course_DD_1_2_1():
    t = D.acceleration(CAR)
    assert len(cones(t, D.ORANGE_LARGE)) == 8
    assert all(c.role != "spare" for c in t.cones if c.color == D.ORANGE_LARGE)


def test_ebs_test_layout_DI_2_2():
    t = D.ebs_test(CAR)
    assert t.kind == "ebs-test"
    # DI.2.2: 40 km/h within 20 m, then the remote stop; stopped within 8.5 m of it
    assert D.EBS_SPEED == pytest.approx(40 / 3.6)
    assert t.s_ebs == D.EBS_ACCEL_WITHIN == 20.0
    assert t.stop_within == D.EBS_STOP == 8.5
    # The plan holds a little over 40 km/h, so the car has it when the stop's pressed
    assert D.EBS_PLAN_SPEED > D.EBS_SPEED
    # Staged as acceleration is (DD.4.2.2), on a straight along +x
    assert t.line.x[0] + D.nose_ahead(CAR) == pytest.approx(-D.ACCEL_STAGE)
    assert np.allclose(t.line.y, 0)
    # Room to hold the speed past the 20 m, and the cones run on to where the stop ends
    assert t.s_finish > t.s_ebs + 10
    assert t.line.length > t.s_stop
    blue, yellow = cones(t, D.BLUE), cones(t, D.YELLOW)
    assert blue[:, 0].max() >= t.s_stop + t.line.x[0] - D.ACCEL_CONE_STEP
    assert blue[:, 1].min() - yellow[:, 1].max() - D.SMALL_CONE_BASE >= D.ACCEL_WIDTH - 1e-9   # as D.9.1.2


def test_ebs_test_plan_holds_40_kmh_after_reaching_it_in_20_m():
    # DI.2.2: the plan is quasi-steady with the car's accel limit: 40 km/h inside 20 m, held to
    # where it brakes
    import json
    import tempfile
    from pathlib import Path

    from kmslap.car.export_plant import write_dv
    with tempfile.TemporaryDirectory() as d:
        write_dv([], "rwd_emrax", 0.7, Path(d))
        plan = np.genfromtxt(Path(d) / "plans" / "dv_ebs_test_rwd_emrax.csv", delimiter=",", names=True)
        track = json.loads((Path(d) / "tracks" / "dv_ebs_test.json").read_text())
    assert track["s_ebs_m"] == 20.0 and track["ebs_speed_ms"] == pytest.approx(40 / 3.6)
    s, v = plan["s"], plan["v"]
    assert np.interp(track["s_ebs_m"], s, v) >= D.EBS_SPEED
    assert v.max() == pytest.approx(D.EBS_PLAN_SPEED, abs=0.01)


def test_inspection_goes_nowhere_DO_1_3():
    # DO.1.3: wheels off the ground, drivetrain and steering exercised: a place to stand, with
    # no course, and no finish or stop to reach
    t = D.inspection(CAR)
    assert t.kind == "inspection"
    assert t.cones == [] and t.lines == []
    assert t.s_finish < 0 and t.stop_within == 0
    assert np.allclose(t.line.y, 0) and t.line.length >= D.INSPECTION_LINE - 1e-9
    assert t.line.x[0] + D.nose_ahead(CAR) == pytest.approx(-D.ACCEL_STAGE)     # staged as acceleration is


def test_combined_speed_profile_leaves_corners_to_cornering():
    # #499's fast plans: hard acceleration and braking only where the car isn't cornering hard
    # (a friction ellipse), never faster than the separate limits, the same on a straight
    from kmslap.driving.paths import speed_profile
    line = D.autocross(CAR, 1).line
    a_lat, a_long, brake = 12.0, 10.0, 11.0
    plain = speed_profile(line, a_lat, a_long, brake, v_start=0.0)
    both = speed_profile(line, a_lat, a_long, brake, v_start=0.0, combined=True)
    assert np.all(both <= plain + 1e-9)
    # Each step within the ellipse: accelerating against its start's lateral load, braking the tighter end's
    ay = both ** 2 * np.abs(line.k)
    ax = np.diff(both ** 2) / (2 * np.diff(line.s))
    ay_step = np.where(ax > 0, ay[:-1], np.maximum(ay[:-1], ay[1:]))
    ellipse = (ax / np.where(ax > 0, a_long, brake)) ** 2 + (ay_step / a_lat) ** 2
    assert ellipse.max() <= 1 + 1e-9
    acc = D.acceleration(CAR).line
    straight = speed_profile(acc, a_lat, a_long, brake, v_start=0.0)
    assert np.allclose(straight, speed_profile(acc, a_lat, a_long, brake, v_start=0.0, combined=True))


def test_combined_speed_profile_holds_an_arcs_steady_speed():
    # #532: no slower than the ellipse needs. On a constant-radius arc the profile is the steady
    # state sqrt(a_lat R), the whole arc, braked into from the straight before it
    from kmslap.driving.paths import Path, speed_profile
    a_lat, a_long, brake, radius = 12.0, 10.0, 11.0, 30.0
    line = Path.from_segments([("straight", 60.0), ("arc", radius, 180.0), ("straight", 60.0)])
    v = speed_profile(line, a_lat, a_long, brake, combined=True)
    arc = (line.s > 61.0) & (line.s < 60.0 + math.pi * radius - 1.0)
    assert np.allclose(v[arc], math.sqrt(a_lat * radius), rtol=1e-5)    # the chords' curvature


def test_combined_speed_profile_brakes_on_a_curve_as_late_as_the_ellipse_allows():
    # #532: a long gentle arc into a hairpin. Braking on the arc trades lateral for longitudinal
    # grip: with w = v^2 k / a_lat, d(arcsin w)/ds = -2 a_brake k / a_lat, so from the arc's steady
    # speed (w = 1) down to the hairpin's takes (pi/2 - arcsin w_end) a_lat / (2 a_brake k). The
    # braking pass used to read each point's lateral load at its forward-pass speed (the limit),
    # allowed no braking on the arc, and took the whole arc at the hairpin's speed
    from kmslap.driving.paths import Path, speed_profile
    a_lat, a_long, brake, big, small = 12.0, 10.0, 11.0, 40.0, 6.0
    line = Path.from_segments([("arc", big, 120.0), ("arc", small, 150.0)], step=0.05)
    v = speed_profile(line, a_lat, a_long, brake, combined=True)
    s_hairpin = big * math.radians(120.0)
    k = 1.0 / big
    w_end = (a_lat * small) * k / a_lat
    distance = (math.pi / 2 - math.asin(w_end)) * a_lat / (2 * brake * k)
    steady = math.sqrt(a_lat * big)
    on_arc = (line.s > 0.5) & (line.s < s_hairpin - 0.5)    # the ends' one-sided curvature aside
    assert np.allclose(v[on_arc & (line.s < s_hairpin - distance - 1.0)], steady, rtol=1e-5)
    # Along the braking zone, the analytic curve (within the hairpin's curvature blend, a step or two)
    zone = on_arc & (line.s > s_hairpin - distance + 1.0)
    w = np.sin(math.asin(w_end) + 2 * brake * k / a_lat * (s_hairpin - line.s[zone]))
    assert np.allclose(v[zone], np.sqrt(w * a_lat / k), rtol=0.02)
