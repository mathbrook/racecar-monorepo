"""The trackdrive plan (kmslap export-trackdrive, #537): ac18's centreline as a loop at the
conservative DV plans' limits, with a flying lap's speeds over the line."""

import json

import numpy as np

from kmslap.car.export_trackdrive import periodic_speed_profile, write_trackdrive
from kmslap.driving.paths import Path


def test_a_loops_speeds_carry_over_the_line():
    # A circle with a hairpin at the start: the profile must brake for it at the end of the lap,
    # not launch from the line as an open line's would
    th = np.linspace(0, 2 * np.pi, 400, endpoint=False)
    r = 40 - 30 * np.exp(-((np.angle(np.exp(1j * th))) / 0.2) ** 2)
    loop = Path(r * np.cos(th), r * np.sin(th), closed=True)
    v = periodic_speed_profile(loop, 8.0, 6.0, 9.6)
    # The same loop started half a lap on: the same speeds at the same places, so where the line is
    # doesn't change them (an open line's profile would start from 0 and end flat out)
    half = len(th) // 2
    turned = Path(np.roll(loop.x, -half), np.roll(loop.y, -half), closed=True)
    assert np.allclose(np.roll(periodic_speed_profile(turned, 8.0, 6.0, 9.6), half), v, atol=0.05)
    assert v[-1] < v[half] - 5                        # braking into the hairpin before the line
    assert v[0] <= np.sqrt(8.0 / np.abs(loop.k[0])) + 1e-6


def test_the_plan_is_a_closed_dv_plan_on_ac18(tmp_path):
    write_trackdrive("rwd_emrax", tmp_path)
    doc = json.loads((tmp_path / "plans" / "ac18_trackdrive_rwd_emrax.json").read_text())
    plan = doc["plan"]
    assert plan["closed"] and plan["kind"] == "trackdrive" and plan["laps"] == 10
    assert plan["grip"] == 0.7
    assert doc["follower"]["gains"]["steer_preview"] > 0
    rows = np.genfromtxt(tmp_path / "plans" / "ac18_trackdrive_rwd_emrax.csv", delimiter=",", names=True)
    assert rows["v"].min() > 3 and rows["v"].max() <= 35
    lateral = rows["v"] ** 2 * np.abs(rows["curvature"])
    assert lateral.max() <= plan["limits"]["lateral_accel"] + 1e-6
    # No kink the car can only take at full lock (the raw centreline's R 2.3 m), and inside the track
    assert plan["line"]["radius_min_m"] > 4.0
    assert 1 / np.abs(rows["curvature"]).max() > 4.0


def test_a_line_tighter_than_r_min_is_not_written(tmp_path, monkeypatch):
    import pytest
    import kmslap.car.export_trackdrive as E
    monkeypatch.setattr(E, "R_MIN", 10.0)
    with pytest.raises(ValueError, match="R_MIN"):
        E.write_trackdrive("rwd_emrax", tmp_path)
    assert not (tmp_path / "plans").exists() or not any((tmp_path / "plans").iterdir())


def test_the_smoothed_line_stays_inside_the_track():
    from kmslap.car.export_trackdrive import smoothed_line
    from kmslap.events import track as T
    t = T.michigan_ac18()
    line, offset = smoothed_line(t)
    assert 1 / np.abs(line.k).max() > 1 / np.abs(t.center.k).max() + 1.5
    assert 0 < offset < 1.0
    assert abs(line.length - t.center.length) < 0.01 * t.center.length
    assert np.hypot(line.x[0] - t.center.x[0], line.y[0] - t.center.y[0]) < 0.5   # starts on the line
