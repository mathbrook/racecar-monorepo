import pathlib, sys, numpy as np
sys.argv = ["x", sys.argv[1], "/dev/null"]
src = pathlib.Path(sys.argv[1])
exec(open(pathlib.Path(__file__).parent / "plot_traces.py").read().split("src, out =")[0])
for p in sorted(src.glob("[FS]*.log")):
    a, st = trace(p)
    it, r, obj, pr, du = a[:, 0], a[:, 1], a[:, 2], a[:, 3], a[:, 4]
    # how close to converged: the worse of the two infeasibilities (tol 1e-6)
    err = np.maximum(pr, du)
    best = np.argmin(err)
    win = [f"{np.min(pr[max(0, k-500):k]):.0e}" if k <= len(pr) else "  -  " for k in (500, 1000, 1500, 2000, 2500, 3000)]
    print(f"{p.stem[:14]:14s} {st[:10]:10s} best max(pr,du) {err[best]:.1e} at it {int(it[best])} (obj {obj[best]:.2f}) | min inf_pr per 500-window: {' '.join(win)}")
print("\nlongest run of iterations without a new best max(inf_pr, inf_du) (by 2x):")
for p in sorted(src.glob("[FS]*.log")):
    a, st = trace(p)
    err = np.maximum(a[:, 3], a[:, 4]); best, since, longest, at = np.inf, 0, 0, 0
    for i, e in enumerate(err):
        if e < best / 2:
            best, since = e, 0
        else:
            since += 1
            if since > longest: longest, at = since, i
    print(f"  {p.stem[:14]:14s} {longest:5d} (ending at it {at}), final best {best:.1e}")
