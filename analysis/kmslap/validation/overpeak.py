"""The torque commands above the EMRAX's old 230 N m peak, in the inverter logs, against the
plant's model of them.

    kmslap overpeak --out overpeak/        # table + plot

The VCU commands up to 240 N m (MAX_TORQUE_LIMIT_NM); the EMRAX datasheet's peak is 240 "for
a few seconds". The dyno logs (cardata/dyno/, columns by header name: they differ between
files) have the inverter's commanded torque, torque feedback, Id / Iq, motor speed and bus
voltage, each a sparse signal on its own clock, so each commanded-torque sample is paired with
the other signals interpolated to its time, where one is within PAIR_S.

The model is what the plant does with a command, the same chain in the same order:
    CM (sim/devices CascadiaCm)   torque = clamp(command, EEPROM limit, Iq cap x 1.5 p psi_fw)
                                  Iq = torque / (1.5 p psi_fw)         (CM_* below mirror its params)
    motor map (MotorMap)          torque <= max torque at the motor speed and bus voltage
and is compared with the log's torque feedback and Iq, in two regions of each run: the normal
range (command 100..230) and above the old peak (command over 230). The fit error is the
model's minus the log's, as a bias and an rms, in N m and A.

What the logs show (the summary prints the numbers): the inverter's feedback is the firmware's
own 1.5 p psi_fw Iq to four places (2024 log), so Iq above 230 N m is that line, no flattening;
no pull has the shaft torque past 230 (the dyno's own torque, from wheel power, tops out near
210 N m: above ~2400 rpm the 200-250 V bus limits the torque, below it the pulls start at
870 rpm), so the feedback's 244 N m is the inverter's estimate, not a measured shaft torque.
The datasheet's "few seconds" above peak has no thermal data behind it. The plant models it as a
time cap (CM_PEAK_BUDGET_S, an ESTIMATE): the KS6e log commands over 230 N m in three stretches of
2.0, 2.8 and 3.5 s (8.3 s in 179 s), which the cap must let through; the 5 s default does, and
is otherwise conservative.
The errors are mostly timing: the logs are 2-4 samples a second per signal and the plant lags the
command by torque_tau. The 2023 (228MV, ~200 V bus) pull's over-230 pairs are voltage-limited,
where the map is 10-30% over the dyno's torque (kmslap dyno: "dyno torque / model max torque"
0.75), a map error that is not about the peak.
"""
from dataclasses import dataclass

import numpy as np
import pandas as pd

from kmslap import dirs
from kmslap.validation import dyno

# sim/devices CascadiaCmParams (cascadia_cm.hpp)
CM_POLE_PAIRS = 10
CM_TORQUE_LIMIT_NM = 240.0
# (psi_fw Wb, Iq limit A) by motor. The 228HV's are the CM's defaults. The 2023 KS6e car ran the
# 228MV: ASSUMED its firmware psi is kmslap's Fl and its Iq limit kmslap's I_qmax (the log's Iq
# peaks at 454.3 A against 453)
CM_FIRMWARE = {"228HV": (0.051, 339.0), "228MV": (0.03737, 453.0)}

# The time cap (ESTIMATE, NOT DATA: no thermal data): CascadiaCmParams::peak_hold_nm / peak_budget_s
CM_PEAK_HOLD_NM = 230.0
CM_PEAK_BUDGET_S = 5.0
OLD_PEAK_NM = 230.0
PAIR_S = 0.3          # a sample of each signal must be this close to the command's
RPM_STALE_S = 0.4     # motor speed and bus voltage are sampled more slowly
NORMAL_NM = (100.0, OLD_PEAK_NM)
GLITCH_NM = 1000.0    # torque feedback's filter glitch values are far above any torque


def cm_torque(command, motor: str = "228HV"):
    """The torque the CM controls to: its limit and its Iq cap, either way round."""
    psi, iq_limit = CM_FIRMWARE[motor]
    cap = min(CM_TORQUE_LIMIT_NM, iq_limit * 1.5 * CM_POLE_PAIRS * psi)
    return np.clip(command, -cap, cap)


def stretches_over(run: dyno.Run | str, over: float = CM_PEAK_HOLD_NM) -> list[float]:
    """How long (s) each unbroken stretch of the inverter commanding more than `over` N m lasts.
    The commanded-torque samples are about 0.1 s apart; a stretch runs from its first sample over
    to its last, so it is a lower bound by up to a sample at each end. The KS6e log: 2.0, 2.8 and
    3.5 s, which is what the time cap's budget (CM_PEAK_BUDGET_S) must let through."""
    run = dyno.RUNS[run] if isinstance(run, str) else run
    t, cmd = dyno.signal(dyno.load_inverter(dyno.DYNO / run.inverter_file), "D1_Commanded_Torque")
    out, start, prev = [], None, None
    for ti, on in zip(t, cmd > over):
        if on and start is None:
            start = ti
        elif not on and start is not None:
            out.append(float(prev - start))
            start = None
        prev = ti
    if start is not None:
        out.append(float(prev - start))
    return out


def cm_iq(torque, motor: str = "228HV"):
    return torque / (1.5 * CM_POLE_PAIRS * CM_FIRMWARE[motor][0])


@dataclass
class Pairs:
    run: dyno.Run
    df: pd.DataFrame      # one row per commanded-torque sample


def _at(inv: pd.DataFrame, col: str, t: np.ndarray, tol: float, below: float | None = None):
    """The signal interpolated to t (as validation.dyno does: holding a sparse signal makes
    steps the car didn't have), NaN where no sample is within tol."""
    st, sv = dyno.signal(inv, col)
    if below is not None:
        keep = np.abs(sv) < below
        st, sv = st[keep], sv[keep]
    return np.where(dyno.staleness(t, st) <= tol, np.interp(t, st, sv), np.nan)


def pair(run: dyno.Run | str) -> Pairs:
    from kmslap.car.powertrain import MotorMap

    run = dyno.RUNS[run] if isinstance(run, str) else run
    inv = dyno.load_inverter(dyno.DYNO / run.inverter_file)
    t, cmd = dyno.signal(inv, "D1_Commanded_Torque")
    d = pd.DataFrame({"t": t, "command": cmd})
    d["feedback"] = _at(inv, "D2_Torque_Feedback", t, PAIR_S, GLITCH_NM)
    d["iq"] = _at(inv, "D4_Iq", t, PAIR_S)
    d["id"] = _at(inv, "D3_Id", t, PAIR_S)
    d["rpm"] = _at(inv, "D2_Motor_Speed", t, RPM_STALE_S)
    # the bus voltage the way validation.dyno picks it: the inverter's, else the pack's
    bus_ok = inv.D1_DC_Bus_Voltage.notna().mean() > 0 and inv.D1_DC_Bus_Voltage.dropna().median() > 50
    d["volts"] = _at(inv, "D1_DC_Bus_Voltage" if bus_ok else "Pack_Inst_Voltage", t, RPM_STALE_S)
    d = d.dropna(subset=["feedback", "iq", "rpm", "volts"]).reset_index(drop=True)

    motor = MotorMap(run.motor)
    d["map_max"] = [motor.max_torque(r, v) for r, v in zip(d.rpm, d.volts)]
    d["model_torque"] = np.minimum(cm_torque(d.command, run.motor), d.map_max)
    d["model_iq"] = cm_iq(d.model_torque, run.motor)
    return Pairs(run, d)


def _stats(d: pd.DataFrame) -> dict:
    if d.empty:
        return {"pairs": 0}
    e_t, e_i = d.model_torque - d.feedback, d.model_iq - d.iq
    return {
        "pairs": int(len(d)),
        "command max (N m)": round(float(d.command.max()), 1),
        "feedback max (N m)": round(float(d.feedback.max()), 1),
        "Iq max (A)": round(float(d.iq.max()), 1),
        "feedback / Iq (N m/A)": round(float((d.feedback / d.iq).median()), 4),
        "model torque - feedback bias (N m)": round(float(e_t.mean()), 1),
        "model torque - feedback rms (N m)": round(float(np.sqrt((e_t ** 2).mean())), 1),
        "model Iq - Iq bias (A)": round(float(e_i.mean()), 1),
        "model Iq - Iq rms (A)": round(float(np.sqrt((e_i ** 2).mean())), 1),
    }


def summarize(p: Pairs) -> dict:
    d = p.df
    lo, hi = NORMAL_NM
    normal = d[(d.command >= lo) & (d.command <= hi) & (d.iq > 20)]
    over = d[d.command > OLD_PEAK_NM]
    # the feedback is the firmware's torque from Iq: how exact (pairs with a steady Iq only)
    firm = d[(d.iq > 20) & (d.id.abs() < 400)]
    k = firm.feedback / firm.iq
    return {"run": p.run.name, "motor": p.run.motor,
            "commands over 230 (samples in the log)": int(
                (dyno.signal(dyno.load_inverter(dyno.DYNO / p.run.inverter_file),
                             "D1_Commanded_Torque")[1] > OLD_PEAK_NM).sum()),
            "feedback / Iq, spread of the log (p5..p95)": f"{k.quantile(.05):.3f}..{k.quantile(.95):.3f}"
                                                         if len(k) else "-",
            "model: feedback / Iq": round(1.5 * CM_POLE_PAIRS * CM_FIRMWARE[p.run.motor][0], 4),
            "normal range": _stats(normal), "over 230": _stats(over)}


def plot(ps: list[Pairs], path):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fig, ax = plt.subplots(1, 3, figsize=(15, 4.6))
    for p in ps:
        d = p.df
        ax[0].plot(d.command, d.feedback, ".", ms=3, label=p.run.name)
        ax[1].plot(d.feedback, d.iq, ".", ms=3, label=p.run.name)
        ax[2].plot(d.rpm, d.command, ".", ms=3, label=f"{p.run.name} command")
        ax[2].plot(d.rpm, d.model_torque, "x", ms=3, label=f"{p.run.name} model")
    x = np.array([0, 260.0])
    ax[0].plot(x, x, "k:", label="feedback = command")
    ax[0].axvline(OLD_PEAK_NM, color="0.5", lw=0.8)
    ax[0].set(xlabel="commanded torque (N m)", ylabel="torque feedback (N m)", title="Feedback vs command")
    for m in sorted({p.run.motor for p in ps}):
        ax[1].plot(x, cm_iq(x, m), ":", label=f"CM {m}: Iq = T / (1.5 p {CM_FIRMWARE[m][0]})")
    ax[1].set(xlabel="torque feedback (N m)", ylabel="Iq (A)", title="Iq vs feedback")
    ax[2].set(xlabel="motor rpm", ylabel="N m", title="Command, and the model's torque (CM, then map)")
    for a in ax:
        a.grid(alpha=0.3)
        a.legend(fontsize=7)
    fig.tight_layout()
    fig.savefig(path, dpi=110)
    plt.close(fig)


def run_all(out: str | None = None) -> list[dict]:
    out = dirs.out("overpeak", out)
    ps = [pair(name) for name in dyno.RUNS]
    plot(ps, out / "overpeak.png")
    rows = [summarize(p) for p in ps]
    flat = []
    for r in rows:
        for region in ("normal range", "over 230"):
            flat.append({"run": r["run"], "region": region, **{k: v for k, v in r[region].items()},
                         "feedback / Iq, log p5..p95": r["feedback / Iq, spread of the log (p5..p95)"],
                         "commands over 230 in the log": r["commands over 230 (samples in the log)"]})
    table = pd.DataFrame(flat).set_index(["run", "region"]).T
    table.to_csv(out / "summary.csv")
    print(table.to_string())
    print("\nmodel feedback / Iq = 1.5 p psi_fw: " + ", ".join(f"{m} {1.5 * CM_POLE_PAIRS * v[0]:.4f}" for m, v in CM_FIRMWARE.items()) + " N m/A")
    return rows
