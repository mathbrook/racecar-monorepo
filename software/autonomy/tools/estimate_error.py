#!/usr/bin/env python3
"""The stack's state estimate against the plant's truth, from one run's two recordings.

    estimate_error.py plant_TIME.mcap stack_TIME.mcap [--from SEC]

The plant's recording has its state (the truth) on /plant/state; the stack's has its estimate
on state/estimate. Each estimate is compared with the truth interpolated to its stamp (both
clocks are the machine's). Prints the error's RMS and maximum, while the car's moving. Needs
the `mcap` CLI to read the files:

    nix shell nixpkgs#python3 nixpkgs#mcap-cli -c python3 estimate_error.py plant.mcap stack.mcap
"""
import argparse
import bisect
import json
import math
import subprocess
import sys


def messages(path, topic):
    """The topic's messages as (log time s, decoded message): `mcap cat --json` decodes both
    the plant's JSON and the stack's protobuf (from the schema in the file)."""
    out = subprocess.run(
        ["mcap", "cat", path, "--topics", topic, "--json"], check=True, capture_output=True, text=True
    ).stdout
    for line in out.splitlines():
        row = json.loads(line)
        yield row["log_time"], row["data"]  # seconds


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("plant")
    ap.add_argument("stack")
    ap.add_argument("--from", dest="start", type=float, default=0, help="skip the first SEC of estimates")
    args = ap.parse_args()

    truth = list(messages(args.plant, "/plant/state"))
    estimates = [(int(d["header"]["stampNs"] if "stampNs" in d["header"] else d["header"]["stamp_ns"]) * 1e-9, d)
                 for _, d in messages(args.stack, "state/estimate")]
    if not truth or not estimates:
        sys.exit(f"nothing to compare: {len(truth)} truth rows, {len(estimates)} estimates")
    times = [t for t, _ in truth]
    first = estimates[0][0]

    def lerp(a, b, f):
        return a + (b - a) * f

    def field(d, snake):
        camel = "".join(w.capitalize() if i else w for i, w in enumerate(snake.split("_")))
        return d.get(snake, d.get(camel, 0.0))

    err = {k: [] for k in ("position", "yaw", "vx", "vy", "yaw_rate")}
    for stamp, e in estimates:
        if stamp - first < args.start:
            continue
        i = bisect.bisect_left(times, stamp)
        if i == 0 or i >= len(times):
            continue
        (t0, a), (t1, b) = truth[i - 1], truth[i]
        f = (stamp - t0) / (t1 - t0) if t1 > t0 else 0
        # Only once the car moves: at the start line it sits still
        if abs(a["vx"]) < 0.5 and abs(b["vx"]) < 0.5:
            continue
        x, y = lerp(a["X"], b["X"], f), lerp(a["Y"], b["Y"], f)
        psi = a["psi"] + f * math.remainder(b["psi"] - a["psi"], 2 * math.pi)
        err["position"].append(math.hypot(field(e, "x") - x, field(e, "y") - y))
        err["yaw"].append(math.degrees(math.remainder(field(e, "yaw") - psi, 2 * math.pi)))
        err["vx"].append(field(e, "vx") - lerp(a["vx"], b["vx"], f))
        err["vy"].append(field(e, "vy") - lerp(a["vy"], b["vy"], f))
        err["yaw_rate"].append(field(e, "yaw_rate") - lerp(a["r"], b["r"], f))
    n = len(err["position"])
    if n == 0:
        sys.exit("the car never moved in what was recorded")
    units = {"position": "m", "yaw": "deg", "vx": "m/s", "vy": "m/s", "yaw_rate": "rad/s"}
    print(f"{n} estimates against the truth while moving")
    for k, v in err.items():
        rms = math.sqrt(sum(x * x for x in v) / n)
        print(f"  {k:9s} rms {rms:8.4f} {units[k]:5s} max {max(abs(x) for x in v):8.4f}")


if __name__ == "__main__":
    main()
