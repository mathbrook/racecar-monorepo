#!/usr/bin/env python3
"""Score N generated autocross courses on the sim's clock (sim/README.md "The course sweep").

kmslap generates a course per seed (`kmslap export-dv --seed`, within DD.4.4.1), each is driven
by `big-sim --fast --private --mission autocross --map --check`, and the plant's score is
tabulated: seed, length, time, cones, stop distance, pass or fail and why. Same seeds, same table.

    nix run .#sweep -- --count 50 --seed-from 100 [--sensor-noise] [--jobs N]

Everything it makes (tracks, plans, logs, the table as CSV and JSON) goes in --out (default a new
directory under /tmp), never into the repo. Run from the repo (or give --repo): it needs
analysis/ for kmslap (through `nix develop`). Standard library only.
"""
import argparse
import csv
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SCORE = re.compile(r"\] (dv_autocross_\d+): Ready after (\S+)(?: s)?, time (\S+)(?: s)?(?: \(laps [^)]*\))?, "
                   r"(\d+) cones, stopped (\S+)(?: m)? past the finish, Finished (\S+)(?: s)? after")
FAIL = re.compile(r"\[plant\] .*?\[error\] FAIL: (.*)")


def num(s):
    try:
        return float(s)
    except ValueError:
        return None


def repo_root(given):
    if given:
        return Path(given).resolve()
    top = subprocess.run(["git", "rev-parse", "--show-toplevel"], capture_output=True, text=True)
    if top.returncode == 0 and (Path(top.stdout.strip()) / "analysis" / "kmslap").is_dir():
        return Path(top.stdout.strip())
    here = Path(__file__).resolve().parent.parent
    if (here / "analysis" / "kmslap").is_dir():
        return here
    sys.exit("sweep: run it from the racecar monorepo, or give --repo")


def generate(repo, seeds, gen):
    """kmslap export-dv for the seeds into gen; a seed with no course within the rules is
    reported and left out. Returns the seeds that have one."""
    def export(these):
        cmd = ["nix", "develop", str(repo / "analysis"), "-c", "kmslap", "export-dv", "--out", str(gen)]
        for s in these:
            cmd += ["--seed", str(s)]
        return subprocess.run(cmd, cwd=repo / "analysis", capture_output=True, text=True)

    r = export(seeds)
    if r.returncode != 0:
        print("kmslap export-dv failed for the lot; one seed at a time", file=sys.stderr)
        for s in seeds:
            if export([s]).returncode != 0:
                print(f"  seed {s}: no course", file=sys.stderr)
    return [s for s in seeds if (gen / "tracks" / f"dv_autocross_{s}.json").exists()]


def run_one(seed, gen, out, big_sim, noise, timeout):
    name = f"dv_autocross_{seed}"
    track = json.loads((gen / "tracks" / f"{name}.json").read_text())
    row = {"seed": seed, "length_m": round(track["s_finish"], 1), "time_s": None, "cones": None,
           "stop_m": None, "pass": False, "reason": ""}
    cmd = [big_sim, "--fast", "--private", "--mission", "autocross", "--map", "--check",
           "--track", name, "--courses", str(gen)] + (["--sensor-noise"] if noise else [])
    env = dict(os.environ, KSU_BIG_SIM_DIR=str(out / "runs" / name))
    log = out / "logs" / f"{name}.log"
    try:
        p = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=timeout)
        text, status = p.stdout + p.stderr, p.returncode
    except subprocess.TimeoutExpired as e:
        text = (e.stdout or b"").decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
        status = None
        row["reason"] = f"no result in {timeout:.0f} s of wall time"
    log.write_text(text)
    shutil.rmtree(out / "runs" / name, ignore_errors=True)      # the recordings: big, and re-made by a rerun
    m = SCORE.search(text)
    if m:
        row["time_s"], row["cones"], row["stop_m"] = num(m.group(3)), int(m.group(4)), num(m.group(5))
    fails = FAIL.findall(text)
    row["pass"] = status == 0 and not fails and m is not None
    if not row["pass"] and not row["reason"]:
        row["reason"] = "; ".join(fails) or f"exit {status}, no score (see {log.name})"
    return row


def table(rows):
    cols = [("seed", "seed"), ("length_m", "length m"), ("time_s", "time s"), ("cones", "cones"),
            ("stop_m", "stop m"), ("result", "result"), ("reason", "reason")]
    lines = []
    for r in rows:
        d = dict(r, result="pass" if r["pass"] else "FAIL")
        lines.append([("-" if d[k] is None else (f"{d[k]:.2f}" if isinstance(d[k], float) and k != "length_m"
                                               else str(d[k]))) for k, _ in cols])
    widths = [max(len(h), *(len(l[i]) for l in lines)) if lines else len(h) for i, (_, h) in enumerate(cols)]
    fmt = lambda cells: "  ".join(c.ljust(w) for c, w in zip(cells, widths)).rstrip()
    return "\n".join([fmt([h for _, h in cols])] + [fmt(l) for l in lines])


def summary(rows):
    n = len(rows)
    ok = [r for r in rows if r["pass"]]
    out = [f"{len(ok)} of {n} passed ({100 * len(ok) / n:.0f}%)" if n else "no courses"]
    times = [r["time_s"] for r in ok if r["time_s"] is not None]
    if times:
        out.append(f"time of the passes: min {min(times):.2f} s, median {statistics.median(times):.2f} s, "
                   f"max {max(times):.2f} s")
    stops = [r["stop_m"] for r in rows if r["stop_m"] is not None]
    if stops:
        out.append(f"stop past the finish: min {min(stops):.1f} m, max {max(stops):.1f} m")
    classes = {}
    for r in rows:
        if not r["pass"]:
            classes.setdefault(re.sub(r"[\d.]+", "N", r["reason"]), []).append(r["seed"])
    for why, seeds in classes.items():
        out.append(f"failed ({len(seeds)}): {why}: seeds {', '.join(map(str, seeds))}")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--count", type=int, default=10, help="how many courses (default 10)")
    ap.add_argument("--seed-from", type=int, default=1, help="the first seed (default 1); seeds are consecutive")
    ap.add_argument("--seed", type=int, action="append", help="a seed (repeatable), instead of --count/--seed-from")
    ap.add_argument("--sensor-noise", action="store_true", help="the VectorNav and wheel speeds with noise and bias")
    ap.add_argument("--jobs", type=int, default=1, help="runs at once (default 1); --private keeps them apart")
    ap.add_argument("--out", help="where everything goes (default a new /tmp/ksu-sweep-* directory)")
    ap.add_argument("--timeout", type=float, default=600, help="wall seconds a run gets (default 600)")
    ap.add_argument("--big-sim", default=os.environ.get("BIG_SIM", "big-sim"), help="the big-sim command ($BIG_SIM)")
    ap.add_argument("--repo", help="the monorepo (default: where this runs)")
    a = ap.parse_args()

    repo = repo_root(a.repo)
    out = Path(a.out) if a.out else Path(tempfile.mkdtemp(prefix="ksu-sweep-"))
    gen = out / "courses"
    for d in (gen, out / "logs", out / "runs"):
        d.mkdir(parents=True, exist_ok=True)
    seeds = a.seed or list(range(a.seed_from, a.seed_from + a.count))
    print(f"sweep: {len(seeds)} courses, seeds {seeds[0]}..{seeds[-1]}, "
          f"{'with' if a.sensor_noise else 'without'} sensor noise, output {out}", file=sys.stderr)

    made = generate(repo, seeds, gen)
    rows = [{"seed": s, "length_m": None, "time_s": None, "cones": None, "stop_m": None, "pass": False,
             "reason": "no course within the rules"} for s in seeds if s not in made]
    with ThreadPoolExecutor(max_workers=max(1, a.jobs)) as ex:
        futs = [ex.submit(run_one, s, gen, out, a.big_sim, a.sensor_noise, a.timeout) for s in made]
        for f in futs:
            r = f.result()
            rows.append(r)
            print(f"  seed {r['seed']}: {'pass' if r['pass'] else 'FAIL ' + r['reason']}", file=sys.stderr)
    rows.sort(key=lambda r: r["seed"])

    with open(out / "sweep.csv", "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=["seed", "length_m", "time_s", "cones", "stop_m", "pass", "reason"])
        w.writeheader()
        w.writerows(rows)
    (out / "sweep.json").write_text(json.dumps({"sensor_noise": a.sensor_noise, "rows": rows}, indent=1) + "\n")
    print()
    print(table(rows))
    print()
    print(summary(rows))
    print(f"\nCSV and JSON: {out}/sweep.csv, sweep.json; logs: {out}/logs; courses: {out}/courses")
    return 0 if all(r["pass"] for r in rows) else 1


if __name__ == "__main__":
    sys.exit(main())
