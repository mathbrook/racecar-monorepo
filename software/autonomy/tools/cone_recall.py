#!/usr/bin/env python3
"""A cone sensor's detections against the track's cones, from one run's stack recording.

    cone_recall.py stack_TIME.mcap TRACK.json [--topic perception/os1/cones] [--bands 0,5,10,15,20,25]

Each detection message (ConeArray in base_link) is put against the true cones as seen from the
car's true pose at its stamp (sim/truth/pose, which big-sim --sensors rendered-lidar records: the
plant's truth for the renderer, never the stack's). By range from the sensor (--mount-x, the OS1's
1.455 m ahead of base_link), per band:

  recall     the true cones in the band that a detection is within --gate (0.4 m) of
  precision  the detections in the band within --gate of a true cone (each true cone once)
  error      the matched detections' distance from their cone: mean and RMS, m
  colour     of the matched detections with a colour, the share right; and the share unknown

Recall counts every cone in range, hidden behind another or not. Needs the `mcap` CLI:

    nix shell nixpkgs#python3 nixpkgs#mcap-cli -c python3 cone_recall.py stack.mcap dv_autocross_1.json
"""
import argparse
import bisect
import json
import math
import subprocess
from datetime import datetime, timezone


def messages(path, topic):
    out = subprocess.run(["mcap", "cat", path, "--topics", topic, "--json"], check=True, capture_output=True,
                         text=True).stdout
    for line in out.splitlines():
        yield json.loads(line)["data"]


def stamp_of_timestamp(ts):
    """A google.protobuf.Timestamp as mcap's JSON gives it (RFC 3339, or seconds and nanos), in ns."""
    if isinstance(ts, dict):
        return int(ts.get("seconds", 0)) * 1_000_000_000 + int(ts.get("nanos", 0))
    date, _, frac = ts.rstrip("Z").partition(".")
    whole = datetime.strptime(date, "%Y-%m-%dT%H:%M:%S").replace(tzinfo=timezone.utc)
    return int(whole.timestamp()) * 1_000_000_000 + int((frac + "000000000")[:9])


def colour_of(cone):
    c = cone.get("color")
    if c in ("blue", "yellow", "orange", "orange_large"):
        return c
    if cone.get("role") == "start chute":
        return "orange"
    return "yellow" if cone.get("side") == "right" else "blue"


PROTO_COLOUR = {"CONE_COLOR_BLUE": "blue", "CONE_COLOR_YELLOW": "yellow", "CONE_COLOR_ORANGE": "orange",
                "CONE_COLOR_ORANGE_LARGE": "orange_large", 1: "blue", 2: "yellow", 3: "orange", 4: "orange_large"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("stack")
    ap.add_argument("track")
    ap.add_argument("--topic", default="perception/os1/cones")
    ap.add_argument("--bands", default="0,5,10,15,20,25")
    ap.add_argument("--gate", type=float, default=0.4)
    ap.add_argument("--mount-x", type=float, default=1.455)
    args = ap.parse_args()
    bands = [float(b) for b in args.bands.split(",")]
    track = json.loads(open(args.track).read())
    cones = [(c["x"], c["y"], colour_of(c)) for c in track["cones"]]

    poses = {}
    for d in messages(args.stack, "sim/truth/pose"):
        q = d["pose"]["orientation"]
        yaw = math.atan2(2 * (q.get("w", 1) * q.get("z", 0)), 1 - 2 * q.get("z", 0) ** 2)
        poses[stamp_of_timestamp(d["timestamp"])] = (d["pose"]["position"].get("x", 0), d["pose"]["position"].get("y", 0), yaw)
    stamps = sorted(poses)
    if not stamps:
        raise SystemExit("no sim/truth/pose in the recording (big-sim --sensors rendered-lidar records it)")

    n = len(bands) - 1
    truth_n, found, det_n, matched, err, err2, coloured, right, unknown = ([0] * n for _ in range(9))
    scans = 0
    for d in messages(args.stack, args.topic):
        h = d["header"]
        stamp = int(h.get("stampNs", h.get("stamp_ns", 0)))
        i = bisect.bisect_left(stamps, stamp)
        if i == len(stamps) or stamps[i] != stamp:
            continue
        scans += 1
        cx, cy, yaw = poses[stamp]
        cs, sn = math.cos(yaw), math.sin(yaw)
        local = [(cs * (x - cx) + sn * (y - cy), -sn * (x - cx) + cs * (y - cy), c) for x, y, c in cones]

        def band(x, y):
            r = math.hypot(x - args.mount_x, y)
            for b in range(n):
                if bands[b] <= r < bands[b + 1]:
                    return b
            return None

        used = set()
        for det in d.get("cones", []):
            x, y = det.get("x", 0), det.get("y", 0)
            b = band(x, y)
            if b is None:
                continue
            det_n[b] += 1
            best, best_d = None, args.gate
            for k, (tx, ty, _) in enumerate(local):
                dd = math.hypot(x - tx, y - ty)
                if dd < best_d and k not in used:
                    best, best_d = k, dd
            if best is None:
                continue
            used.add(best)
            matched[b] += 1
            err[b] += best_d
            err2[b] += best_d * best_d
            colour = PROTO_COLOUR.get(det.get("color"))
            if colour is None:
                unknown[b] += 1
            else:
                coloured[b] += 1
                right[b] += colour == local[best][2]
        for k, (tx, ty, _) in enumerate(local):
            b = band(tx, ty)
            if b is not None:
                truth_n[b] += 1
                found[b] += k in used

    def pct(a, b):
        return f"{100 * a / b:5.1f}%" if b else "    -"

    print(f"{scans} scans on {args.topic}, {len(cones)} cones on the track")
    print("range m   cones  recall  dets  precision  error mean/rms m  coloured right  unknown")
    for b in range(n):
        m = matched[b]
        e = f"{err[b] / m:.3f} / {math.sqrt(err2[b] / m):.3f}" if m else "    -"
        print(f"{bands[b]:4.0f}-{bands[b + 1]:<4.0f} {truth_n[b]:6d}  {pct(found[b], truth_n[b])}  {det_n[b]:5d}  "
              f"{pct(m, det_n[b])}     {e:>15}  {pct(right[b], coloured[b]):>14}  {pct(unknown[b], m)}")


if __name__ == "__main__":
    main()
