"""Lap time against the accumulator's power limit (and the tires' grip): minimum-time
plans (events/laptime.plan, cached) per drivetrain, power and grip. FSAE caps the power
at 80 kW (EV.3.3.1); past it this is a what-if, held only by the motors' torque curves
(the lap models don't limit the pack's discharge current).

Each drivetrain and grip is a chain of solves up the power steps, each started from the
step below's plan: a small change from a converged plan, where a solve from the
quasi-steady line can stall (120 kW did). The plan's lap time is what the car can do;
a driver's lap adds tracking (kmslap laptime drives them).

Sweep solves stop at MAX_ITER iterations: of 92 converged plans the slowest took 1665,
and every one that failed ran to the 3000 limit (~40 min each), so a stop at 2000
loses no converged plan and saves a third of each failure."""
import os
from pathlib import Path

import numpy as np
import pandas as pd

MAX_ITER = 2000


def _plan(track_name, drivetrain, grip, kw, margin, step, soc, warm=None, label=""):
    """The plan at these settings (laptime.plan: cached on whichever machine runs it),
    and its cache file name (to store it under on the coordinator)."""
    import dataclasses
    from kmslap.car.drivetrain import variant
    from kmslap.events import track as T
    from kmslap.events.laptime import cache_path, plan

    base = variant(drivetrain)
    car = dataclasses.replace(base, power_limit=kw * 1e3)
    track = T.TRACK_NAMES[track_name]()
    regen = bool(base.hub_front or base.hub_rear)
    p = plan(track, grip, margin, step, car, regen=regen, soc=soc, warm=warm, max_iter=MAX_ITER,
             label=label or f"{track.name} {drivetrain} {kw:g} kW, grip {grip:.0%}")
    return p, cache_path(track, grip, margin, step, car, regen, soc).name


def task_bases(args) -> dict:
    """(a cluster task) One drivetrain's plans at the lowest power across the grips: the
    usual grip first, then outward, each from its neighbour. {grip: (plan, cache name)}."""
    track_name, drivetrain, grips, p0, margin, step, soc = args
    usual = min(grips, key=lambda g: abs(g - 0.85))
    out = {usual: _plan(track_name, drivetrain, usual, p0, margin, step, soc)}
    for side in (sorted(g for g in grips if g > usual), sorted((g for g in grips if g < usual), reverse=True)):
        warm = out[usual][0]
        for g in side:
            out[g] = _plan(track_name, drivetrain, g, p0, margin, step, soc,
                           warm=warm if warm.stats["success"] else None)
            if out[g][0].stats["success"]:
                warm = out[g][0]
    return out


def task_chain(args) -> list:
    """(a cluster task) One drivetrain and grip up the power steps, each plan started from
    the one below (the first from `start`, its lowest-power plan, which re-solves in a few
    iterations where it isn't cached). [(row, plan, cache name)]."""
    track_name, drivetrain, grip, powers, margin, step, soc, start = args
    out, warm = [], start
    for kw in powers:
        p, name = _plan(track_name, drivetrain, grip, kw, margin, step, soc, warm=warm)
        ok = bool(p.stats["success"])
        out.append((dict(drivetrain=drivetrain, grip=grip, power_kw=kw, lap_time=p.lap_time, converged=ok,
                         iterations=p.stats.get("iterations"), v_max=float(np.max(p.v))), p, name))
        if ok:
            warm = p
    return out


def sweep(track_name: str = "michigan2026", drivetrains=("rwd_emrax", "4wd_dti"),
          powers=(80, 90, 100, 110, 120, 140), grips=(0.85,), margin: float = 0.15,
          step: float = 2.0, soc: float = 1.0, hosts: dict | None = None, threads: int = 2) -> pd.DataFrame:
    """A row per drivetrain, grip and power (kW): the plan's lap time, whether it
    converged. First each drivetrain's lowest-power plans across the grips, then every
    drivetrain and grip's chain up the powers, spread over `hosts` ({"local" or an ssh
    host: workers}, as ops.dispatch.choose gives; None: this machine) with `threads` OMP
    threads a worker. Every plan lands in this machine's plan cache."""
    from kmslap.events.laptime import CACHE, store
    from kmslap.ops.cluster import Cluster

    powers = sorted(powers)
    hosts = hosts or {"local": max(1, (os.cpu_count() or 1) // threads)}
    remotes = {h: n for h, n in hosts.items() if h != "local"}
    keep = lambda p, name: store(CACHE / name, p) if not (CACHE / name).exists() else None
    with Cluster(local_workers=hosts.get("local", 0), remotes=remotes, threads=threads) as c:
        bases = c.map("kmslap.events.power_sweep:task_bases",
                      [(track_name, d, tuple(grips), powers[0], margin, step, soc) for d in drivetrains],
                      labels=[f"{d} {powers[0]:g} kW, grips" for d in drivetrains],
                      title=f"{track_name}: lowest-power plans across grips")
        for b in bases:
            for p, name in b.values():
                keep(p, name)
        chains = [(d, g) for d in drivetrains for g in grips]
        results = c.map("kmslap.events.power_sweep:task_chain",
                        [(track_name, d, g, tuple(powers), margin, step, soc, bases[drivetrains.index(d)][g][0])
                         for d, g in chains],
                        labels=[f"{d} grip {g:.0%}, {powers[0]:g}-{powers[-1]:g} kW" for d, g in chains],
                        title=f"{track_name}: power chains")
    rows = []
    for chain in results:
        for row, p, name in chain:
            keep(p, name)
            rows.append(row)
    return pd.DataFrame(rows)


# categorical slots in fixed order (one per drivetrain variant, as car/drivetrain lists
# them), and a one-hue sequential ramp light -> dark for the contours
SERIES = ["#2a78d6", "#eb6834", "#1baf7a", "#eda100", "#e87ba4"]
DRIVETRAINS = ["rwd_emrax", "awd_emrax_dti", "awd_emrax_amk", "4wd_dti", "4wd_amk"]
SEQUENTIAL = ["#cde2fb", "#9ec5f4", "#6da7ec", "#3987e5", "#256abf", "#184f95", "#0d366b"]
INK, MUTED, GRID = "#0b0b0b", "#52514e", "#e4e3df"


def _style(ax):
    ax.grid(True, color=GRID, linewidth=0.6)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(MUTED)
    ax.tick_params(colors=MUTED, labelsize=9)


def _save(fig, path: Path):
    """Rendered to a partial file, renamed when done."""
    part = path.with_name(path.stem + ".partial" + path.suffix)
    fig.savefig(part, dpi=150, bbox_inches="tight", facecolor="white")
    part.replace(path)


def plot(df: pd.DataFrame, out: Path, track_name: str) -> list[Path]:
    """lap_time_vs_power.png (a line per drivetrain, at the usual grip or the one
    nearest it); with several grips, power_grip_contours.png (seconds gained over power
    and grip, a panel per drivetrain, one colour scale)."""
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    written = []
    g0 = min(df.grip.unique(), key=lambda g: abs(g - 0.85))
    fig, ax = plt.subplots(figsize=(8, 5))
    for d, rows in df[df.grip == g0].groupby("drivetrain", sort=False):
        rows = rows.sort_values("power_kw")
        c = SERIES[DRIVETRAINS.index(d) % len(SERIES)] if d in DRIVETRAINS else MUTED
        ax.plot(rows.power_kw, rows.lap_time, color=c, linewidth=2, label=d)
        ok = rows[rows.converged]
        ax.plot(ok.power_kw, ok.lap_time, "o", color=c, markersize=7, markeredgecolor="white", markeredgewidth=1.5)
        bad = rows[~rows.converged]
        ax.plot(bad.power_kw, bad.lap_time, "o", markerfacecolor="white", markeredgecolor=c, markersize=7,
                markeredgewidth=1.5)
        last = rows.iloc[-1]
        ax.annotate(f"{d}  {last.lap_time:.2f} s", (last.power_kw, last.lap_time), xytext=(6, 0),
                    textcoords="offset points", va="center", fontsize=9, color=INK)
    ax.axvline(80, color=MUTED, linewidth=1, linestyle="--")
    ax.annotate("FSAE limit (EV.3.3.1)", (80, ax.get_ylim()[1]), xytext=(4, -12), textcoords="offset points",
                fontsize=8, color=MUTED)
    _style(ax)
    ax.set_xlabel("accumulator power limit, kW", color=INK)
    ax.set_ylabel("planned lap time, s", color=INK)
    ax.set_title(f"{track_name}: planned lap time vs power limit (grip {g0:.0%})", color=INK, fontsize=11, loc="left")
    ax.legend(frameon=False, fontsize=9, loc="upper right")
    if (~df.converged).any():
        ax.text(0, -0.14, "hollow: the solver didn't converge (lap time not trustworthy)", transform=ax.transAxes,
                fontsize=8, color=MUTED)
    path = out / "lap_time_vs_power.png"
    _save(fig, path)
    plt.close(fig)
    written.append(path)

    if df.grip.nunique() > 1:
        from matplotlib.colors import LinearSegmentedColormap
        drivetrains = list(dict.fromkeys(df.drivetrain))
        fig, axes = plt.subplots(1, len(drivetrains), figsize=(5.2 * len(drivetrains), 4.4), squeeze=False,
                                 sharey=True)
        # seconds gained on each drivetrain's own plan at the lowest power and the usual
        # grip: one scale that resolves every panel (their lap times differ by seconds)
        good = df[df.converged].copy()
        p0 = good.power_kw.min()
        base = {d: r[r.power_kw == p0].set_index("grip").lap_time for d, r in good.groupby("drivetrain")}
        good["gain"] = [base[r.drivetrain].iloc[np.argmin(np.abs(base[r.drivetrain].index - g0))] - r.lap_time
                        if len(base[r.drivetrain]) else np.nan for r in good.itertuples()]
        top = np.nanmax(good.gain)
        lo = min(0.0, np.nanmin(good.gain))
        step_s = 0.25 if top - lo <= 3 else 0.5
        levels = np.arange(np.floor(lo / step_s) * step_s, top + step_s, step_s)
        cmap = LinearSegmentedColormap.from_list("seq", SEQUENTIAL)          # more gained: darker
        for ax, d in zip(axes[0], drivetrains):
            t = good[good.drivetrain == d].pivot_table(index="grip", columns="power_kw", values="gain")
            P, G = np.meshgrid(t.columns.to_numpy(float), t.index.to_numpy(float))
            cs = ax.contourf(P, G * 100, t.to_numpy(), levels=levels, cmap=cmap)
            lines = ax.contour(P, G * 100, t.to_numpy(), levels=levels[1::2], colors="white", linewidths=0.8,
                               negative_linestyles="solid")
            ax.clabel(lines, fmt="%.1f s", fontsize=8, colors=INK)
            ax.plot(P.ravel(), G.ravel() * 100, ".", color=INK, markersize=3)
            ax.axvline(80, color=INK, linewidth=1, linestyle="--")
            _style(ax)
            ax.grid(False)
            ax.set_title(f"{d} (base {base[d].iloc[np.argmin(np.abs(base[d].index - g0))]:.2f} s)",
                         color=INK, fontsize=10, loc="left")
            ax.set_xlabel("power limit, kW", color=INK)
        axes[0][0].set_ylabel("plan grip, % of the tires'", color=INK)
        bar = fig.colorbar(cs, ax=axes[0].tolist(), shrink=0.9, format="%.2f")
        bar.set_label(f"s faster than the {p0:g} kW, {g0:.0%} grip plan", color=INK)
        fig.suptitle(f"{track_name}: lap time gained over power limit and grip (plans)", color=INK, fontsize=11,
                     x=0.02, ha="left")
        path = out / "power_grip_contours.png"
        _save(fig, path)
        plt.close(fig)
        written.append(path)
    return written


def run(track_name: str = "michigan2026", drivetrains=("rwd_emrax", "4wd_dti"),
        powers=(80, 90, 100, 110, 120, 140), grips=(0.85,), margin: float = 0.15, step: float = 2.0,
        soc: float = 1.0, out: str = "out/power-sweep", remotes=None, threads: int = 2) -> pd.DataFrame:
    """remotes: ssh hosts to use if they're free now (ops.dispatch; None: the default
    remote host; []: this machine only)."""
    from kmslap.ops import dispatch, remote

    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    print("machines:")
    hosts = dispatch.choose([remote.DEFAULT_HOST] if remotes is None else remotes, threads=threads)
    df = sweep(track_name, list(drivetrains), powers, grips, margin, step, soc, hosts, threads)
    df.to_csv(out / "power_sweep.csv", index=False)
    plot(df, out, track_name)
    for (d, g), rows in df.groupby(["drivetrain", "grip"], sort=False):
        laps = "  ".join(f"{r.power_kw:g} kW {r.lap_time:.2f}{'' if r.converged else '?'}" for r in rows.itertuples())
        print(f"  {d}, grip {g:.0%}: {laps}")
    if (~df.converged).any():
        print("  ?: the solver didn't converge")
    return df
