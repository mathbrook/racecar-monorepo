"""kmslap.chassis: the default packaged spaceframe passes every rule; broken variants fail
the rule they break; frame invariants; the beam solver against closed forms; hardpoints
(#495's schema); the CLI."""

import numpy as np
import pytest
from typer.testing import CliRunner

from kmslap import cli
from kmslap.chassis import frame as fr
from kmslap.chassis import hardpoints as hp
from kmslap.chassis import packaging as pk
from kmslap.chassis import rules, stiffness

HP = hp.load()


@pytest.fixture(scope="module")
def default():
    return pk.design()


def variant(**kw):
    return pk.design(p=pk.aligned_params(HP, **kw))


def run(d, fn):
    return fn(d)[0]


def test_default_design_is_legal(default):
    res = rules.check(default)
    assert [r for r in res if r.status == rules.FAIL] == []
    # rev 2: every suspension pickup on a node, nothing left for review
    assert [r.rule for r in res if r.status == rules.REVIEW] == []
    assert len(rules.MANUAL) > 20


def test_rev2_package(default):
    """tq #504: wheelbase 1535, tracks 1200/1200, the pack behind the seat inside the side
    impact structure, every frame-side pickup on a node, the rockers on the top rails with
    the dampers' inner eyes on one centreline node per axle, >= 2500 N m/deg."""
    p, L, f = default.params, default.lay, default.frame
    assert (p.wheelbase, p.track_front, p.track_rear) == (1535.0, 1200.0, 1200.0)
    pack = default.comp("accumulator")
    assert L.x_mh < pack.lo[0] and pack.hi[0] < default.template.hip[0]
    assert all(how == "node" and off <= p.node_tol for _, off, how in f.attachments.values())
    assert len(f.attachments) == 26                          # 13 a side (the front tie rods are on the rack)
    for axle, node in (("front", "fa_damper"), ("rear", "ra_damper")):
        assert f.attachments[f"{axle}_spring_chassis_L"][0] == node == f.attachments[f"{axle}_spring_chassis_R"][0]
    assert stiffness.torsion(f)["stiffness_nm_per_deg"] >= 2500
    mp = pk.mass_properties(default)
    assert 0.50 <= mp["front_weight"] <= 0.54 and mp["cg"][2] < 300


def test_pack_bay_top_clears_the_driver(default):
    f, t = default.frame, default.template
    x = f.p("p_sis_L")[0]
    assert default.lay.x_mh < x < default.comp("accumulator").hi[0] + 150
    torso = next(c for c in default.body.parts if c.name == "torso")
    from kmslap.chassis.geom import seg_seg_dist_3d
    cross = f.member("pbay_cross")
    assert seg_seg_dist_3d(torso.a, torso.b, f.p(cross.a), f.p(cross.b)) - torso.r - cross.tube.r >= fr.SEAT_SHELL - 1


def test_pack_placements():
    """The seatback P50B pack is the default's; the COSMX doesn't fit behind the seat; a rear
    pack puts the weight back and the yaw inertia up."""
    from kmslap.chassis import packs
    p = pk.aligned_params(HP)
    _, env, _ = pk.pack_box()
    assert packs._seatback_fits(p, env)
    assert not any(packs._seatback_fits(p, e) for _, _, e, _ in packs._candidates("cosmx"))
    rear = pk.design(p=pk.aligned_params(HP, pack_place="rear"), pack=pk.PACK, rotated=False)
    seat = pk.design()
    mr, ms = pk.mass_properties(rear), pk.mass_properties(seat)
    assert mr["front_weight"] < ms["front_weight"] - 0.03 and mr["inertia"][2] > ms["inertia"][2] + 10


def test_compare_with_nextgen(default):
    from kmslap.chassis import compare
    c = compare.comparison(default)
    a, b = c["chassis"], c["nextgen"]
    assert abs(sum(a["groups"].values()) - a["mass"]) < 1e-6 and abs(sum(b["groups"].values()) - b["mass"]) < 1e-6
    assert a["wheelbase"] == pytest.approx(1.535)
    assert "WHEELBASE" in compare.nextgen_changes(c)


def test_no_clashes_in_default(default):
    assert pk.clashes(default) == []


@pytest.mark.parametrize("kw, fn", [
    (dict(wheelbase=1500.0), rules.wheelbase),
    (dict(track_rear=880.0), rules.track_ratio),
    (dict(ground_clearance=95.0), rules.ground_clearance),
    (dict(rim_diameter=177.8), rules.wheel_size),
    (dict(upper_sis_height=360.0), rules.side_impact),
    (dict(hip_to_pedal=900.0), rules.hip_to_pedal),
    (dict(main_hoop_brace_drop=170.0), rules.mh_brace_height),
    (dict(mh_bottom_hw=200.0), rules.mh_width),
    (dict(pedal_clearance=10.0), rules.pedal_clearance),
    (dict(front_hoop_ahead_of_wheel=300.0), rules.fh_to_wheel),
    (dict(front_hoop_margin=-30.0), rules.fh_above_wheel),
    (dict(hoop_bend_radius=60.0), rules.bend_radius),
    (dict(shoulder_bar_height=450.0), rules.shoulder_belt),
    (dict(shoulder_bar_height=250.0), rules.ts_below_shoulder),
    (dict(fb_top=400.0), rules.internal_section),
    (dict(sis_hw_front=230.0, sis_hw_main=235.0, mh_bottom_hw=230.0, fh_bottom_hw=225.0), rules.cockpit_opening),
    (dict(helmet_clearance=20.0), rules.helmet_hoops),
    (dict(tubes=fr.TUBES | {"B": fr.Tube(25.4, 0.9)}), rules.tube_sizes),
    (dict(tube_overrides={"main_hoop": fr.Tube(25.4, 3.0, material="aluminum")}), rules.aluminium),
    (dict(tube_overrides={"main_hoop": fr.Tube(25.4, 3.0, material="aluminum")}), rules.mh_single),
])
def test_broken_variant_fails(kw, fn):
    assert run(variant(**kw), fn) == rules.FAIL


def test_each_variant_passes_by_default(default):
    for fn in (rules.wheelbase, rules.track_ratio, rules.side_impact, rules.internal_section, rules.cockpit_opening,
               rules.helmet_hoops, rules.tube_sizes, rules.shoulder_belt, rules.dv_sensors, rules.firewall_los):
        assert run(default, fn) == rules.PASS, fn.__name__


def test_design_inputs_fail():
    d = pk.design()
    d.harness_points = 5                                      # reclined needs 6/7
    assert run(d, rules.harness_type) == rules.FAIL
    d.harness_points = None
    assert run(d, rules.harness_type) == rules.REVIEW
    d = pk.design()
    d.firewall.top = 450.0
    assert run(d, rules.firewall_los) == rules.FAIL
    d = pk.design()
    d.ia.bottom_z = 260.0
    assert run(d, rules.ia_position) == rules.FAIL
    d = pk.design()
    d.ia.aip_thickness = 1.0
    assert run(d, rules.aip) == rules.FAIL
    d = pk.design()
    lid = d.comp("os1_lidar")
    lid.lo[2] += 700
    lid.hi[2] += 700
    assert run(d, rules.dv_sensors) == rules.FAIL
    d = pk.design()
    d.construction = "monocoque"
    assert run(d, rules.tube_sizes) == rules.REVIEW


def test_missing_diagonal_is_a_quadrilateral():
    d = pk.design()
    f = d.frame
    f.members = [m for m in f.members if m.piece not in ("sis_diag_front_L", "sis_diag_rear_L")]
    assert run(d, rules.side_impact) == rules.FAIL


# ---- frame invariants ---------------------------------------------------------------------

def test_frame_symmetric_and_connected(default):
    f = default.frame
    for n, v in f.nodes.items():
        if n.endswith("_L") and not n.startswith("hp_"):
            assert np.allclose(f.nodes[n[:-2] + "_R"], v * [1, -1, 1]), n
    for m in f.members:
        assert m.a in f.nodes and m.b in f.nodes and f.length(m) > 1
        assert m.roles and all(r in fr.ROLES for r in m.roles)
    for name, chain in f.chains.items():
        assert all(f.between(a, b) for a, b in zip(chain, chain[1:])), name
    assert len({m.piece for m in f.with_role("main_hoop")}) == 1
    assert 25 < f.mass < 50 and abs(f.cg[1]) < 10


def test_layout_follows_the_driver():
    p = pk.aligned_params(HP)
    a, b = fr.layout(p), fr.layout(p.with_(hip_to_pedal=1000.0))
    assert b.x_fb - a.x_fb == pytest.approx(50.0)
    lo, hi = fr.layout(p.with_(helmet_clearance=50.0)), fr.layout(p.with_(helmet_clearance=80.0))
    assert hi.mh_top > lo.mh_top


def test_tube_properties():
    t = fr.Tube(25.0, 2.5)
    assert t.inertia == pytest.approx(11320, rel=1e-3) and t.area == pytest.approx(176.7, rel=1e-3)
    assert rules.tube_shortfalls(fr.TUBES["A"], "A") == []
    assert rules.tube_shortfalls(fr.TUBES["C"], "B")
    assert rules.tube_shortfalls(fr.Tube(25.4, 1.2), "C") == []      # the SES example 25.4 x 1.2


def test_attach_splits_the_nearest_member():
    f = fr.build(fr.Params())
    a, b = f.p("fh_bot_L"), f.p("h_bot_L")
    q = (a + b) / 2 + [0, 0, 30]
    n0 = len(f.members)
    fr.attach(f, {"x": q})
    node, off, how = f.attachments["x"]
    assert how.startswith("member") and off == pytest.approx(30, abs=0.5) and len(f.members) == n0 + 1
    fr.attach(f, {"far": q + [0, 0, 500]})
    assert f.attachments["far"][2].startswith("stubs")


# ---- stiffness --------------------------------------------------------------------------

def _beam():
    f = fr.Frame(fr.Params(), None)
    f.nodes = {"a": np.zeros(3), "b": np.array([1000.0, 0, 0])}
    f.add("m", "a", "b", "structural")
    return f, f.members[0].tube


def test_beam_solver_matches_closed_forms():
    f, t = _beam()
    for k in (1, 2):                                          # both bending planes
        load = np.zeros(6)
        load[k] = -100.0
        u = stiffness.solve(f, {"b": load}, ["a"], clamp=True)["b"]
        assert u[k] == pytest.approx(-100 * 1000 ** 3 / (3 * fr.E_STEEL * t.inertia), rel=1e-9)
    u = stiffness.solve(f, {"b": np.array([0, 0, 0, 1e5, 0, 0])}, ["a"], clamp=True)["b"]
    assert u[3] == pytest.approx(1e5 * 1000 / (fr.G_STEEL * t.torsion), rel=1e-9)
    u = stiffness.solve(f, {"b": np.array([5e3, 0, 0])}, ["a"], clamp=True)["b"]
    assert u[0] == pytest.approx(5e3 * 1000 / (fr.E_STEEL * t.area), rel=1e-9)


def test_torsion(default):
    r = stiffness.torsion(default.frame)
    assert 500 < r["stiffness_nm_per_deg"] < 5000
    stiffer = pk.design(p=pk.aligned_params(HP, tubes=fr.TUBES | {"C": fr.TUBES["B"]}))
    assert stiffness.torsion(stiffer.frame)["stiffness_nm_per_deg"] > r["stiffness_nm_per_deg"]


# ---- hardpoints, packaging, CLI -----------------------------------------------------------

def test_hardpoints_schema(tmp_path):
    assert HP["schema"] == hp.SCHEMA
    g = hp.geometry(HP)
    assert g["wheelbase"] > 1525 and g["track_front"] > g["track_rear"] * 0.75
    pts = hp.frame_points(HP)
    assert pts["front_lca_f_R"][1] == -pts["front_lca_f_L"][1]
    bad = tmp_path / "hp.toml"
    bad.write_text(hp.default_path().read_text().replace(hp.SCHEMA, "something/2"))
    with pytest.raises(ValueError):
        hp.load(bad)


def test_frame_takes_the_suspension_geometry(default):
    g = hp.geometry(HP)
    p = default.params
    assert (p.wheelbase, p.track_front, p.track_rear) == (g["wheelbase"], g["track_front"], g["track_rear"])


def test_mass_properties(default):
    mp = pk.mass_properties(default)
    assert 250 < mp["mass"] < 330 and 0.4 < mp["front_weight"] < 0.55 and 200 < mp["cg"][2] < 360
    assert all(v > 0 for v in mp["inertia"])


def test_sensor_views(default):
    for s in default.sensors:
        v = pk.fov(default, s)
        assert 0 < v["depression_deg"] < 45 and v["ground_from_mm"] > 0


def test_export_json(default, tmp_path):
    import json

    from kmslap.chassis import export
    data = json.loads(export.write_json(default, tmp_path / "c.json").read_text())
    assert data["frame"]["mass_kg"] > 0 and data["torsion"]["stiffness_nm_per_deg"] > 0
    assert len(data["members"]) == len(default.frame.members)


def test_rules_digest_current():
    from pathlib import Path
    text = (Path(rules.__file__).with_name("RULES.md")).read_text()
    assert rules.digest() in text


@pytest.mark.parametrize("cmd", ["describe", "check", "stiffness", "cad"])
def test_cli_help(cmd):
    r = CliRunner().invoke(cli.app, ["chassis", cmd, "--help"])
    assert r.exit_code == 0


def test_cli_check_exit_code():
    r = CliRunner().invoke(cli.app, ["chassis", "check"])
    assert r.exit_code == 0, r.output
    assert "0 fail" in r.output
