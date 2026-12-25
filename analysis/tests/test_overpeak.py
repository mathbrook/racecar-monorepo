"""The torque commands above the old 230 N m peak: the CM model's chain and the dyno logs."""
import pytest

from kmslap.car.powertrain import MotorMap, PEAK_TORQUE
from kmslap.validation import dyno, overpeak


def test_the_cm_passes_the_vcus_240_and_clamps_beyond():
    assert overpeak.cm_torque(239.9) == pytest.approx(239.9)       # not the old 230
    assert overpeak.cm_torque(300.0) == 240.0
    assert overpeak.cm_torque(-300.0) == -240.0
    assert overpeak.cm_iq(240.0) == pytest.approx(240 / 0.765)      # linear in torque, psi_fw 0.051


def test_the_motor_map_reaches_the_datasheet_peak_at_low_speed():
    assert PEAK_TORQUE["228HV"] == 240.0
    assert MotorMap("228HV").max_torque(1000.0, 300.0) == pytest.approx(240.0, abs=0.5)


def test_the_2024_logs_feedback_is_the_firmwares_line():
    f = dyno.DYNO / "228hv_2024-03-03_inverter.csv"
    if f.stat().st_size < 10_000:
        pytest.skip("the dyno log is a Git LFS pointer here")
    d = overpeak.pair("228hv_2024-03-03").df
    k = (d.feedback / d.iq)[d.iq > 20].median()
    assert k == pytest.approx(1.5 * 10 * 0.051, rel=0.005)


def test_the_time_cap_lets_the_logs_longest_stretch_through():
    f = dyno.DYNO / "ks6e_2023-04-26_inverter.csv"
    if f.stat().st_size < 10_000:
        pytest.skip("the dyno log is a Git LFS pointer here")
    s = overpeak.stretches_over("ks6e_2023-04-26")
    assert len(s) == 3 and max(s) == pytest.approx(3.46, abs=0.1)
    assert overpeak.CM_PEAK_BUDGET_S > max(s)   # the estimate stays above what the car did
