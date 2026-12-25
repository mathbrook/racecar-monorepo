"""kmslap.accumulator: every rule check passes a compliant design and fails a broken one;
layout invariants; the 140s/144s COSMX cases; exports; the CLI."""
import copy
import json
import re
import tomllib

import pytest
from typer.testing import CliRunner

from kmslap import cli, dirs
from kmslap.accumulator import cells, export, layout, rules
from kmslap.accumulator.cli import CELL_NAMES
from kmslap.accumulator.design import Hole, apply_overrides

PKG = dirs.PACKAGE / "accumulator"
EXAMPLE = tomllib.loads((PKG / "example_design.toml").read_text())


def compliant(cell="cosmx", s=140, p=1, **kw):
    lay = layout.generate(cells.load(cell), s, p, **kw)
    d = apply_overrides(lay.design, copy.deepcopy(EXAMPLE))
    d.electrical.maintenance_plugs = len(d.modules) - 1
    if cell != "cosmx":
        d.electrical.bms_v_max, d.electrical.bms_v_min = 4.15, 2.6
    return d


def status(d, number):
    return {r.rule: r.status for r in rules.check(d)}[number]


def test_compliant_design_passes_every_check():
    for args in (("cosmx", 140, 1), ("p50b", 142, 3)):
        res = rules.check(compliant(*args))
        assert [r for r in res if r.status != rules.PASS] == []


def _set(path, value):
    def f(d):
        obj = d
        *head, last = path.split(".")
        for h in head:
            obj = getattr(obj, h)
        setattr(obj, last, value)
    return f


def _modules(field, value):
    def f(d):
        for m in d.modules:
            setattr(m, field, value)
    return f


# rule -> a change that breaks it (from the compliant 140s1p COSMX design unless noted)
BREAK = {
    "EV.3.3.2": _set("series", 141),
    "EV.3.3.1": _set("electrical.power_limit_kw", 90),
    "EV.5.1.1/V": _modules("v_max", 121.0),
    "EV.5.1.1/E": _modules("energy_j", 6.1e6),
    "EV.5.1.1/m": _modules("mass", 12.5),
    "EV.5.2.2": _set("container.pole_insulation_rating_v", 500),
    "EV.5.2.3": _set("container.module_insulation", False),
    "EV.5.3.1": _set("electrical.maintenance_plugs", 1),
    "EV.5.4.1": _set("electrical.ir_count", 1),
    "EV.5.4.2": _set("electrical.ir_normally_open", False),
    "EV.5.4.4": _set("electrical.ir_fuse_separated", False),
    "EV.5.5.1": _set("electrical.msd_height_m", 0.30),
    "EV.5.6.1": _set("electrical.precharge_pct", 85),
    "EV.5.6.3": _set("electrical.discharge_rated_s", 10),
    "EV.5.7": _set("electrical.voltage_indicator_hardwired", False),
    "EV.5.8.4": _set("electrical.tsmp_resistor_ohm", 10e3),
    "EV.7.5.5": lambda d: (_set("electrical.ts_glv_barrier", False)(d), _set("electrical.ts_glv_spacing_mm", 20)(d)),
    "EV.7.5.7": _set("electrical.pcb_creepage_mm", 3.0),
    "EV.7.6.2": _set("electrical.fuse_interrupt_a", 2000),
    "EV.7.6.3": lambda d: (_set("parallel", 3)(d), _set("electrical.parallel_protection", "none")(d)),
    "EV.7.6.4": _set("electrical.pack_conductor_ampacity_a", 100),
    "EV.8.3.2": _set("electrical.bms_isolated_at_module_boundaries", False),
    "EV.8.4.1": _modules("voltage_taps", 10),
    "EV.8.4.2": _set("electrical.bms_v_max", 4.28),
    "EV.8.4.3": _set("electrical.sense_ocp_rating_v", 60),
    "EV.8.5.2": _set("electrical.bms_t_max", 44),
    "EV.8.5.4": _set("electrical.temp_at_negative_terminal", False),
    "EV.8.5.5": _modules("cells_temp_monitored", 2),
    "F.10.1.1": lambda d: (_set("container.wall_material", "composite")(d), _set("container.nonflammable", False)(d)),
    "F.10.1.4": lambda d: (_set("container.lid_material", "composite")(d), _set("container.properties_at_60c", False)(d)),
    "F.10.2.1": _set("container.floor_mm", 3.0),
    "F.10.2.2": _set("container.internal_wall_mm", 2.0),
    "F.10.2.3": _modules("compartment_mass", 12.2),
    "F.10.2.4": lambda d: (_set("container.layers", 2)(d), _set("container.layer_load_path", False)(d)),
    "F.10.2.5": lambda d: (_set("container.weld_ratio", 0.5)(d), _set("container.weld_length_mm", 30)(d)),
    "F.10.2.6": _set("container.lid_positive_locking", False),
    "F.10.3.1": _modules("rated_g", (40, 30, 20)),
    "F.10.3.2": _modules("attachment_positive_locking", False),
    "F.10.4": _set("container.holes", [Hole(8, "slot")]),
    "F.10.5.6/7": _set("container.attachment_rating_n", 4000),
    "EV.4.3.1": _set("container.closed", False),
    "EV.4.3.3": _set("container.vent", False),
}


def test_every_check_has_a_failing_case():
    assert set(BREAK) == {r.number for r in rules.CHECKS}


@pytest.mark.parametrize("number", list(BREAK))
def test_rule_fails_when_broken(number):
    d = compliant()
    assert status(d, number) == rules.PASS
    BREAK[number](d)
    assert status(d, number) == rules.FAIL


def test_unspecified_inputs_are_review_not_pass():
    d = layout.generate(cells.load("cosmx"), 140, 1).design
    res = {r.rule: r.status for r in rules.check(d)}
    for number in ("EV.5.5.1", "EV.7.6.2", "F.10.2.6", "F.10.3.1", "EV.8.4.2"):
        assert res[number] == rules.REVIEW


def test_tables():
    assert [rules.tsmp_resistor(v) for v in (200, 300, 599.2, 601)] == [5e3, 10e3, 15e3, None]
    assert [rules.ts_glv_spacing(v) for v in (99, 100, 150, 200, 599)] == [10, 20, 20, 30, 30]
    assert rules.pcb_spacing(599.2) == (3.0, 20.0, 4.0)
    assert rules.pcb_spacing(120) == (1.0, 5.0, 1.0)
    assert rules.pcb_spacing(616) is None
    assert [rules.load_based_points(m) for m in (19, 25, 35, 45)] == [4, 6, 8, 10]


def test_fusible_links_need_three_times_the_fuse():
    d = compliant("p50b", 142, 3)
    e = d.electrical
    e.link_rating_a = e.fuse_rating_a - 1             # 3 links sum to just under 3x the fuse
    assert status(d, "EV.7.6.3") == rules.FAIL
    e.link_rating_a = e.fuse_rating_a                  # 3 links x fuse = 3x fuse
    assert status(d, "EV.7.6.3") == rules.PASS


# ---- the COSMX question -------------------------------------------------------------

def test_cosmx_140s_is_legal_144s_is_not():
    ok = layout.generate(cells.load("cosmx"), 140, 1)
    assert ok.electrical["v_max"] == pytest.approx(599.2)
    assert status(ok.design, "EV.3.3.2") == rules.PASS and ok.legal
    bad = layout.generate(cells.load("cosmx"), 144, 1)
    assert bad.electrical["v_max"] == pytest.approx(616.32)
    assert status(bad.design, "EV.3.3.2") == rules.FAIL and not bad.legal


def test_cosmx_140s_modules():
    lay = layout.generate(cells.load("cosmx"), 140, 1)
    assert [m.series for m in lay.modules] == [28] * 5        # 28 x 4.28 = 119.8 V
    assert max(m.energy_j for m in lay.design.modules) < 6e6


# ---- layout invariants ----------------------------------------------------------------

CASES = [("cosmx", 140, 1, 1), ("cosmx", 140, 2, 1), ("p45b", 142, 4, 1), ("p50b", 142, 3, 2), ("50s", 140, 6, 1)]


@pytest.mark.parametrize("cell,s,p,layers", CASES)
def test_layout_invariants(cell, s, p, layers):
    lay = layout.generate(cells.load(cell), s, p, layers=layers)
    c = lay.cell
    assert sum(m.series for m in lay.modules) == s
    assert max(m.series for m in lay.modules) - min(m.series for m in lay.modules) <= 1
    for m in lay.design.modules:
        assert m.v_max <= 120 and m.energy_j <= 6e6 and m.mass <= 12 and m.compartment_mass <= 12
    # fewest Modules: one fewer breaks a Module limit
    n = len(lay.modules)
    if n > 1:
        fewer = layout.generate(c, s, p, modules=n - 1, layers=layers)
        assert not all(r.status == rules.PASS for r in fewer.results if r.rule.startswith(("EV.5.1.1", "F.10.2.3")))
    # mass: items add up; cells exactly; Module masses inside the total
    assert lay.mass == pytest.approx(sum(i.mass for i in lay.items))
    assert lay.mass_by_kind()["cells"] == pytest.approx(s * p * c.mass)
    assert sum(m.mass for m in lay.modules) < lay.mass
    assert lay.design.pack_mass == pytest.approx(lay.mass)
    # every cell inside its compartment, CG inside the envelope, inertia positive
    for g in lay.modules:
        (cx, cy, cz), (sx, sy, sz) = g.compartment.origin, g.compartment.size
        for i in lay.items:
            if i.box.kind == "cell" and i.box.name.startswith(g.name + "/"):
                (x, y, z), (a, b, h) = i.box.origin, i.box.size
                assert cx <= x and x + a <= cx + sx + 1e-9 and cy <= y and y + b <= cy + sy + 1e-9
                assert cz <= z and z + h <= cz + sz + 1e-9
    assert all(0 < lay.cg[k] < lay.envelope[k] for k in range(3))
    assert all(i > 0 for i in lay.inertia)
    # electrical
    e = lay.electrical
    assert e["v_max"] == pytest.approx(s * c.v_max) and e["v_min"] == pytest.approx(s * c.v_min)
    assert e["energy_kwh"] == pytest.approx(s * p * c.v_nom * c.capacity_ah / 1e3)
    assert e["resistance"] == pytest.approx(s * c.dcir / p)


def test_two_layers_are_shorter_and_taller():
    one = layout.generate(cells.load("p45b"), 142, 4, layers=1)
    two = layout.generate(cells.load("p45b"), 142, 4, layers=2)
    assert two.envelope[0] < one.envelope[0] and two.envelope[2] > one.envelope[2]
    assert status(two.design, "F.10.2.4") == rules.PASS


def test_enumeration_near_600v():
    lays = layout.enumerate_layouts(cells.load("cosmx"), [1], window=2)
    assert [lay.series for lay in lays] == [141, 140, 139, 138]
    assert [lay.legal for lay in lays] == [False, True, True, True]


# ---- cells, digest, exports, CLI ---------------------------------------------------

@pytest.mark.parametrize("name", list(cells.CELLS))
def test_cells_load(name):
    c = cells.load(name)
    assert c.v_min < c.v_nom < c.v_max and c.capacity_ah > 0 and c.dcir > 0 and c.i_peak >= c.i_cont
    assert c.mass > 0.05
    if c.form == "cylindrical":
        assert c.size[0] == pytest.approx(0.0215, abs=0.0005)


def test_cell_names_match():
    assert set(CELL_NAMES) == set(cells.CELLS)


def test_rules_digest_lists_every_rule():
    text = (PKG / "RULES.md").read_text()
    for r in rules.CHECKS:
        assert f"`{r.fn.__name__}`" in text, r.number
        assert r.number in text
    for number, _ in rules.MANUAL:
        assert number in text


def test_exports(tmp_path):
    lay = layout.generate(cells.load("p50b"), 142, 3)
    j = json.loads(export.write_json(lay, tmp_path / "a.json").read_text())
    assert j["legal"] and len(j["modules"]) == len(lay.modules)
    obj = export.write_obj(lay, tmp_path / "a.obj").read_text()
    assert len(re.findall(r"^o ", obj, re.M)) == sum(1 for i in lay.items if i.box.kind)


runner = CliRunner()


@pytest.mark.parametrize("cmd", [[], ["layout"], ["check"], ["enumerate"], ["cad"]])
def test_cli_help(cmd):
    r = runner.invoke(cli.app, ["accumulator", *cmd, "--help"])
    assert r.exit_code == 0, r.output


def test_cli_check_exit_codes():
    assert runner.invoke(cli.app, ["accumulator", "check", "cosmx", "140", "1"]).exit_code == 0
    r = runner.invoke(cli.app, ["accumulator", "check", "cosmx", "144", "1"])
    assert r.exit_code == 1 and "616.3 V > 600 V" in r.output
    r = runner.invoke(cli.app, ["accumulator", "check", "cosmx", "140", "1", "--design",
                                str(PKG / "example_design.toml")])
    assert "42 pass, 0 fail, 0 review" in r.output
