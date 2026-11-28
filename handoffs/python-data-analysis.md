# python-data-analysis (becomes `analysis/`): handoff

Frozen 2026-11-28 at the user's request (monorepo move). Read the repo's own
`HANDOFF.md` too (untracked, at the repo root): it has the longer state and TODO list
from before this session's last part.

## Git state: everything committed and pushed

- `master` is pushed to `mathbrook/python-data-analysis` at **`d73a73f`** ("kmslap
  export-plan"). It includes `c9e01ea`, `83363d0` and `e2296c2`. Nothing tracked is
  uncommitted.
- Left untracked on purpose:
  - `CLAUDE.md` and `HANDOFF.md`: session docs, never committed. They may be worth
    keeping in the monorepo.
  - `GPS_0002.CSV`, `PPS_0002.CSV`, `VN-300-Product-Brief.pdf`,
    `emrax_228_technical_data_4.5.pdf`: never commit these. The PDFs are vendor
    documents; the CSVs are raw logs.
- Tests: 142 passed on the full suite, before the last small change (the per-track
  default for lateral control). Its targeted tests pass.

## Exporters for ksu_daq (the car computer), all in `kmslap/car/`

ksu_daq commits the outputs; neither repo builds the other.

| Command | Writes | Reference in kmslap |
|---|---|---|
| `kmslap export-params [VEH...]` | `vehicle_params/<veh>.toml` (`[car.*]` and `[pack.*]`, each with value, unit, source and note); `vectors/wheel_loads_*.csv`, `pack_solve_*.csv`, `pack_step_*.csv` | `torque_control.wheel_loads`, `Pack.solve_at`, `Pack.step` (match twotrack's pack to ~1e-12) |
| `kmslap export-plant [VEH...]` | `plant/car_step_{dti,amk}.c/.h` (CasADi 3.8.2 codegen), `plant/<veh>.json` (layouts, params, dt 2e-4, how to wire the pack), `vectors/plant_*.csv` (3 s scripted drive), `tracks/{ac18,michigan2026}.json` | bit for bit with `drive()`'s plant |
| `kmslap export-plan [TRACK] -d VEH --grip --margin --step --lateral --soc` (uncommitted) | `plans/<track>_<veh>.csv` (per 0.5 m: s, x, y, heading, curvature, v, a_target, steer_ff, beta_ff, yaw_ff) and `.json` (plan settings, follower gains, LQR tables, the control law) | `PathFollower.for_plan` |

export-plan details:
- Hub cars plan and drive with regen, as `kmslap laptime` does: the brake pedal's first
  0.9 of travel is regen only. `--soc` defaults to 1.0.
- `--lateral` defaults per track (`BEST_LATERAL`): LQR for ac18, PID for michigan2026.
  The LQR slides at Michigan's speeds.
- Car fields now carry provenance: `params._p(default, unit, source, note)`,
  `provenance()`, `SOURCES`.

ksu_daq's status, as they reported it:
- Plant, BMS sim, VCU SIL and Foxglove 3D are running (8032ca4).
- The follower is ported and matches our driven laps (db20c29): ac18 LQR 59.10 s
  against our 59.11; Michigan PID 59.85 against 59.85. Measured as kmslap does: a
  standing start, lap = lap_times[1] - lap_times[0].

## Promised to ksu_daq (the ksu-daq session)

1. Tell them when export-plan is committed, so they re-export with a clean
   `generated_by` (theirs says `e2296c2-dirty`).
2. **The ac18 4wd_dti plan:** not solved yet. It's blocked by the regen
   non-convergence below. Michigan 4wd_dti (54.81 s) and rwd (58.97 s) plans are
   exported.
3. Hub cars, when the user asks. They need:
   - the plant's DTI/AMK CAN feedback (their side);
   - a torque allocator: `vcu/torque_control.TorqueController` load mode first, then qp;
   - the hub pedal and regen law (already in the plan JSON's `follower.law`).
4. Cell spread for the BMS sim: given in a message, not exported. Temperature rise
   spread measured on the KS6e pack (sd ~10% of the rise). Capacity and R spread are
   from memory and unverified.

## The open problem: 4wd plans with regen don't converge at grip >= 0.9

Diagnostics: `handoffs/python-data-analysis-regen-diag/`.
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

## Other open items

- **The power sweep** (`kmslap power-sweep`) was stopped. Its plans are cached locally,
  with the desktop's copied over. Before rerunning:
  - restructure for parallelism: each (drivetrain, grip) base as its own task;
  - silence the envelope builder's CasADi "Inf detected" warnings (a 1 GB log);
  - add the regen fallback above.
  The rwd plans are all done. 4wd works at grip 0.80/0.85; 0.90/0.95 fails (regen).
- Michigan rwd 100 kW at grip 0.80: Ipopt flagged it infeasible after 937 iterations
  (113 s lap). Uninvestigated.
- LQR at Michigan slides (open; see HANDOFF.md TODO 2).
- `HANDOFF.md`'s TODO list still applies: ac18 defaults, the Michigan rwd regression,
  the autonomous sandbox idea, etc.
- **Plan cache:** keyed by the sources of `mintime_dt.py`, `mintime.py` and
  `envelope.py`. Editing them re-solves everything (5-15 min per plan). Moving the repo
  doesn't change the key (it hashes file contents), but `build/` isn't in git: copy
  `build/mintime/` along with the repo to keep the cache.
