"""The endurance plan (kmslap export-endurance, #575): trackdrive's line at the fastest speeds within the
pack's usable energy over the laps (mintime.solve_on_line), and what the stack's pacer works to."""

import json

import numpy as np
import pytest

from kmslap.car.export_trackdrive import (PACE_MAX, PACE_MIN, SOC_END, endurance_plan, pack_energy,
                                          periodic_speed_profile, write_endurance)
from kmslap.car.params import Car
from kmslap.driving.paths import Path
from kmslap.models.mintime import solve_on_line, tractive_force


@pytest.fixture(scope="module")
def oval():
    """A 60 m by 30 m-radius stadium: two straights, two hairpins, and its speeds at a DV plan's limits."""
    s1 = np.linspace(0, 60, 61)[:-1]
    th = np.linspace(-np.pi / 2, np.pi / 2, 63)[:-1]
    x = np.concatenate([s1, 60 + 15 * np.cos(th), 60 - s1, -15 * np.cos(th)])
    y = np.concatenate([np.zeros(60), 15 + 15 * np.sin(th), np.full(60, 30.0), 15 - 15 * np.sin(th)])
    line = Path(x, y, closed=True)
    return line, periodic_speed_profile(line, 8.0, 6.0, 9.6)


def test_unbudgeted_it_is_the_plans_own_speeds(oval):
    line, v_max = oval
    r = solve_on_line(line, v_max, car=Car(), a_long=6.0, brake=9.6)
    ds = np.diff(np.append(line.s, line.length))
    assert r.v.max() <= v_max.max() + 1e-3
    assert r.lap_time == pytest.approx(np.sum(ds / v_max), rel=0.03)


def test_a_tighter_budget_lifts_and_coasts_first(oval):
    line, v_max = oval
    car = Car()
    free = solve_on_line(line, v_max, car=car, a_long=6.0, brake=9.6)
    runs = [solve_on_line(line, v_max, car=car, a_long=6.0, brake=9.6, energy_kwh=f * free.energy_kwh)
            for f in (0.85, 0.7)]
    for r, f in zip(runs, (0.85, 0.7)):
        assert r.stats["success"]
        assert r.energy_kwh == pytest.approx(f * free.energy_kwh, rel=1e-3)   # the budget, spent
        assert np.all(r.v <= np.interp(line.s, line.s, v_max) + 1e-3)
        assert r.e_cum[0] == 0 and np.all(np.diff(r.e_cum) >= -1e-9)         # no regen: never back
    # Slower the less it may spend, and coasting more of the lap: what the brakes would waste goes first
    assert free.lap_time < runs[0].lap_time < runs[1].lap_time
    assert free.coasting < runs[0].coasting < runs[1].coasting
    # Cheap: 30 % of the energy for under 10 % of the time on this short oval
    assert runs[1].lap_time < 1.10 * free.lap_time


def test_regen_buys_speed_on_the_same_budget(oval):
    line, v_max = oval
    car = Car()
    free = solve_on_line(line, v_max, car=car, a_long=6.0, brake=9.6)
    budget = 0.7 * free.energy_kwh
    none = solve_on_line(line, v_max, car=car, a_long=6.0, brake=9.6, energy_kwh=budget)
    regen = solve_on_line(line, v_max, car=car, a_long=6.0, brake=9.6, energy_kwh=budget, regen_eff=0.6)
    assert regen.lap_time < none.lap_time
    assert regen.energy_kwh <= budget * (1 + 1e-3)


def test_tractive_force_is_the_cars():
    car = Car()
    assert tractive_force(car, 0.0, 0.0) == pytest.approx(car.crr * car.mass * 9.81, rel=1e-3)
    assert tractive_force(car, 1.0, 0.0) == pytest.approx(car.mass + car.crr * car.mass * 9.81, rel=1e-3)
    assert tractive_force(car, 1.0, 100.0) > tractive_force(car, 1.0, 0.0)   # drag and downforce's rolling


def test_the_packs_usable_energy():
    soc, kwh, floor = pack_energy(0.10)
    assert 0.04 < floor < 0.06                 # the OCV at the cells' 3.0 V (EV.8.4.2)
    assert kwh[0] == 0 and np.all(np.diff(kwh) > 0)
    assert kwh[-1] == pytest.approx(6.28, abs=0.05)   # 144 x 13 Ah, full down to 10 %
    _, lossy, _ = pack_energy(0.10, [1.0], loss=0.02)
    assert lossy[0] == pytest.approx(0.98 * kwh[-1])


def test_the_endurance_plan_file(tmp_path):
    # Without regen (rwd_emrax's is on by default since #580): e_cum only rises
    p = endurance_plan("rwd_emrax", calibrate=False, regen=False)
    write_endurance("rwd_emrax", tmp_path, plan=p)
    doc = json.loads((tmp_path / "plans" / "ac18_endurance_rwd_emrax.json").read_text())
    plan, pacer = doc["plan"], doc["plan"]["pacer"]
    assert plan["kind"] == "endurance" and plan["closed"] and plan["laps"] == 19
    assert pacer["laps"] == 19 and pacer["soc_end"] == SOC_END
    assert pacer["pace_min"] == PACE_MIN and pacer["pace_max"] == PACE_MAX
    assert pacer["lap_kwh"] == pytest.approx(pacer["usable_kwh"] / 19)
    table = pacer["energy_above_end"]
    assert table["soc"][0] == SOC_END and table["kwh"][0] == 0
    assert table["kwh"][-1] == pytest.approx(pacer["usable_kwh"])
    rows = np.genfromtxt(tmp_path / "plans" / "ac18_endurance_rwd_emrax.csv", delimiter=",", names=True)
    assert {"v_max", "e_cum"} <= set(rows.dtype.names)
    assert np.all(rows["v"] <= rows["v_max"] + 1e-3)
    assert rows["e_cum"][0] == 0 and np.all(np.diff(rows["e_cum"]) >= -1e-9)
    # On budget in the OCP's own terms, slower than trackdrive's plan but not by much
    assert plan["energy"]["ocp_lap_kwh"] <= pacer["lap_kwh"] / plan["energy"]["kmslap_over_ocp"] * (1 + 1e-3)
    assert plan["energy"]["trackdrive_lap_s"] < plan["lap_time_s"] < 1.1 * plan["energy"]["trackdrive_lap_s"]
