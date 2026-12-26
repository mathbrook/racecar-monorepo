"""kmslap.suspension: the kinematics against hand-checkable linkages (a parallelogram has no
camber gain, the planar roll-centre and side-view constructions, a rocker's motion
ratio), and the committed hardpoints file: its schema, its static pose, its targets and
its packaging inside the 10-inch wheel."""
import math
import tomllib

import numpy as np
import pytest

from kmslap.suspension import geometry as g
from kmslap.suspension import hardpoints, packaging

R = 200.0


def planar(lbj, ubj, lca_in, uca_in, slopes=(0.0, 0.0), rod_d=200.0, a=50.0, b=50.0, half_track=600.0):
    """A corner with no caster, KPI from the joints, pivot axes along x (tilted in side
    view by `slopes`), the tie rod level with the wheel centre and parallel to the arms'
    mean, a vertical pushrod on the lower arm `rod_d` from its axis and a rocker with
    arms a (pushrod, horizontal) and b (spring, vertical)."""
    lbj, ubj = np.array([0.0, *lbj]), np.array([0.0, *ubj])
    pts = {
        "lca_f": np.array([100.0, lca_in[0], lca_in[1] + 100 * slopes[0]]),
        "lca_r": np.array([-100.0, lca_in[0], lca_in[1] - 100 * slopes[0]]),
        "uca_f": np.array([100.0, uca_in[0], uca_in[1] + 100 * slopes[1]]),
        "uca_r": np.array([-100.0, uca_in[0], uca_in[1] - 100 * slopes[1]]),
        "lca_o": lbj, "uca_o": ubj, "wc": np.array([0.0, half_track, R]),
    }
    t = (R - lbj[2]) / (ubj[2] - lbj[2])
    pts["tr_o"] = np.array([-70.0, lbj[1] + t * (ubj[1] - lbj[1]), R])
    tin = np.array([lca_in[0] + t * (uca_in[0] - lca_in[0]), lca_in[1] + t * (uca_in[1] - lca_in[1])])
    pts["tr_i"] = np.array([-70.0, *tin])
    # pushrod: vertical from the lower arm (level, from y = lca_in[0]) at rod_d
    y_rod = lca_in[0] + rod_d
    pts["rod_o"] = np.array([0.0, y_rod, lca_in[1]])
    pts["rod_i"] = np.array([0.0, y_rod, 500.0])
    pts["rocker_pivot"] = np.array([0.0, y_rod - a, 500.0])
    pts["spring_rocker"] = pts["rocker_pivot"] + [0.0, 0.0, b]
    pts["spring_chassis"] = pts["spring_rocker"] + [0.0, -200.0, 0.0]
    return g.Corner("test", pts, g.EY, R, rod_on="lca", rocker_axis=g.EX)


def parallelogram(**kw):
    return planar((600.0, 100.0), (600.0, 300.0), (200.0, 100.0), (200.0, 300.0), **kw)


def test_static_pose_is_the_design():
    c = parallelogram()
    s = g.solve(c)
    for k in ("uca_o", "lca_o", "tr_o", "wc", "rod_i", "spring_rocker"):
        assert np.allclose(s.pts[k], c.p[k], atol=1e-6)
    assert abs(s.pts["cp"][2]) < 1e-8 and s.rocker == pytest.approx(0.0, abs=1e-9)


def test_parallel_equal_arms_have_no_camber_gain_and_no_ic():
    c = parallelogram()
    cambers = [g.camber(g.solve(c, heave=-b).axis) for b in (-30, -10, 10, 30)]
    assert np.allclose(cambers, 0.0, atol=1e-6)
    m = g.measure(c, g.solve(c))
    assert m.fvic is None and m.fvsa == math.inf
    assert abs(m.bump_steer) < 1e-6


def _line_intersection(p1, p2, q1, q2):
    d1, d2 = p2 - p1, q2 - q1
    t = np.linalg.solve(np.column_stack([d1, -d2]), q1 - p1)[0]
    return p1 + t * d1


def test_roll_centre_matches_the_front_view_construction():
    lbj, ubj, li, ui = (580.0, 100.0), (560.0, 300.0), (200.0, 120.0), (250.0, 260.0)
    c = planar(lbj, ubj, li, ui)
    ic = _line_intersection(*map(np.array, (lbj, li, ubj, ui)))
    s = g.solve(c)
    cp = s.pts["cp"][1:]
    rc_expected = _line_intersection(cp, ic, np.array([0.0, 0.0]), np.array([0.0, 1.0]))
    rc, m, _ = g.roll_centre(c)
    assert m.fvic[1:] == pytest.approx(ic, abs=0.05)
    assert rc[0] == pytest.approx(0.0, abs=1e-6)
    assert rc[1] == pytest.approx(rc_expected[1], abs=0.05)
    # the wheel turns about the IC: camber changes 1/FVSA rad per mm of bump
    assert math.radians(-m.camber_gain) == pytest.approx(1 / (cp[0] - ic[0]), rel=2e-3)


def test_side_view_ic_and_jacking_ratio():
    """Pivot axes tilted so their side views meet 2000 mm behind and 150 mm up: the
    contact patch moves forward 150/2000 mm per mm of bump."""
    c = parallelogram(slopes=(-50 / 2000, 150 / 2000))
    m = g.measure(c, g.solve(c))
    assert m.svic[0] == pytest.approx(-2000.0, rel=5e-3)
    assert m.svic[2] == pytest.approx(150.0, rel=5e-3)
    assert m.jacking == pytest.approx(150 / 2000, rel=5e-3)


def test_rocker_motion_ratio():
    """Parallelogram: the wheel moves as the lower ball joint; the rod moves d/L of it,
    the rocker multiplies by b/a."""
    c = parallelogram(rod_d=200.0, a=50.0, b=60.0)
    m = g.measure(c, g.solve(c))
    assert m.motion_ratio == pytest.approx(200 / 400 * 60 / 50, rel=2e-3)


def test_kingpin_measures():
    """No caster, joints stacked 20 mm apart laterally over 200 mm: KPI atan(0.1),
    scrub from the axis' ground point."""
    c = planar((580.0, 100.0), (560.0, 300.0), (200.0, 100.0), (200.0, 300.0))
    kpi, caster, scrub, trail, _gp = g.kingpin(g.solve(c))
    assert kpi == pytest.approx(math.degrees(math.atan(0.1)), abs=1e-6)
    assert caster == pytest.approx(0.0, abs=1e-6) and trail == pytest.approx(0.0, abs=1e-6)
    assert scrub == pytest.approx(600 - (580 + 100 * 0.1), abs=1e-6)


def test_roll_mirrors():
    c = planar((580.0, 100.0), (560.0, 300.0), (200.0, 120.0), (250.0, 260.0))
    r = g.sweep_roll(c, [-2.0, 0.0, 2.0])
    assert r["camber_left"][0] == pytest.approx(r["camber_right"][2], abs=1e-6)
    assert r["rc_y"][1] == pytest.approx(0.0, abs=1e-6)
    assert r["rc_y"][0] == pytest.approx(-r["rc_y"][2], abs=1e-6)


# --- the committed design --------------------------------------------------------------
HP = hardpoints.load()
TOML = tomllib.loads(hardpoints.PATH.read_text())


def test_hardpoints_file_schema_and_static_pose():
    assert TOML["schema"] == hardpoints.SCHEMA and TOML["units"] == "mm"
    for name in ("front", "rear"):
        assert set(TOML[name]["points"]) == set(g.POINTS)
        assert set(TOML[name]["chassis_points"]) <= set(g.POINTS)
        s = g.solve(HP[name])
        assert abs(s.pts["cp"][2]) < 1e-6
        assert s.pts["cp"][1] == pytest.approx(TOML[name]["half_track"], abs=0.05)
    assert TOML["rear"]["x_axle"] == pytest.approx(-TOML["wheelbase"])


def test_hardpoints_meet_their_measured_table():
    for name in ("front", "rear"):
        rc, m, _ = g.roll_centre(HP[name])
        t = TOML[name]["measured"]
        assert rc[1] == pytest.approx(t["rc_height"], abs=0.1)
        for k in ("kpi", "caster", "camber", "toe"):
            assert getattr(m, k) == pytest.approx(t[k], abs=0.01)
        assert m.scrub == pytest.approx(t["scrub"], abs=0.1)
        assert m.jacking == pytest.approx(t["jacking"], abs=1e-3)
        assert m.motion_ratio == pytest.approx(t["motion_ratio"], abs=2e-3)
        assert abs(t["bump_steer_per_25mm"]) < 0.01            # deg toe per 25 mm
        assert abs(m.scrub) < 15 and 4 <= m.kpi <= 8


def test_design_fits_the_10_inch_wheel():
    """DTI F-MOT: every link and joint clears the rim, tyre, motor, gearbox, disc and
    caliper over +-30 mm of bump and +-21 mm of rack (26 deg inner lock)."""
    w, h = packaging.Wheel(), packaging.hub_drive("dti")
    for name, racks in (("front", (-21.5, 0.0, 21.5)), ("rear", (0.0,))):
        res = packaging.check(HP[name], w, h, 0.0, racks=racks)
        worst = min(res.items(), key=lambda kv: kv[1][0])
        assert worst[1][0] > 0, worst


def test_rev2_package():
    """tq #504: the hardpoints are for wheelbase 1535 and tracks 1200 / 1200; each axle's
    upper and lower pickups share their two stations (the frame's verticals) and the rocker
    sits between the legs."""
    assert TOML["wheelbase"] == pytest.approx(1535.0)
    for name in ("front", "rear"):
        t = TOML[name]
        assert t["half_track"] == pytest.approx(600.0, abs=0.05)
        pts = t["points"]
        assert pts["lca_f"][0] == pytest.approx(pts["uca_f"][0]) and pts["lca_r"][0] == pytest.approx(pts["uca_r"][0])
        assert pts["uca_r"][0] < pts["rocker_pivot"][0] < pts["uca_f"][0]
