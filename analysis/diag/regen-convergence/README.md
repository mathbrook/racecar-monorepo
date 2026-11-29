# 4wd regen plans that don't converge

The scripts and plots here, moved from the import's handoffs (2026-11-29). Run them from
`analysis/` in its dev shell, e.g. `python diag/regen-convergence/diag.py F1_4wd_g90_80`.
- `stall.png`: the best error so far against iteration, every case. v1-v3 are earlier
  versions.
- `diag.py`: re-runs one sweep solve with Ipopt's log. Cases F*, S*, N*, E*, R*.
- `plot_best.py` / `plot_traces.py` / `stats.py`: parse the logs.

The raw logs and R*.pkl are on the desktop, in `user@desktop:~/kmslap-diag/`.
**All desktop runs have finished; nothing is running.**

What was found:
- **Failures:** 4wd_dti at grip 0.90 and 0.95 (80/90 kW) stall at 3,000 iterations.
  They get within ~1e-3 by iteration 200, then never improve.
- **No usable early-stop rule:** converged solves take up to 1,665 iterations. S1 stalled
  1,477 iterations before converging.
- **Iteration cap:** sweeps now stop at 2,000 iterations (committed, `MAX_ITER`).
- **Regen off: converges.** N1 238 iterations (53.70 s), N2 from scratch 977.
- **Ruled out:**
  - the brake/drive constraint (it's active without regen too);
  - widening the hub efficiency `_by_sign` eps from 0.1 to 0.5 or 1.0 (E1/E2 still stall);
  - starting the regen solve from the converged no-regen plan (R1-R3 still stall; R2
    drifted from 52.44 s to 54.13 s).
- **Conclusion:** the regen formulation is ill-conditioned near the optimum.
- **Next suspects**, in `mintime_dt._model`:
  - `sqrt(t² + 1e-4)` in the hub efficiency lookup;
  - the pack charge-power limit;
  - the generating-torque bounds.
  To test without invalidating the plan cache, exec a modified copy of the module from
  diag.py.
- **Proposed practical fix** (not done): if a regen plan fails, `laptime.plan()` falls
  back to solving without regen, and marks the plan as such.
- **Iteration counts aren't reproducible** across thread counts and machines (39 vs 745
  for the same solve), another sign of ill-conditioning.

