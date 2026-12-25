#!/usr/bin/env python3
"""The hub motor cars' torque controller's calibration and parity vectors, from kmslap
(analysis/kmslap/vcu/torque_control.py), for ksu_daq_control's port of it
(ksu_daq/control/torque_vectoring.hpp).

Run it with kmslap importable, into a directory outside the repo, then copy the files in
(so kmslap's revision stamp isn't -dirty with the copy):

    cd analysis && nix develop -c python ../software/daq/codegen/gen_torque_control.py /tmp/tc 4wd_dti 4wd_amk
    cp -r /tmp/tc/vehicle_params /tmp/tc/tests ../software/daq/

writes, per vehicle:

  vehicle_params/torque_control/<vehicle>.toml
      what the controller needs beyond vehicle_params/<vehicle>.toml, in its schema: which hub
      motors the car has ([car.hub_positions]), the hub motor's limits and losses ([motor.*],
      kmslap's HubMotor) and the tyre's peak grip, the slip at it and the stiffness to it against
      load ([tire.*], TorqueController._qp_tables of default_tire())
  tests/vectors/torque_control_<mode>_<vehicle>.csv  (mode: yaw, qp)
      a TorqueController with its defaults stepped over seeded scenarios (launch, cornering
      both ways, wheelspin, a planned yaw rate, slow, off the pedal): each row the state it was
      given, the driver's ask at the wheels (pedal x the motors' caps there, as kmslap makes it),
      then its hub commands (N m at each motor) and yaw rate target and moment

Floats are written with repr, so they read back to the same double.
"""
import csv
import math
import sys
from pathlib import Path

import numpy as np

from kmslap.car.drivetrain import HubMotor, motor_sheet, variant
from kmslap.car.export import _rev, _toml
from kmslap.car.powertrain import MotorMap
from kmslap.vcu.torque_control import WHEELS, TorqueController, VehicleState

STEPS = 300  # per scenario, at the controller's 10 ms


def calibration_toml(name: str, car, ctl: TorqueController) -> str:
    hub = HubMotor(car.hub_motor)
    dti = motor_sheet("dti")
    iron = np.array(dti["iron_w_vs_rpm"], float)
    cu = np.array(dti["copper_w_vs_arms"], float)
    positions = [float(bool(ctl.hubs[w])) for w in WHEELS]
    entries = [
        ("car", "hub_positions", positions, "1", "config", "a hub motor at fl, fr, rl, rr (1) or not (0)"),
        ("motor", "peak_torque", float(hub.peak_torque), "N m", "datasheet", f"{hub.name}, at the shaft"),
        ("motor", "peak_power", float(hub.peak_power), "W", "datasheet", "constant power above it"),
        ("motor", "max_rpm", float(hub.max_rpm), "rpm", "datasheet", "no torque at or past it"),
        ("motor", "inverter_eff", float(hub.inverter_eff), "1", "datasheet", "the inverter's efficiency"),
        ("motor", "torque_constant", float(hub._kt), "N m/A", "datasheet", "the DTI F-MOT's (the loss tables')"),
        ("motor", "torque_scale", float(hub._t_scale), "1", "estimate",
         "DTI F-MOT peak torque / this motor's: its losses are the F-MOT's at the same fraction"),
        ("motor", "speed_scale", float(hub._n_scale), "1", "estimate", "DTI F-MOT max speed / this motor's"),
        ("motor", "power_scale", float(hub._p_scale), "1", "estimate", "this motor's peak power / the F-MOT's"),
        ("motor", "iron_rpm", list(iron[:, 0]), "rpm", "datasheet", "F-MOT iron losses: speeds"),
        ("motor", "iron_w", list(iron[:, 1]), "W", "datasheet", "F-MOT iron losses"),
        ("motor", "copper_arms", list(cu[:, 0]), "A", "datasheet", "F-MOT copper losses: phase current, rms"),
        ("motor", "copper_w", list(cu[:, 1]), "W", "datasheet", "F-MOT copper losses"),
        ("tire", "fz", list(ctl.fz_grid), "N", "config", "the wheel loads the tables are at"),
        ("tire", "kappa_peak", list(ctl.kappa_opt), "1", "fitted", "the slip at the peak (default_tire)"),
        ("tire", "mu_peak", list(ctl.mu_peak), "1", "fitted", "peak longitudinal grip (default_tire)"),
        ("tire", "c_kappa", list(ctl.c_kappa), "N", "fitted", "Fx at the peak slip / that slip: the QP's linear tyre"),
    ]
    lines = ["schema = 1", f"vehicle = {_toml(name)}",
             f"generated_by = {_toml(f'software/daq/codegen/gen_torque_control.py, kmslap {_rev()}')}"]
    for section, key, value, unit, source, note in entries:
        value = [float(v) for v in value] if isinstance(value, list) else float(value)
        lines += ["", f"[{section}.{key}]", f"value = {_toml(value)}", f"unit = {_toml(unit)}",
                  f"source = {_toml(source)}", f"note = {_toml(note)}"]
    return "\n".join(lines) + "\n"


def scenarios(car, seed: int):
    """(name, step(i, rng) -> state fields) for each scenario: smooth seeded inputs."""
    r = car.tire_radius

    def smooth(rng, n, scale, tau=30):
        x, out = 0.0, []
        for _ in range(n):
            x += (-x / tau) + scale * rng.normal() / math.sqrt(tau)
            out.append(x)
        return np.array(out)

    rng = np.random.default_rng(seed)
    rows = []

    def add(name, pedal, steer, vx, yaw_rate, ax, ay, slip, plan=None):
        for i in range(STEPS):
            om = tuple(vx[i] * (1 + slip[w][i]) / r for w in range(4))
            p = None if plan is None else (plan[0][i], plan[1][i])
            rows.append((name, VehicleState(pedal=float(np.clip(pedal[i], 0, 1)), brake=0.0, steer=float(steer[i]),
                                            omegas=om, vx=float(vx[i]), yaw_rate=float(yaw_rate[i]), ax=float(ax[i]),
                                            bus_v=500.0, ay=float(ay[i]), plan=p)))

    n = STEPS
    t = np.arange(n) * 0.01
    # a launch: full pedal, the rears spinning up, then a little steer
    vx = np.minimum(0.2 + 12 * t, 30)
    add("launch", np.minimum(t / 0.1, 1), 0.01 * smooth(rng, n, 1), vx, 0.02 * smooth(rng, n, 1),
        12 + smooth(rng, n, 1), 0.5 * smooth(rng, n, 1),
        [0.03 + 0.02 * np.abs(smooth(rng, n, 1)), 0.03 + 0.02 * np.abs(smooth(rng, n, 1)),
         0.05 + 0.15 * np.abs(np.sin(3 * t)), 0.05 + 0.12 * np.abs(np.sin(3 * t + 0.4))])
    # corners both ways: the yaw rate lagging and overshooting the steer's, part pedal
    for sign in (1, -1):
        steer = sign * (0.08 + 0.03 * np.sin(2 * t))
        vx = 14 + 2 * np.sin(t) + smooth(rng, n, 0.3)
        ref = vx * steer / car.wheelbase
        yaw = ref * (0.8 + 0.4 * np.sin(5 * t)) + 0.05 * smooth(rng, n, 1)
        add(f"corner{'+' if sign > 0 else '-'}", 0.4 + 0.3 * np.sin(1.5 * t) ** 2, steer, vx, yaw,
            2 + smooth(rng, n, 1), vx * yaw, [0.02 + 0.06 * np.abs(smooth(rng, n, 1)) for _ in range(4)])
    # power oversteer: yawing past the target, the rears spinning
    steer = 0.06 + 0.0 * t
    vx = 18 + 0.5 * smooth(rng, n, 1)
    yaw = vx * steer / car.wheelbase * (1.4 + 0.3 * np.sin(4 * t))
    add("oversteer", 0.6 + 0.0 * t, steer, vx, yaw, 3 + smooth(rng, n, 1), vx * yaw,
        [0.02 + 0.0 * t, 0.02 + 0.0 * t, 0.12 + 0.1 * np.abs(np.sin(6 * t)), 0.15 + 0.1 * np.abs(np.sin(6 * t))])
    # a planned yaw rate (the stack's), the steer wandering off the plan's
    plan_steer = 0.05 * np.sin(0.8 * t)
    vx = 12 + smooth(rng, n, 0.5)
    plan_yaw = vx * plan_steer / car.wheelbase * 1.1
    steer = plan_steer + 0.01 * smooth(rng, n, 1)
    yaw = plan_yaw + 0.05 * smooth(rng, n, 1)
    add("plan", 0.5 + 0.2 * np.sin(t), steer, vx, yaw, 1 + smooth(rng, n, 1), vx * yaw,
        [0.03 + 0.03 * np.abs(smooth(rng, n, 1)) for _ in range(4)], plan=(plan_steer, plan_yaw))
    # slow (no yaw control below 3 m/s), then off the pedal while turning
    vx = 0.5 + 4 * t
    add("slow", 0.8 + 0.0 * t, 0.2 * np.sin(2 * t), vx, 0.3 * np.sin(2 * t), 4 + smooth(rng, n, 1),
        smooth(rng, n, 1), [0.1 * np.abs(smooth(rng, n, 1)) for _ in range(4)])
    vx = 15 - 2 * t
    steer = 0.07 + 0.0 * t
    add("coast", np.maximum(0.3 - t, 0), steer, vx, vx * steer / car.wheelbase * 0.9, -2 + smooth(rng, n, 1),
        vx * vx * steer / car.wheelbase * 0.9, [0.01 * smooth(rng, n, 1) for _ in range(4)])
    return rows


HEADER = (["pedal", "ask", "steer", *(f"omega_{w}" for w in WHEELS), "vx", "yaw_rate", "ax", "ay", "plan_steer",
           "plan_yaw"] + [f"motor_{w}" for w in WHEELS] + ["yaw_ref", "yaw_moment"])


def vectors(car, mode: str, seed: int):
    ctl = TorqueController(car, MotorMap("228HV"), mode)
    out = []
    for _, s in scenarios(car, seed):
        om = dict(zip(WHEELS, s.omegas))
        cap = sum(ctl._hub_cap(om[w]) for w in WHEELS if ctl.hubs[w])
        _, cmds = ctl(s)
        plan = s.plan if s.plan is not None else (math.nan, math.nan)
        out.append([s.pedal, s.pedal * cap, s.steer, *s.omegas, s.vx, s.yaw_rate, s.ax, s.ay, *plan, *cmds,
                    ctl.log["yaw_ref"], ctl.log["yaw_moment"]])
    if mode == "qp":
        assert ctl.log["qp_fail"] == 0, f"{ctl.log['qp_fail']} QP failures"
    return out


def write_csv(path: Path, rows):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as fh:
        w = csv.writer(fh, lineterminator="\n")
        w.writerow(HEADER)
        w.writerows([repr(float(x)) for x in row] for row in rows)


def main(out: str, names):
    root = Path(out)
    for name in names:
        car = variant(name)
        if car.central_drive or not (car.hub_front or car.hub_rear):
            raise SystemExit(f"{name}: not a hub motor car without a central motor")
        ctl = TorqueController(car, MotorMap("228HV"), "qp")
        p = root / "vehicle_params" / "torque_control" / f"{name}.toml"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(calibration_toml(name, car, ctl))
        for mode in ("yaw", "qp"):
            write_csv(root / "tests" / "vectors" / f"torque_control_{mode}_{name}.csv", vectors(car, mode, seed=0))
        print(f"  {name}: {p.relative_to(root)}, tests/vectors/torque_control_{{yaw,qp}}_{name}.csv")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    main(sys.argv[1], sys.argv[2:])
