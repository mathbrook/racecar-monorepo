"""Running best of max(inf_pr, inf_du) per solve: python -I plot_best.py DIR OUT.png"""
import pathlib, sys, numpy as np
src, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
argv = sys.argv; sys.argv = ["x", str(src), "/dev/null"]
exec(open(pathlib.Path(__file__).parent / "plot_traces.py").read().split("src, out =")[0])
names = {"F1": "4wd grip 0.90, 80 kW", "F2": "4wd grip 0.95, 80 kW", "F3": "4wd grip 0.90, 90 kW",
         "F4": "rwd grip 0.80, 100 kW (infeasible)", "S1": "4wd grip 0.85, 140 kW", "S2": "4wd grip 0.85, 80 kW",
         "S3": "rwd grip 0.85, 120 kW", "S4": "4wd grip 0.85, 90 kW",
         "N1": "F1, regen off (same start)", "N2": "F1, regen off (from scratch)",
         "E1": "F1, switch 0.5 N m", "E2": "F1, switch 1.0 N m",
         "R1": "F1, regen from the no-regen plan", "R2": "F2, regen from the no-regen plan", "R3": "F3, regen from the no-regen plan"}
CHAIN = "#e87ba4"
WIDE = "#eda100"
NOREGEN = "#1baf7a"
fig, ax = plt.subplots(figsize=(10, 5.5))
ax.axhline(1e-6, color=MUTED, lw=1, ls=(0, (4, 3)))
ax.text(3050, 1e-6, "tolerance", color=MUTED, fontsize=8, va="center")
ax.axvline(2000, color=MUTED, lw=1, ls=(0, (4, 3)))
ax.text(2015, 1e-5, "new cap: 2000", color=MUTED, fontsize=8)
stalled = []
for p in sorted(src.glob("[FSNER]*.log")):
    a, st = trace(p)
    best = np.minimum.accumulate(np.maximum(a[:, 3], a[:, 4]))
    ok = st == "Solve_Succeeded"
    c = NOREGEN if p.stem[0] == "N" else WIDE if p.stem[0] == "E" else CHAIN if p.stem[0] == "R" else OK if ok else FAIL
    ax.plot(a[:, 0], best, color=c, lw=2.5 if p.stem[0] == "N" else 2, solid_capstyle="round")
    ax.plot(a[-1, 0], best[-1], "o", ms=6, color=c, mec="white", mew=1.5)
    k = p.stem[:2]
    if a[-1, 0] >= 2990:                # stalled to the end: labelled together below
        stalled.append((best[-1], k, c)); continue
    dy = {"F1": 2.2, "F2": 1.0, "F3": 0.45, "S3": 0.45, "S4": 1.6, "N1": 0.3, "N2": 0.4, "S2": 4.0, "F1": 3.5, "F2": 1.9, "F3": 0.45, "E1": 1.0, "E2": 0.55}.get(k, 1.0)
    ax.annotate(f"{k}  {names[k]}", (a[-1, 0], best[-1] * dy), xytext=(6, 0), textcoords="offset points",
                fontsize=8, color=INK, va="center")
top = np.log10(max(y for y, _, _ in stalled)) + 0.9
for i, (y, k, c) in enumerate(sorted(stalled, reverse=True)):
    ly = 10 ** (top - 0.32 * i)
    ax.annotate(f"{k}  {names[k]}", (3000, y), xytext=(3080, ly), textcoords="data", fontsize=8, color=INK,
                va="center", arrowprops=dict(arrowstyle="-", color=c, lw=0.8, shrinkA=0, shrinkB=3))
ax.set_yscale("log"); ax.set_xlim(-30, 3850)
ax.set_xlabel("Ipopt iteration", color=MUTED); ax.set_ylabel("best max(inf_pr, inf_du) so far", color=MUTED)
ax.grid(True, color=GRID, lw=0.6); ax.set_axisbelow(True)
for s in ("top", "right"):
    ax.spines[s].set_visible(False)
ax.tick_params(colors=MUTED, labelsize=8)
from matplotlib.lines import Line2D
ax.legend([Line2D([], [], color=FAIL, lw=2), Line2D([], [], color=OK, lw=2), Line2D([], [], color=NOREGEN, lw=2.5), Line2D([], [], color=WIDE, lw=2), Line2D([], [], color=CHAIN, lw=2)],
          ["did not converge", "converged", "F1 with regen off: converged", "F1, regen on, switch widened: did not converge", "regen on, from the converged no-regen plan: did not converge"],
          frameon=False, fontsize=8, loc="upper right")
ax.set_title("4wd at grip 0.90-0.95 stalls with regen on. "
             "Regen off converges. Regen on still stalls with a wider efficiency switch,\n"
             "and when started from the converged no-regen plan.", loc="left", fontsize=11, color=INK)
fig.tight_layout()
part = out.with_name(out.stem + ".partial.png"); fig.savefig(part, dpi=130); part.replace(out)
