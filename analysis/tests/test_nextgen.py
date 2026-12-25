"""The next-gen car (car/nextgen.py) and its variants."""
import dataclasses
import tomllib

from kmslap.car.drivetrain import NEXTGEN, base_car, mass_breakdown, name_of, variant
from kmslap.car.export import params_toml
from kmslap.car.nextgen import DRIVER, NextGen, budget, pack_mass
from kmslap.car.params import SOURCES, Car, provenance


def test_the_dti_variant_is_the_base_car():
    assert variant("ng_4wd_dti") == NextGen()
    assert name_of(NextGen()) == "ng_4wd_dti" and name_of(variant("ng_4wd_amk")) == "ng_4wd_amk"
    assert name_of(variant("4wd_dti")) == "4wd_dti"          # the old car keeps its names
    assert isinstance(base_car("ng_4wd_amk"), NextGen) and type(base_car("4wd_dti")) is Car


def test_within_the_rules_and_the_sanity_ranges():
    car = NextGen()
    assert car.wheelbase >= 1.525                                       # minimum wheelbase
    assert min(car.track_front, car.track_rear) >= 0.75 * max(car.track_front, car.track_rear)
    for motor in ("dti", "amk"):
        b = budget(motor)
        assert 200 < b["mass"] - DRIVER < 235
        assert 0.25 < b["cg_height"] < 0.30
        assert 0.44 < b["front_weight"] < 0.52
        assert 80 < b["yaw_inertia"] < 150
    cells, acc = pack_mass()
    assert 144 * 13 * 3.73 / 1e3 > 5 and cells < acc < 70


def test_amk_swaps_only_the_motors():
    dti, amk = variant("ng_4wd_dti"), variant("ng_4wd_amk")
    b = mass_breakdown("ng_4wd_amk")
    assert b["mass"] == amk.mass and amk.hub_motor == "amk"
    assert {f.name for f in dataclasses.fields(Car) if getattr(dti, f.name) != getattr(amk, f.name)} \
        == {"mass", "front_weight", "cg_height", "yaw_inertia", "hub_motor"}


def test_every_field_has_a_source_and_the_export_says_where_from():
    for f in dataclasses.fields(NextGen):
        assert provenance(f.name, NextGen)["source"] in SOURCES, f.name
    for name in NEXTGEN:
        doc = tomllib.loads(params_toml(name))
        assert doc["car"]["mass"]["value"] == variant(name).mass
        assert "nextgen.py" in doc["car"]["mass"]["note"]
        assert "Torino" in doc["car"]["track_front"]["note"]
        assert doc["car"]["cla"]["source"] == "measured"                 # KS7e aero kept
