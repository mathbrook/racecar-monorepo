#!/usr/bin/env python3
"""Gazebo's OS1 asked for scans by hand, through the pose pipe, without the sim: a check that the
world renders and a way to look at what it sees.

    probe_os1.py KSU_GZ_OS1 TRACK.json [--pose X,Y,YAW ...] [--out DIR]

KSU_GZ_OS1 is `nix build ./sim/gazebo#os1`. Each pose (track frame, m and rad; default: the
track's first centreline point, facing along it) gets one scan, saved as DIR/scan_N.bin (20 bytes a
point: x y z intensity float32, ring uint16, padding; the sensor's frame) and summarised: the
points, the wall time it took. Only the standard library.
"""
import argparse
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def read_line(f):
    line = f.readline()
    if not line:
        raise SystemExit("Gazebo closed the pipe (its log is above)")
    return line.decode().strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("gz_os1")
    ap.add_argument("track")
    ap.add_argument("--pose", action="append", default=[])
    ap.add_argument("--out", default=None)
    ap.add_argument("--crop", type=float, default=0, help="save only the points within this range, m (a test's fixture)")
    ap.add_argument("--ground-every", type=int, default=1,
                    help="save only every Nth return from below 0.2 m under the sensor (the ground; a fixture)")
    args = ap.parse_args()
    track = json.loads(Path(args.track).read_text())
    poses = [tuple(float(v) for v in p.split(",")) for p in args.pose]
    if not poses:
        c = track["centerline"]
        poses = [(c["x"][0], c["y"][0], c["heading"][0])]
    out = Path(args.out or tempfile.mkdtemp(prefix="probe-os1-"))
    out.mkdir(parents=True, exist_ok=True)

    to_r, to_w = os.pipe()
    from_r, from_w = os.pipe()

    # The plugin finds its pipes by these (default 3 and 4)
    env = dict(os.environ, KSU_GZ_POSE_FD=str(to_r), KSU_GZ_CLOUD_FD=str(from_w))
    gz = subprocess.Popen([f"{args.gz_os1}/bin/ksu-gz-os1", args.track, "--out", str(out / "world")],
                          pass_fds=(to_r, from_w), env=env)
    os.close(to_r)
    os.close(from_w)
    poses_out = os.fdopen(to_w, "w")
    clouds = os.fdopen(from_r, "rb")
    t0 = time.monotonic()
    if read_line(clouds) != "ready":
        raise SystemExit("no ready")
    print(f"ready after {time.monotonic() - t0:.1f} s")
    for n, (x, y, yaw) in enumerate(poses):
        t = time.monotonic()
        poses_out.write(f"{n} {x} {y} 0 0 0 {yaw}\n")
        poses_out.flush()
        seq, count = (int(v) for v in read_line(clouds).split())
        data = clouds.read(20 * count)
        dt = time.monotonic() - t
        pts = [struct.unpack_from("<ffffHH", data, 20 * i) for i in range(count)]
        if args.crop > 0 or args.ground_every > 1:
            crop = args.crop or 1e9
            keep = [i for i, p in enumerate(pts) if math.hypot(p[0], p[1]) <= crop]
            keep = [i for k, i in enumerate(keep) if pts[i][2] > -0.2 or k % args.ground_every == 0]
            data = b"".join(data[20 * i:20 * i + 20] for i in keep)
        (out / f"scan_{n}.bin").write_bytes(data)
        print(f"scan {n} from ({x:.3f}, {y:.3f}) heading {yaw:.4f} rad: {len(data) // 20} points saved")
        near = [p for p in pts if p[2] > -0.2 and math.hypot(p[0], p[1]) < 30]
        inten = sorted(p[3] for p in near)
        print(f"scan {seq}: {count} points in {dt * 1000:.0f} ms; above the ground within 30 m: {len(near)}, "
              f"intensity {inten[0] if inten else 0:.0f}..{inten[-1] if inten else 0:.0f}; "
              f"rings {min(p[4] for p in pts)}..{max(p[4] for p in pts)}" if pts else f"scan {seq}: empty")
    poses_out.close()
    gz.wait(timeout=20)
    print(f"in {out}")


if __name__ == "__main__":
    sys.exit(main())
