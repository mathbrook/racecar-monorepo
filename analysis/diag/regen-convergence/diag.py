"""One sweep solve again, with Ipopt's iteration log (stdout): python -I diag.py CASE"""
import dataclasses, pathlib, pickle, sys, time
from kmslap.car.drivetrain import variant
from kmslap.events import track as T
from kmslap.events.laptime import cache_path
from kmslap.models import mintime_dt

HERE = pathlib.Path(__file__).parent
# name: (drivetrain, grip, kW, warm (grip, kW) or None, the sweep's outcome)
CASES = {
    "F1_4wd_g90_80": ("4wd_dti", 0.90, 80, (0.85, 80), "fail 3000"),
    "F2_4wd_g95_80": ("4wd_dti", 0.95, 80, (0.85, 80), "fail 3000"),
    "F3_4wd_g90_90": ("4wd_dti", 0.90, 90, (0.90, 80), "fail 3000"),
    "F4_rwd_g80_100": ("rwd_emrax", 0.80, 100, (0.80, 90), "infeasible 937"),
    "S1_4wd_g85_140": ("4wd_dti", 0.85, 140, (0.85, 120), "ok 1665"),
    "S2_4wd_g85_80": ("4wd_dti", 0.85, 80, None, "ok 733"),
    "S3_rwd_g85_120": ("rwd_emrax", 0.85, 120, (0.85, 110), "ok 745"),
    "S4_4wd_g85_90": ("4wd_dti", 0.85, 90, (0.85, 80), "ok 474"),
    # F1 with regen off (the hubs only drive, no brake/drive complementarity): from F1's
    # start (the regen plan at 0.85), and from the quasi-steady line
    "N1_4wd_g90_80_noregen_warm": ("4wd_dti", 0.90, 80, (0.85, 80), "F1 failed 3000"),
    "N2_4wd_g90_80_noregen_cold": ("4wd_dti", 0.90, 80, None, "F1 failed 3000"),
    # F1 with regen on, the hub motors' drive/generate efficiency switch widened from
    # eps 0.1 N m (of 31.6 N m peak) to 0.5 / 1.0 (the EMRAX's eps 1.0 is left alone)
    "E1_4wd_g90_80_eps05": ("4wd_dti", 0.90, 80, (0.85, 80), "F1 failed 3000"),
    "E2_4wd_g90_80_eps10": ("4wd_dti", 0.90, 80, (0.85, 80), "F1 failed 3000"),
    # regen on, started from the same case solved without regen first (that from the
    # sweep's start); F1, F2, F3
    "R1_4wd_g90_80_chain": ("4wd_dti", 0.90, 80, (0.85, 80), "F1 failed 3000"),
    "R2_4wd_g95_80_chain": ("4wd_dti", 0.95, 80, (0.85, 80), "F2 failed 3000"),
    "R3_4wd_g90_90_chain": ("4wd_dti", 0.90, 90, (0.90, 80), "F3 failed 3000"),
}
track = T.TRACK_NAMES["michigan2026"]()

def setup(d, g, kw):
    base = variant(d); car = dataclasses.replace(base, power_limit=kw * 1e3)
    regen = bool(base.hub_front or base.hub_rear)
    return car, regen, cache_path(track, g, 0.15, 2.0, car, regen, 1.0).name

if sys.argv[1] == "--collect":          # on the laptop: copy the warm plans here
    for d, g, kw, w, _ in CASES.values():
        if w:
            name = setup(d, *w)[2]
            (HERE / "warm" / name).write_bytes((pathlib.Path("build/mintime") / name).read_bytes())
    sys.exit()
d, g, kw, w, was = CASES[sys.argv[1]]
car, regen, _ = setup(d, g, kw)
if "noregen" in sys.argv[1]:
    regen = False
if "_eps" in sys.argv[1]:
    wide = float(sys.argv[1].rsplit("_eps", 1)[1]) / 10
    narrow = mintime_dt._by_sign
    mintime_dt._by_sign = lambda t, pos, neg, eps: narrow(t, pos, neg, wide if eps == 0.1 else eps)
    print(f"hub efficiency switch: eps 0.1 -> {wide} N m", flush=True)
warm = pickle.loads((HERE / "warm" / setup(d, *w)[2]).read_bytes()) if w else None
print(f"== {sys.argv[1]}: {d} grip {g} {kw} kW warm {w} regen {regen} (sweep: {was})", flush=True)
t0 = time.time()
if "_chain" in sys.argv[1]:
    first = mintime_dt.solve(track, car=car, grip=g, margin=0.15, step=2.0, verbose=False, regen=False, soc=1.0,
                             warm=warm, max_iter=3000)
    print(f"== no-regen first: {first.stats} lap {first.lap_time:.3f} wall {time.time() - t0:.0f} s", flush=True)
    warm = first
r = mintime_dt.solve(track, car=car, grip=g, margin=0.15, step=2.0, verbose=True, regen=regen, soc=1.0,
                     warm=warm, max_iter=3000)
print(f"== result {r.stats} lap {r.lap_time:.3f} wall {time.time() - t0:.0f} s", flush=True)
if "_chain" in sys.argv[1]:
    (HERE / f"{sys.argv[1]}.pkl").write_bytes(pickle.dumps(r))
