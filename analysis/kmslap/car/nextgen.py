"""The next-generation car: a driverless-capable 4WD hub motor car, estimated bottom-up
rather than carried over from KS6e.

    from kmslap.car.nextgen import NextGen, budget
    car = NextGen()                 # = variant("ng_4wd_dti")
    b = budget("amk")               # the parts list with AMK hubs, and what it adds up to

Nothing of this car has been built or weighed. Its numbers come from, in order:
datasheets in the repo (datasheets/dti_fmot.toml, amk_dd5.toml, "DTI F-SiC Documents/",
cosmx_95b0d0hd.toml), our measured KS7e aero (params.Car), the FSAE rules (wheelbase
>= 1525 mm, smaller track >= 75% of the larger, 80 kW EV.3.3.1, 600 V EV.3.3.2), one
published 4WD AMK FS car (Politecnico di Torino thesis, webthesis.biblio.polito.it/12761:
track 1200 mm, AMK 35 kW peak a motor), and estimates. A parts budget (PARTS, the hub
corners from the motor's datasheet) gives the mass, the front weight, the CG height and
the yaw inertia; each part's mass and place is an ESTIMATE unless its note says
otherwise. Sanity ranges from a web search (inference, not sources): mass without
driver 200-235 kg, CG 0.25-0.30 m, pack 5-8 kWh.

The variants (car/drivetrain.py VARIANTS) ng_4wd_dti and ng_4wd_amk are this car with
DTI F-MOT or AMK DD5 hubs: budget(kind) swaps the motor and its inverter share.
"""
import dataclasses
import math
import tomllib
from dataclasses import dataclass
from functools import lru_cache

from kmslap import dirs
from kmslap.car.params import G, Car, _p

WHEELBASE = 1.550                   # m
TRACK_FRONT = 1.200                 # m
TRACK_REAR = 1.170                  # m
TIRE_RADIUS = 0.225                 # m
DRIVER = 75.0                       # kg
TIRE_OD = 18.0 * 0.0254             # Hoosier LC0 18.0x6.0-10: unloaded radius 0.2286 m
RIM_BEAD_R = 5.0 * 0.0254           # 10" wheel


@dataclass(frozen=True)
class Part:
    name: str
    mass: float              # kg
    x: float                 # m behind the front axle
    y: float                 # m left of the centerline
    z: float                 # m above the ground
    length: float = 0.0      # m, along x: its own yaw inertia as a box (0: a point)
    width: float = 0.0       # m, along y


@lru_cache(maxsize=None)
def _sheet(name: str) -> dict:
    return tomllib.loads((dirs.DATASHEETS / name).read_text())


def pack_mass() -> tuple[float, float]:
    """(cells, accumulator) kg: 144 COSMX 95B0D0HD cells (datasheet <= 269 g each), the
    cells 68% of the accumulator (container, segment frames, BMS, AIRs, fuse, IMD,
    busbars, fans: an ESTIMATE, FS pouch packs run 60-75%)."""
    cells = 144 * _sheet("cosmx_95b0d0hd.toml")["mass_kg"]
    return cells, cells / 0.68


def _corner_parts(axle: str, x: float, y: float, motor: str) -> list[Part]:
    """One corner: wheel, tire, upright, brake, hub motor (datasheet), its gearbox,
    cooling and cabling."""
    s = _sheet({"dti": "dti_fmot.toml", "amk": "amk_dd5.toml"}[motor])
    r = TIRE_RADIUS
    return [
        Part(f"tire, LC0 18.0x6.0-10 ({axle})", 3.6, x, y, r),
        Part(f"wheel, 10x7 aluminium ({axle})", 1.9, x, y, r),
        Part(f"upright, hub, bearings, for a hub motor ({axle})", 1.9, x, y, r),
        Part(f"brake caliper, rotor, pads ({axle})", 1.2, x, y, r),
        Part(f"{s['model']} hub motor ({axle}, datasheet)", s["mass_kg"], x, y, r),
        Part(f"planetary gearbox ~13:1 ({axle})", 2.0, x, y, r),
        Part(f"motor cooling jacket, lines ({axle})", 0.4, x, y, r),
        Part(f"HV cabling ({axle})", 0.5, x, y * 0.5, 0.25),
        Part(f"suspension: wishbones, pushrod, rocker, damper ({axle})", 2.5, x, y * 0.6, 0.25),
    ]


def parts(motor: str = "dti") -> list[Part]:
    """The car's parts (with the driver), each with its place. ESTIMATES but the motors,
    the cells and the driver (75 kg, the brief's)."""
    wb, s = WHEELBASE, _sheet({"dti": "dti_fmot.toml", "amk": "amk_dd5.toml"}[motor])
    _, acc = pack_mass()
    out = [
        # chassis and driver
        Part("frame, steel tube spaceframe", 28.0, 0.65, 0, 0.32, 2.0, 0.6),
        Part("bodywork, floor, firewall", 8.0, 0.70, 0, 0.28, 2.0, 0.6),
        Part("driver", DRIVER, 0.80, 0, 0.32, 1.2, 0.4),
        Part("seat, belts, headrest", 3.0, 0.85, 0, 0.35),
        Part("steering rack, column, wheel", 3.0, 0.15, 0, 0.30),
        Part("pedal box, master cylinders, brake lines", 2.5, -0.10, 0, 0.20),
        Part("fasteners, fluids, misc", 3.0, 0.75, 0, 0.30, 1.6, 0.5),
        # tractive system
        Part("accumulator, 144s1p COSMX 13 Ah (behind the driver)", acc, 1.10, 0, 0.27, 0.45, 0.55),
        Part(f"inverters ({s['model']}: {s['inverter']['mass_kg_per_motor']} kg a motor, datasheet)",
             4 * s["inverter"]["mass_kg_per_motor"], 0.6 * wb, 0, 0.30),
        Part("radiator, fan, coolant (left sidepod)", 3.0, 1.00, 0.45, 0.30),
        Part("radiator, pump, coolant (right sidepod)", 3.0, 1.00, -0.45, 0.30),
        Part("LV: battery, harness, PDM, VCU, dash, sensors", 7.0, 0.60, 0, 0.30, 1.4, 0.4),
        # aero (the KS7e package)
        Part("front wing", 4.5, -0.60, 0, 0.10, 0.3, 1.2),
        Part("rear wing", 6.0, wb + 0.15, 0, 0.95, 0.4, 1.0),
        Part("undertray, diffuser, sidepods", 5.0, 0.75, 0, 0.08, 1.8, 1.1),
        # driverless kit
        Part("LiDAR and mount (nose, under the front wing's reach)", 1.3, -0.45, 0, 0.20),
        Part("stereo camera and mount (main hoop)", 0.5, 1.00, 0, 1.15),
        Part("compute (GPU module, enclosure, switch)", 2.2, 0.95, 0, 0.35),
        Part("INS / GNSS and antennas", 0.5, 0.75, 0, 0.30),
        Part("steering actuator (motor, gearbox, clutch, driver)", 2.5, 0.10, 0, 0.30),
        Part("EBS: actuators, energy storage, valves", 3.0, 0.20, 0, 0.25),
        Part("RES module, ASSIs, DV wiring", 1.5, 1.00, 0, 0.60),
    ]
    for axle, x, t in (("fl", 0.0, TRACK_FRONT), ("fr", 0.0, -TRACK_FRONT), ("rl", wb, TRACK_REAR),
                       ("rr", wb, -TRACK_REAR)):
        out += _corner_parts(axle, x, t / 2, motor)
    return out


def wheel_inertia() -> float:
    """kg m^2 about the axle of what turns at wheel speed: the tire (a thick ring from the
    bead to the tread), the wheel (its mass at ~115 mm), the brake rotor, hub and the
    gearbox's output (planet carrier). The motor's rotor is the model's
    hub_rotor_inertia x hub_ratio^2, on top."""
    ro, ri = TIRE_OD / 2, RIM_BEAD_R
    tire = 3.6 * (ro ** 2 + ri ** 2) / 2
    wheel = 1.9 * 0.115 ** 2
    rotor = 0.45 * (0.060 ** 2 + 0.095 ** 2) / 2
    hub_carrier = 0.6 * 0.04 ** 2 + 0.8 * 0.05 ** 2
    return tire + wheel + rotor + hub_carrier


def budget(motor: str = "dti") -> dict:
    """{"parts", "mass", "front_weight", "cg_height", "yaw_inertia", "cg_x"} of the car with
    this hub motor: sums of the parts; the yaw inertia about the CG, parallel axis plus
    each sized part's own (a box: m (L^2 + W^2) / 12)."""
    ps = parts(motor)
    m = sum(p.mass for p in ps)
    x = sum(p.mass * p.x for p in ps) / m
    y = sum(p.mass * p.y for p in ps) / m
    z = sum(p.mass * p.z for p in ps) / m
    izz = sum(p.mass * ((p.x - x) ** 2 + (p.y - y) ** 2) + p.mass * (p.length ** 2 + p.width ** 2) / 12
              for p in ps)
    return {"parts": ps, "mass": m, "front_weight": 1 - x / WHEELBASE, "cg_height": z, "cg_x": x,
            "yaw_inertia": izz}


def ideal_brake_bias(decel_g: float = 1.3) -> float:
    """Front share of brake torque that locks both axles together at this deceleration (no
    downforce): static front weight + the load transfer."""
    b = budget("dti")
    return b["front_weight"] + b["cg_height"] * decel_g / WHEELBASE


_B = budget("dti")
_BUDGET = "car/nextgen.py budget(), the parts list"
_NOT_DRIVEN = "unused on this car (no central drive); kept from Car"


@dataclass
class NextGen(Car):
    """The next-gen car with DTI hubs (ng_4wd_dti). Fields not redefined here are Car's
    (their provenance says so: KS7e aero measured, the rest carried over)."""
    mass: float = _p(_B["mass"], "kg", "estimate",
                     f"car + 75 kg driver: the sum of {_BUDGET} (part masses ESTIMATE but the hub "
                     "motors, inverters and cells: datasheets)")
    cg_height: float = _p(_B["cg_height"], "m", "estimate", f"mass-weighted part heights, {_BUDGET}")
    wheelbase: float = _p(WHEELBASE, "m", "estimate",
                          "chosen: FSAE minimum 1525 mm plus 25 mm margin (short for yaw agility, "
                          "which the 4WD torque vectoring keeps stable)")
    front_weight: float = _p(_B["front_weight"], "1", "estimate",
                             f"from the parts' positions, {_BUDGET}; accumulator behind the driver")
    tire_radius: float = _p(TIRE_RADIUS, "m", "estimate",
                            "LC0 18.0x6.0-10: 0.2286 m unloaded (18 in OD), less ~3.5 mm at the "
                            "static ~720 N corner load (~100 N/mm vertical stiffness, ~7 mm "
                            "deflection; rolling radius ~ unloaded - deflection / 2)")
    # 1: the drivers' pedal maps take motor N m as wheel N m / (final_drive x driveline_eff), and the
    # VCU takes a hub car's torque request as all the wheels' N m, so with no central drive both are 1
    final_drive: float = _p(1.0, "1", "config",
                            "no central drive: 1, so the drivers' torque request (motor N m = wheel N m / "
                            "(final_drive x driveline_eff)) is wheel N m, the VCU's units on a hub car")
    driveline_eff: float = _p(1.0, "1", "config", "no central drive (see final_drive); the hubs' gearbox "
                              "efficiency is hub_gear_eff")
    motor_eff: float = _p(0.90, "1", "estimate",
                          "motor * inverter for the 80 kW check at the pack; the hub motors' own "
                          "efficiency comes from their tables (drivetrain.HubMotor)")
    overhang_front: float = _p(TIRE_RADIUS + 0.700 - 0.025, "m", "estimate",
                               "wing reach ahead of the front axle: FSAE 2027 T.7.5 limit less ~1 inch, "
                               "as the KS7e package")
    overhang_rear: float = _p(TIRE_RADIUS + 0.250 - 0.025, "m", "estimate",
                              "wing reach behind the rear axle: FSAE 2027 T.7.5 limit less ~1 inch, as "
                              "the KS7e package")
    wheel_inertia: float = _p(wheel_inertia(), "kg m^2", "estimate",
                              "per corner at wheel speed: tire 3.6 kg as a ring bead to tread, 10 in "
                              "wheel 1.9 kg at 115 mm, brake rotor, hub, gearbox carrier (car/nextgen.py "
                              "wheel_inertia); the hub rotor is added by the model x hub_ratio^2")
    rear_driveline_inertia: float = _p(0.01, "kg m^2", "estimate", _NOT_DRIVEN)
    track_front: float = _p(TRACK_FRONT, "m", "estimate",
                            "as Politecnico di Torino's 4WD AMK car (1200 mm, webthesis.biblio.polito.it"
                            "/12761)")
    track_rear: float = _p(TRACK_REAR, "m", "estimate",
                           "30 mm narrower than the front (rear cone clearance); 97.5% of the front, "
                           "the rules ask >= 75%")
    yaw_inertia: float = _p(_B["yaw_inertia"], "kg m^2", "estimate",
                            f"about the CG, with driver: parallel axis over {_BUDGET} plus the sized "
                            "parts' own (boxes)")
    diff_preload: float = _p(15.0, "N m", "estimate", _NOT_DRIVEN)
    diff_lock_drive: float = _p(0.4, "1", "estimate", _NOT_DRIVEN)
    diff_lock_coast: float = _p(0.3, "1", "estimate", _NOT_DRIVEN)
    brake_bias_front: float = _p(round(ideal_brake_bias(), 3), "1", "estimate",
                                 "both axles lock together at 1.3 g (no downforce): front weight + CG "
                                 "height x 1.3 / wheelbase (car/nextgen.py ideal_brake_bias)")
    max_brake_torque: float = _p(1500.0, "N m", "estimate",
                                 "summed over the wheels at full pedal; locks every wheel at ~1.7 g "
                                 "with full downforce at 30 m/s (as Car's, enough)")
    central_drive: bool = _p(False, "", "config", "no EMRAX, chain or diff")
    hub_front: bool = _p(True, "", "config", "a hub motor at each front wheel")
    hub_rear: bool = _p(True, "", "config", "a hub motor at each rear wheel")
    hub_motor: str = _p("dti", "", "config", "dti (F-SiC kit F-MOT) or amk (DD5)")


def nextgen(motor: str = "dti", **overrides) -> NextGen:
    """The next-gen car with these hub motors (its mass, weight split, CG height and yaw
    inertia from budget(motor))."""
    b = budget(motor)
    return dataclasses.replace(NextGen(), hub_motor=motor, mass=b["mass"], front_weight=b["front_weight"],
                               cg_height=b["cg_height"], yaw_inertia=b["yaw_inertia"], **overrides)


def report(motor: str = "dti") -> str:
    """The budget as a table, heaviest first."""
    b = budget(motor)
    lines = [f"{p.mass:6.2f} kg  x {p.x:5.2f}  z {p.z:4.2f}  {p.name}"
             for p in sorted(b["parts"], key=lambda p: -p.mass)]
    lines.append(f"total {b['mass']:.1f} kg ({b['mass'] - DRIVER:.1f} without the driver), front "
                 f"{b['front_weight']:.3f}, CG height {b['cg_height']:.3f} m, Izz {b['yaw_inertia']:.1f} kg m^2, "
                 f"wheel {wheel_inertia():.4f} kg m^2, static corner load front "
                 f"{b['mass'] * G * b['front_weight'] / 2:.0f} N")
    return "\n".join(lines)
