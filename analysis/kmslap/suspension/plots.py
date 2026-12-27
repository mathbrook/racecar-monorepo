"""Plots of a suspension design (matplotlib, PNG): camber / toe / roll centre against
bump and roll, the steering curve, and front-view constructions of each axle."""
from __future__ import annotations

from pathlib import Path

import numpy as np

from kmslap.suspension.geometry import (
    Corner,
    mirror,
    roll_centre,
    steer_curve,
    sweep_bump,
    sweep_roll,
)

SERIES = {"front": "#2a78d6", "rear": "#eb6834"}     # categorical slots 1, 2
INK, MUTED, GRID = "#0b0b0b", "#52514e", "#e4e3df"


def _style(ax, xlabel, ylabel, title):
    ax.set_xlabel(xlabel, color=MUTED, fontsize=9)
    ax.set_ylabel(ylabel, color=MUTED, fontsize=9)
    ax.set_title(title, color=INK, fontsize=10, loc="left")
    ax.grid(True, color=GRID, linewidth=0.6)
    for s in ("top", "right"):
        ax.spines[s].set_visible(False)
    for s in ("left", "bottom"):
        ax.spines[s].set_color(GRID)
    ax.tick_params(colors=MUTED, labelsize=8)


def _plt():
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    return plt


def bump_and_roll(corners: dict, path: Path, travel=30.0, roll_deg=3.0):
    plt = _plt()
    bumps = np.linspace(-travel, travel, 25)
    rolls = np.linspace(-roll_deg, roll_deg, 13)
    fig, axs = plt.subplots(2, 3, figsize=(13, 7), dpi=130)
    for name, c in corners.items():
        col = SERIES[name]
        b = sweep_bump(c, bumps)
        r = sweep_roll(c, rolls)
        axs[0, 0].plot(b["bump"], b["camber"], color=col, lw=2, label=name)
        axs[0, 1].plot(b["bump"], b["toe"], color=col, lw=2, label=name)
        axs[0, 2].plot(b["bump"], b["rc_z"], color=col, lw=2, label=name)
        axs[1, 0].plot(r["roll"], r["camber_left"], color=col, lw=2, label=f"{name}, left")
        axs[1, 0].plot(r["roll"], r["camber_right"], color=col, lw=2, ls="--", label=f"{name}, right")
        axs[1, 1].plot(r["roll"], r["rc_z"], color=col, lw=2, label=name)
        axs[1, 2].plot(r["roll"], r["rc_y"], color=col, lw=2, label=name)
    _style(axs[0, 0], "bump (mm, + up)", "camber (deg)", "Camber in bump")
    _style(axs[0, 1], "bump (mm, + up)", "toe (deg, + in)", "Bump steer")
    _style(axs[0, 2], "bump (mm, + up)", "roll centre height (mm)", "Roll centre in heave")
    _style(axs[1, 0], "body roll (deg, + left side up)", "camber to ground (deg)", "Camber in roll")
    _style(axs[1, 1], "body roll (deg, + left side up)", "roll centre height (mm)", "Roll centre height in roll")
    _style(axs[1, 2], "body roll (deg, + left side up)", "roll centre y (mm, + left)", "Roll centre lateral migration")
    axs[0, 1].set_ylim(-0.1, 0.3)
    for ax in axs.flat:
        ax.legend(fontsize=8, frameon=False, labelcolor=INK)
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)
    return path


def steering(c: Corner, rack_lock: float, path: Path):
    plt = _plt()
    racks = np.linspace(-abs(rack_lock), abs(rack_lock), 25)
    s = steer_curve(c, racks)
    fig, ax = plt.subplots(figsize=(6, 4), dpi=130)
    ax.plot(s[:, 0], s[:, 1], color=SERIES["front"], lw=2, label="left wheel")
    ax.plot(s[:, 0], s[:, 2], color=SERIES["rear"], lw=2, label="right wheel")
    _style(ax, "rack travel (mm, + left)", "road-wheel steer (deg, + left)", "Steering")
    ax.legend(fontsize=8, frameon=False, labelcolor=INK)
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)
    return path


def front_view(corners: dict, path: Path):
    """Each axle from the front: both corners' links, the wheel, the contact -> IC lines
    and the roll centre."""
    plt = _plt()
    fig, axs = plt.subplots(1, len(corners), figsize=(7 * len(corners), 4.2), dpi=130)
    for ax, (name, c) in zip(np.atleast_1d(axs), corners.items()):
        rc, left, _ = roll_centre(c)
        s = left.state
        col = SERIES[name]
        for side in (1, -1):
            P = {k: (v if side > 0 else mirror(v)) for k, v in s.pts.items()}
            def seg(a, b, ax=ax, P=P, **kw):
                ax.plot([P[a][1], P[b][1]], [P[a][2], P[b][2]], **kw)
            for a, b in (("uca_o", "uca_f"), ("uca_o", "uca_r"), ("lca_o", "lca_f"), ("lca_o", "lca_r"),
                         ("uca_o", "lca_o")):
                seg(a, b, color=col, lw=2)
            seg("tr_o", "tr_i", color=MUTED, lw=1.5)
            seg("rod_o", "rod_i", color=INK, lw=1.5)
            seg("rocker_pivot", "rod_i", color=INK, lw=1)
            seg("rocker_pivot", "spring_rocker", color=INK, lw=1)
            seg("spring_rocker", "spring_chassis", color=INK, lw=3, alpha=0.5)
            # the wheel's outline (tyre section) in front view
            wc, R = P["wc"], c.loaded_radius
            ax.add_patch(plt.Rectangle((wc[1] - 99, 0), 198, 2 * R, fill=False, ec=GRID, lw=1))
            ic = left.fvic if side > 0 else mirror(left.fvic)
            ax.plot([P["cp"][1], ic[1]], [P["cp"][2], ic[2]], color=MUTED, lw=0.8, ls=":")
        ax.plot([rc[0]], [rc[1]], "o", color=INK, ms=8)
        ax.annotate(f"roll centre {rc[1]:.0f} mm", (rc[0], rc[1]), (10, 10), textcoords="offset points",
                    fontsize=8, color=INK)
        ax.axhline(0, color=MUTED, lw=0.8)
        ax.set_aspect("equal")
        ax.set_ylim(-20, 640)
        _style(ax, "y (mm)", "z (mm)", f"{name.capitalize()} axle from the front, static")
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)
    return path


def all_plots(corners: dict, rack_lock: float, out: Path):
    out.mkdir(parents=True, exist_ok=True)
    return [bump_and_roll(corners, out / "suspension_bump_roll.png"),
            steering(corners["front"], rack_lock, out / "suspension_steering.png"),
            front_view(corners, out / "suspension_front_view.png")]

