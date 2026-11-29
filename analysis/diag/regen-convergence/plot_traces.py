"""Ipopt iteration traces of failed vs converged sweep solves: python -I plot_traces.py DIR OUT.png"""
import pathlib, re, sys
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

ROW = re.compile(r"^\s*(\d+)(r?)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+?)([a-zA-Z]?)\s+(\d+)\s*$")
FAIL, OK, INK, MUTED, GRID = "#eb6834", "#2a78d6", "#1f2328", "#59636e", "#e6e8eb"

def trace(path):
    rows = []
    for line in path.read_text(errors="replace").splitlines():
        m = ROW.match(line)
        if m:
            it, restor, obj, pr, du, mu, d, rg, adu, apr, _, ls = m.groups()
            try:
                rows.append((int(it), restor == "r", float(obj), float(pr), float(du), float(mu), float(apr), int(ls)))
            except ValueError:
                pass
    a = np.array(rows, dtype=float)
    status = re.search(r"== result \{.*'status': '(\w+)'", path.read_text())
    return a, status.group(1) if status else "running"

src, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
cases = {p.stem: trace(p) for p in sorted(src.glob("[FS]*.log"))}
panels = [(3, "constraint violation (inf_pr)", True), (4, "dual infeasibility (inf_du)", True),
          (2, "objective (≈ lap time + smoothing), s", False), (6, "primal step size (alpha_pr)", True)]
fig, axes = plt.subplots(len(panels), 1, figsize=(10, 12), sharex=True)
for ax, (col, title, log) in zip(axes, panels):
    for name, (a, status) in cases.items():
        if not len(a):
            continue
        ok = status == "Solve_Succeeded"
        y = a[:, col]
        if col == 2:                # the objective swings wildly early: show the settled range
            y = np.where(np.abs(y - np.median(y[-50:])) < 10, y, np.nan)
        ax.plot(a[:, 0], y, color=OK if ok else FAIL, lw=1.0 if col == 6 else 1.5, alpha=0.55 if col == 6 else 0.9)
        r = a[:, 1] > 0
        if r.any():
            ax.plot(a[r, 0], y[r], "o", ms=3, mfc="none", mec=INK, mew=0.6)
        if col == 3:
            ax.annotate(name.split("_", 1)[0], (a[-1, 0], y[-1]), xytext=(4, 0), textcoords="offset points",
                        fontsize=8, color=INK, va="center")
    if log:
        ax.set_yscale("log")
    ax.set_title(title, loc="left", fontsize=10, color=INK)
    ax.grid(True, color=GRID, lw=0.6); ax.set_axisbelow(True)
    for s in ("top", "right"):
        ax.spines[s].set_visible(False)
    ax.tick_params(colors=MUTED, labelsize=8)
axes[-1].set_xlabel("Ipopt iteration", color=MUTED)
from matplotlib.lines import Line2D
axes[0].legend([Line2D([], [], color=FAIL, lw=1.5), Line2D([], [], color=OK, lw=1.5),
                Line2D([], [], ls="", marker="o", mfc="none", mec=INK, ms=4)],
               ["did not converge", "converged", "restoration phase"], frameon=False, fontsize=8, loc="upper right")
fig.suptitle("Michigan sweep solves: do the failures show early?", x=0.01, ha="left", fontsize=12, color=INK)
fig.tight_layout()
part = out.with_name(out.stem + ".partial.png")
fig.savefig(part, dpi=130); part.replace(out)
for name, (a, status) in cases.items():
    print(f"{name}: {status}, {len(a)} iterations logged, restoration {int(a[:, 1].sum()) if len(a) else 0}")
