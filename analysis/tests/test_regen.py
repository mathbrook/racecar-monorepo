"""Regen: off is exactly motoring-only, and when on it obeys its limits and the
energy chain (wheels -> diff -> chain -> motor map -> inverter -> cells)."""
import numpy as np
import pandas as pd
import pytest

from kmslap import Car
from kmslap.driving.drive import drive
from kmslap.driving.policies import RegenPolicy
from kmslap.driving.follower import ScriptedDriver
from kmslap.car.powertrain import PACKS, Pack, motor_efficiency_map

# drive 3 s, then off the throttle
DRIVE_THEN_LIFT = lambda: ScriptedDriver(pedal=lambda t: 0.6 if t < 3.0 else 0.0)


def test_off_is_bit_identical():
    a = drive(DRIVE_THEN_LIFT(), Car(), t_max=6.0).df
    b = drive(DRIVE_THEN_LIFT(), Car(), t_max=6.0, regen=RegenPolicy(lift_torque=0.0)).df
    pd.testing.assert_frame_equal(a, b, check_exact=True)


def test_lift_regen_charges_through_the_efficiency_chain():
    car, pack = Car(), Pack(PACKS["cosmx600v"])
    d = drive(DRIVE_THEN_LIFT(), car, pack=pack, t_max=6.0, soc0=0.6,
              regen=RegenPolicy(lift_torque=60.0), log_period=2e-4, driver_period=2e-4).df
    gen = d[(d.t > 3.3) & (d.motor_torque < -1)]
    assert len(gen) > 1000
    assert (gen.bus_i < 0).all() and gen.soc.is_monotonic_increasing
    # DC power = shaft power x motor map x inverter (shaft power negative)
    rpms, torques, eff = motor_efficiency_map("228HV")
    from scipy.interpolate import RegularGridInterpolator
    em = RegularGridInterpolator((rpms, torques), eff)(np.column_stack([gen.motor_rpm, -gen.motor_torque]))
    shaft = gen.motor_torque * gen.motor_rpm * 2 * np.pi / 60
    expected = shaft * em * car.regen_inverter_eff
    np.testing.assert_allclose(gen.bus_v * gen.bus_i, expected, rtol=2e-3)
    assert (-gen.bus_i <= pack.max_charge_current + 1e-9).all()


def test_no_regen_below_min_speed():
    car = Car()
    d = drive(ScriptedDriver(pedal=lambda t: 0.0), car, vx0=6.0, t_max=12.0,
              regen=RegenPolicy(lift_torque=60.0)).df
    slow = d[d.vx < car.regen_min_speed]
    assert len(slow) and (slow.motor_torque.abs() < 1e-9).all()
    assert d.vx.iloc[-1] < car.regen_min_speed            # it did slow down to there


def test_charge_limits():
    car = Car()
    hard = RegenPolicy(lift_torque=230.0)
    # current: the cells' charge peak, past the continuous rating, while its time lasts
    # (100 N m: more locks the rear wheels)
    pack = Pack(PACKS["cosmx600v"])
    lift = RegenPolicy(lift_torque=100.0)
    d = drive(ScriptedDriver(pedal=lambda t: 0.0), car, pack=pack, vx0=34.0, soc0=0.5,
              t_max=1.0, regen=lift).df
    assert -pack.peak_charge_current <= d.bus_i.min() < -1.2 * pack.max_charge_current
    # then the continuous rating
    pack.peak_charge_s = 0.3
    d = drive(ScriptedDriver(pedal=lambda t: 0.0), car, pack=pack, vx0=34.0, soc0=0.5,
              t_max=1.0, regen=lift).df
    used = d[d.charge_peak_used >= 0.3]
    assert len(used) > 10 and used.bus_i.min() == pytest.approx(-pack.max_charge_current, rel=1e-6)
    # voltage: a full pack with a 4.2 V cell ceiling can't take any charge
    full = Pack(PACKS["cosmx600v"], v_cell_max=4.2)
    d = drive(ScriptedDriver(pedal=lambda t: 0.0), car, pack=full, vx0=25.0, soc0=1.0,
              t_max=1.0, regen=hard).df
    assert d.bus_i.min() >= -1e-9 and (d.bus_v <= d.pack_v_oc + 1e-6).all()   # never pushed above OCV


def test_blend_rear_share_cap():
    car = Car()
    pol = RegenPolicy(brake_fraction=1.0, max_rear_brake_share=0.5)
    for brake in (0.1, 0.5, 1.0):
        regen_wheel = pol.blend_torque(brake, car) * car.final_drive / car.driveline_eff
        friction = brake * car.max_brake_torque
        rear = friction * (1 - car.brake_bias_front) + regen_wheel
        assert rear / (friction + regen_wheel) == pytest.approx(0.5, abs=1e-9)


def test_regen_slip_control_keeps_the_rear_from_locking():
    pack = Pack(PACKS["cosmx600v"])
    run = lambda sc: drive(ScriptedDriver(pedal=lambda t: 0.0), Car(), pack=pack, vx0=34.0, soc0=0.5, t_max=2.0,
                           regen=RegenPolicy(lift_torque=230.0, slip_control=sc), log_period=0.01).df
    assert run(False).kappa_rl.min() < -0.9                  # 230 N m of rear regen locks the rear
    held = run(True)
    assert held.kappa_rl.min() > -0.3 and (held.bus_i < -10).mean() > 0.8   # held, and still regenerating


# --- the driverless car's braking, regen first on the hub motors (#557) ---

def _hub_bounds(brake=0.3, vx=15.0, bus_v=560.0, soc=0.6, car=None):
    from kmslap.car.drivetrain import HubMotor, variant
    from kmslap.driving.policies import hub_regen
    car = car or variant("ng_4wd_dti")
    pack = Pack(PACKS["cosmx600v"])
    w = vx / car.tire_radius
    v_oc = pack.series * float(np.interp(soc, pack.ocv_soc, pack.ocv_cell))
    return car, hub_regen(RegenPolicy(blend="first"), brake, car, HubMotor(car.hub_motor), [w] * 4, vx,
                          v_oc, pack.resistance, bus_v, pack)


def test_first_asks_each_axle_its_hydraulic_bias_share():
    car, m = _hub_bounds(brake=0.05)    # 75 N m at the wheels: under every limit
    assert all(x < 0 for x in m)
    wheel = [-x * car.hub_ratio / car.hub_gear_eff for x in m]
    assert sum(wheel) == pytest.approx(0.05 * car.max_brake_torque)
    assert (wheel[0] + wheel[1]) / sum(wheel) == pytest.approx(car.brake_bias_front)


def test_first_is_bounded_as_the_vcu_bounds_it():
    car, slow = _hub_bounds(vx=1.3)                       # EV.3.3.3: none at 5 km/h
    assert slow == (0.0, 0.0, 0.0, 0.0)
    _, high = _hub_bounds(bus_v=600.0)                    # EV.3.3.2: none at 595 V
    assert all(x == 0 for x in high)
    _, hard = _hub_bounds(brake=1.0, vx=25.0)             # the BMS's charge limit
    pack = Pack(PACKS["cosmx600v"])
    w = 25.0 / car.tire_radius * car.hub_ratio
    assert -sum(hard) * w * 0.90 <= pack.max_charge_current * 600 + 1
    # the rear never more than the bias's share
    b = car.brake_bias_front
    assert -(hard[2] + hard[3]) <= -(hard[0] + hard[1]) * (1 - b) / b + 1e-9


def test_first_rwd_emrax_has_no_hub_regen():
    _, m = _hub_bounds(car=Car())
    assert m == (0.0, 0.0, 0.0, 0.0)


def test_hydraulic_after_takes_the_rest():
    from kmslap.car.drivetrain import variant
    from kmslap.driving.policies import hydraulic_after
    car = variant("ng_4wd_dti")
    assert hydraulic_after(0.4, car, (0, 0, 0, 0)) == pytest.approx(0.4)
    m = -0.2 * car.max_brake_torque / 4 * car.hub_gear_eff / car.hub_ratio
    assert hydraulic_after(0.4, car, (m,) * 4) == pytest.approx(0.2)
    assert hydraulic_after(0.1, car, (m,) * 4) == 0.0
    assert hydraulic_after(0.0, car, (m,) * 4) == 0.0


def test_first_charges_the_pack_and_brakes_as_hard():
    """A hub car braking from 20 m/s: regen first charges the pack, and the car slows as it does
    on its hydraulics alone (the hydraulics take what regen doesn't)."""
    from kmslap.car.drivetrain import variant
    car = variant("ng_4wd_dti")
    brake = lambda: ScriptedDriver(pedal=lambda t: 0.0, brake=lambda t: 0.3)
    kw = dict(t_max=2.0, vx0=20.0, soc0=0.6, log_period=0.01)
    hyd = drive(brake(), car, **kw).df
    first = drive(brake(), car, regen=RegenPolicy(blend="first"), **kw).df
    assert first.soc.iloc[-1] > first.soc.iloc[0]
    assert (first.bus_i < -1).any()
    assert first.vx.iloc[-1] == pytest.approx(hyd.vx.iloc[-1], abs=0.5)


def _rear_bounds(brake=0.1, vx=20.0, bus_v=500.0, soc=0.6, hydraulic=None, decel=None, rpm=None):
    """rwd_emrax's EMRAX regen, blend="first" (#580), at vx with the hydraulics at `hydraulic` N m
    (default: the whole brake, as at its onset), decelerating at `decel` (default: what the brake
    gives)."""
    from kmslap.car.powertrain import MotorMap
    from kmslap.driving.policies import rear_regen
    car, pack = Car(), Pack(PACKS["cosmx600v"])
    v_oc = pack.series * float(np.interp(soc, pack.ocv_soc, pack.ocv_cell))
    rpm = vx / car.tire_radius * car.final_drive * 60 / (2 * np.pi) if rpm is None else rpm
    held = brake * car.max_brake_torque if hydraulic is None else hydraulic
    a = brake * car.max_brake_torque / (car.mass * car.tire_radius) if decel is None else decel
    return car, rear_regen(RegenPolicy(blend="first"), brake, car, MotorMap("228HV"), rpm, vx, v_oc,
                           pack.resistance, bus_v, pack, held, a)


def test_rear_share_max_is_the_ideal_less_the_margin():
    from kmslap.driving.policies import rear_share_max
    car = Car()
    assert rear_share_max(car, 0.0) == pytest.approx(0.45)
    # the hydraulic bias alone (0.35 rear) is there at 0.587 g: no room for regen past it
    zero = (car.front_weight - 0.05 - (1 - car.brake_bias_front)) / (car.cg_height / car.wheelbase)
    assert zero == pytest.approx(0.587, abs=0.002)
    assert rear_share_max(car, zero * 9.81) == pytest.approx(1 - car.brake_bias_front)


def test_first_rwd_emrax_light_braking_keeps_the_rear_under_its_ideal():
    from kmslap.driving.policies import hydraulic_after_rear, rear_axle_share, rear_share_max
    car, m = _rear_bounds(brake=0.1)                        # 150 N m, 0.23 g
    b, wheels = car.brake_bias_front, 0.1 * car.max_brake_torque
    s = rear_share_max(car, wheels / (car.mass * car.tire_radius))
    k = (s - (1 - b)) / b
    assert rear_axle_share(RegenPolicy(), car, wheels) == pytest.approx(k)
    wheel = -m * car.final_drive / car.driveline_eff
    assert wheel == pytest.approx(wheels * k)
    # the hydraulics the rest: the total as asked, the rear's share of it s
    h = hydraulic_after_rear(0.1, car, m) * car.max_brake_torque
    assert h + wheel == pytest.approx(wheels)
    assert ((1 - b) * h + wheel) / (h + wheel) == pytest.approx(s)


def test_first_rwd_emrax_medium_and_hard_braking():
    _, light = _rear_bounds(brake=0.1)
    _, medium = _rear_bounds(brake=0.2)                     # 0.47 g: less, as a share too
    assert light < 0 and medium < 0
    assert -medium / 0.2 < -light / 0.1
    assert _rear_bounds(brake=0.3)[1] == 0.0                # 0.70 g: the hydraulic bias alone
    # the VCU's bound on the measured deceleration: light ask, hard stop (the wet, or a slope)
    assert _rear_bounds(brake=0.1, decel=0.6 * 9.81)[1] == 0.0


def test_first_rwd_emrax_is_bounded_as_the_vcu_bounds_it():
    assert _rear_bounds(vx=1.3)[1] == 0.0                   # EV.3.3.3
    assert _rear_bounds(bus_v=600.0)[1] == 0.0              # EV.3.3.2
    assert _rear_bounds(hydraulic=0.0)[1] == 0.0            # no hydraulics: no room at the rear
    assert _rear_bounds(rpm=-3000.0)[1] == 0.0              # turning backwards
    car, m = _rear_bounds(brake=0.15, vx=25.0, soc=0.2)     # the Cascadia's 60 A
    w = 25.0 / car.tire_radius * car.final_drive
    assert -m * w * 0.90 <= 60 * 600 + 1


def test_first_rwd_emrax_charges_the_pack_and_brakes_as_hard():
    brake = lambda: ScriptedDriver(pedal=lambda t: 0.0, brake=lambda t: 0.1)
    kw = dict(t_max=2.0, vx0=20.0, soc0=0.6, log_period=0.01)
    hyd = drive(brake(), Car(), **kw).df
    first = drive(brake(), Car(), regen=RegenPolicy(blend="first"), **kw).df
    assert first.soc.iloc[-1] > first.soc.iloc[0]
    assert (first.bus_i < 0).any()                          # a kW or so at 0.23 g: a few A
    assert (first.motor_torque < -1).any()
    assert first.vx.iloc[-1] == pytest.approx(hyd.vx.iloc[-1], abs=0.5)
