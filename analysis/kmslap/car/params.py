"""Vehicle parameters. Defaults are the current car where known (KS6e-ish, carried
over from accel_weight_transfer.ipynb); anything marked ESTIMATE or PLACEHOLDER has
not been measured. README "Car data to collect" lists everything still to fetch.

TODO(car data): replace the ESTIMATE / PLACEHOLDER values below with the current
car's (see the README list).
"""
import dataclasses
from dataclasses import dataclass, field

G = 9.81
# where each value comes from (export-params writes it next to the value)
SOURCES = {
    "measured": "measured on a car of ours (the note says which test)",
    "datasheet": "from a datasheet (the note cites it)",
    "fitted": "fitted to logged data",
    "estimate": "not measured: a guess, or carried over unverified (ESTIMATE)",
    "placeholder": "a stand-in until the value is known",
    "rule": "set by the FSAE rules",
    "standard": "a physical constant or standard value",
    "config": "a choice: which drivetrain, a policy setting",
    "numerical": "a solver or smoothing setting, not physics",
}
NOTEBOOK = "carried over from accel_weight_transfer.ipynb (KS6e-ish), not re-measured"


def _p(default, unit: str, source: str, note: str = ""):
    """A Car field with its provenance: unit (SI; "1" dimensionless, "" none),
    source (SOURCES) and a note."""
    assert source in SOURCES, source
    return field(default=default, metadata={"unit": unit, "source": source, "note": note})


def provenance(name: str, cls: type = None) -> dict:
    """{"unit", "source", "note"} of a Car field (as cls, a Car subclass such as
    nextgen.NextGen, defines it; Car's by default)."""
    return dict((cls or Car).__dataclass_fields__[name].metadata)


@dataclass
class Car:
    mass: float = _p(285.0, "kg", "estimate", "car + driver; " + NOTEBOOK)
    cg_height: float = _p(0.2751, "m", "estimate", NOTEBOOK)
    wheelbase: float = _p(1.61544, "m", "estimate", NOTEBOOK)
    front_weight: float = _p(0.5, "1", "estimate",
                             "static fraction of weight on the front axle; " + NOTEBOOK)
    tire_radius: float = _p(0.229, "m", "estimate", "loaded radius; " + NOTEBOOK)
    final_drive: float = _p(4.18, "1", "estimate",
                            "motor rev / wheel rev: the VCU's GEAR_RATIO (firmware/vcu/"
                            "include/parameters.hpp); not measured")
    # (since June 2025, kmslap assumed 3.0 before; the report sweeps both)
    driveline_eff: float = _p(0.95, "1", "estimate", "chain + bearings")
    motor_eff: float = _p(0.90, "1", "estimate", "motor * inverter, battery -> shaft")

    # Aero, wing CLOSED (full downforce). The wing can be set open by hand
    # (open_aero()) or switched while driving with DRS (drs_* below, vehicle model).
    # Measured on the KS7e aero tests of 6 July 2024 (same package as the current
    # car; `kmslap aero`, validation/aero.py): downforce from shock pots calibrated by
    # load transfer, ClA 1.69 with 45% on the front; drag from coast-downs, CdA
    # 1.2-1.45 (the absolute value is soft over the 7-13 m/s coasts; 1.30 is the
    # middle). Speeds only reached 19 m/s.
    cda: float = _p(1.30, "m^2", "measured",
                    "KS7e aero tests 2024-07-06, coast-downs: 1.2-1.45, middle taken; wing closed")
    cla: float = _p(1.69, "m^2", "measured",
                    "KS7e aero tests 2024-07-06, shock pots calibrated by load transfer; wing "
                    "closed")
    aero_front: float = _p(0.45, "1", "measured",
                           "KS7e aero tests 2024-07-06; fraction of downforce on the front axle")
    rho: float = _p(1.226, "kg/m^3", "standard", "air density")
    crr: float = _p(0.015, "1", "estimate", "rolling resistance coefficient")
    # the plan-view footprint past the axles (cone hits). FSAE 2027 T.7.5 lets wings reach
    # 700 mm ahead of the front tires and 250 mm behind the rear; ours come within about
    # an inch of both (the user's recollection, not measured: ESTIMATE). Nothing is wider
    # than the tires (T.7.6), so the footprint is CAR_WIDTH wide
    overhang_front: float = _p(0.229 + 0.700 - 0.025, "m", "estimate",
                               "wing reach ahead of the front axle: FSAE 2027 T.7.5 limit less ~1 "
                               "inch (user's recollection)")
    overhang_rear: float = _p(0.229 + 0.250 - 0.025, "m", "estimate",
                              "wing reach behind the rear axle: FSAE 2027 T.7.5 limit less ~1 inch"
                              " (user's recollection)")

    wheel_inertia: float = _p(0.10, "kg m^2", "estimate", "per wheel + tire")
    rear_driveline_inertia: float = _p(0.01, "kg m^2", "estimate",
                                       "sprocket / diff / axle, wheel side")

    # first-order lag on the acceleration used for longitudinal load transfer,
    # standing in for pitch/suspension dynamics. 0 = instantaneous.
    pitch_tau: float = _p(0.05, "s", "estimate",
                          "first-order lag on the acceleration used for longitudinal load transfer")

    # inverter torque response (first-order lag); KS5e logs show 30-60 ms from
    # command to feedback, part of which is logging latency. ESTIMATE
    torque_tau: float = _p(0.03, "s", "estimate",
                           "inverter torque response lag; KS5e logs show 30-60 ms command to "
                           "feedback, part logging latency")

    power_limit: float = _p(80e3, "W", "rule", "at the accumulator, FSAE EV.3.3.1")

    # --- double-track (vehicle.py) only ---
    track_front: float = _p(1.22, "m", "estimate")
    track_rear: float = _p(1.20, "m", "estimate")
    yaw_inertia: float = _p(110.0, "kg m^2", "estimate", "about the CG, with driver")
    roll_stiffness_front: float = _p(0.5, "1", "estimate", "front share of lateral load transfer")
    roll_tau: float = _p(0.05, "s", "estimate", "lag on lateral load transfer (roll)")
    steer_ratio: float = _p(4.5, "1", "estimate", "steering wheel angle / road wheel angle")

    # Drexler FSAE limited slip (clutch pack, ramp angles + preload, adjustable).
    # Locking torque = preload + lock * |input torque| in drive (lock_coast off
    # throttle); a bias ratio TBR is lock = (TBR - 1) / (TBR + 1). ESTIMATE all.
    diff_preload: float = _p(15.0, "N m", "estimate", "Drexler LSD preload across the clutches")
    diff_lock_drive: float = _p(0.4, "1", "estimate", "Drexler LSD locking per input torque, drive")
    diff_lock_coast: float = _p(0.3, "1", "estimate", "Drexler LSD locking per input torque, coast")
    # numerical: the clutches stick below this wheel speed difference. Too small
    # makes the step stiff at dt = 0.2 ms; 2 rad/s is ~0.5 m/s at the tire.
    diff_slip_eps: float = _p(2.0, "rad/s", "numerical",
                              "wheel speed difference below which the clutches stick (sim "
                              "smoothing)")

    brake_bias_front: float = _p(0.65, "1", "estimate", "front share of brake torque")
    max_brake_torque: float = _p(1500.0, "N m", "estimate", "summed over the wheels at full pedal")

    # Regen hardware (used only when drive() is given a RegenPolicy). Motor
    # efficiency comes from the EMRAX map (powertrain.motor_efficiency_map).
    regen_inverter_eff: float = _p(0.97, "1", "estimate", "AC -> DC generating")
    regen_coulombic_eff: float = _p(0.99, "1", "estimate", "charge stored / charge pushed in")
    regen_min_speed: float = _p(5 / 3.6, "m/s", "config", "no regen below (5 km/h, FSAE-style)")
    regen_fade_speed: float = _p(8 / 3.6, "m/s", "config",
                                 "full regen above (8 km/h), linear fade between")

    # Aero with the wing OPEN (DRS, or set open by hand). None = same as closed.
    # ESTIMATE (no DRS run in the tests): the measured package (ClA ~1.74, CdA ~0.41
    # over the bare car) split as typical, rear wing ~40% of its downforce and ~60% of
    # its drag, and opening removes ~2/3 of the rear wing's both (Monash / Princeton
    # FSAE DRS figures); the lost downforce comes off the rear axle. TODO(car data)
    drs_cda_open: float | None = _p(1.14, "m^2", "estimate",
                                    "wing open; from typical rear-wing shares (no DRS test)")
    drs_cla_open: float | None = _p(1.22, "m^2", "estimate",
                                    "wing open; from typical rear-wing shares (no DRS test)")
    drs_aero_front_open: float | None = _p(0.62, "1", "estimate",
                                           "wing open; from typical rear-wing shares (no DRS test)")

    # --- drivetrain (car/drivetrain.py: variants with hub motors, and their masses) ---
    central_drive: bool = _p(True, "", "config",
                             "the EMRAX driving the rear wheels through chain + LSD")
    hub_front: bool = _p(False, "", "config", "a hub motor at each front wheel")
    hub_rear: bool = _p(False, "", "config", "a hub motor at each rear wheel")
    hub_motor: str = _p("dti", "", "config", "dti (F-SiC kit F-MOT) or amk (DD5)")
    hub_ratio: float = _p(13.0, "1", "estimate", "hub gearbox reduction, motor rev / wheel rev")
    hub_gear_eff: float = _p(0.97, "1", "estimate", "hub gearbox efficiency")

    def open_aero(self) -> "Car":
        """The car with its wing set open by hand: the open aero as its only config
        (e.g. for the accel event, or a static low-drag endurance setup)."""
        return dataclasses.replace(
            self, cda=_or(self.drs_cda_open, self.cda), cla=_or(self.drs_cla_open, self.cla),
            aero_front=_or(self.drs_aero_front_open, self.aero_front),
            drs_cda_open=None, drs_cla_open=None, drs_aero_front_open=None)

    @property
    def cg_to_front(self) -> float:
        """Distance from the front axle to the CG ("b")."""
        return (1 - self.front_weight) * self.wheelbase

    def rear_load(self, accel: float, v: float) -> float:
        """Rear axle normal force (N) at a given longitudinal acceleration and speed."""
        static = self.mass * G * self.cg_to_front / self.wheelbase
        transfer = self.mass * accel * self.cg_height / self.wheelbase
        downforce = 0.5 * self.rho * self.cla * v * v * (1 - self.aero_front)
        return static + transfer + downforce

    def total_load(self, v: float) -> float:
        return self.mass * G + 0.5 * self.rho * self.cla * v * v

    def drag(self, v: float) -> float:
        return 0.5 * self.rho * self.cda * v * v


def _or(value, default):
    return default if value is None else value
