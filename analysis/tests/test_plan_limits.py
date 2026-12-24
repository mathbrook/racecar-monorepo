"""The plans respect the VCU's power cap and its peak torque."""
import re
from pathlib import Path

import numpy as np
import pytest

from kmslap.car.drivetrain import variant
from kmslap.car.powertrain import PEAK_TORQUE
from kmslap.driving.follower import PathFollower, power_limited_accel
from kmslap.driving.paths import speed_profile

VCU = Path(__file__).resolve().parents[2] / "firmware" / "vcu" / "include"


def test_pedal_full_scale_is_the_vcus_pedal_map():
    # the follower's pedal = torque / peak_torque, and the VCU's pedal map is
    # pedal x MAX_TORQUE_LIMIT_NM
    limit = int(re.search(r"MAX_TORQUE_LIMIT_NM\s+(\d+)", (VCU / "parameters.hpp").read_text()).group(1))
    assert PathFollower.peak_torque == limit


def test_motor_peak_is_the_datasheets_and_the_vcus_motor_table():
    emrax = re.search(r'EMRAX_228_HV\{"[^"]*",\s*([\d.]+)', (VCU / "motors.hpp").read_text()).group(1)
    assert PEAK_TORQUE["228HV"] == float(emrax) == 240.0


def test_power_limited_accel_follows_the_vcu_cap():
    car = variant("rwd_emrax")
    a = power_limited_accel(car, 6.0)
    assert a(5.0) == pytest.approx(6.0)             # grip-limited at low speed
    v = 33.2
    omega = v / car.tire_radius * car.final_drive
    t = min(PEAK_TORQUE["228HV"], car.power_limit * car.motor_eff / omega)
    f = t * car.final_drive * car.driveline_eff / car.tire_radius
    drag = 0.5 * car.rho * car.cda * v * v + car.crr * car.mass * 9.81
    assert a(v) == pytest.approx((f - drag) / car.mass, rel=0.02)
    assert a(v) < 6.0 and a(35.0) < a(v)


def test_speed_profile_with_the_cap_is_slower_than_without():
    car = variant("rwd_emrax")
    from kmslap.events import dv_tracks as D
    line = D.acceleration(car).line
    free = speed_profile(line, 10.0, 6.0, 9.0, v_start=0.0)
    capped = speed_profile(line, 10.0, power_limited_accel(car, 6.0), 9.0, v_start=0.0)
    assert (capped <= free).all() and (capped < free).any()
