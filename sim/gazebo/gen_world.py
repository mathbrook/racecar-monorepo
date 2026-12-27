#!/usr/bin/env python3
"""A Gazebo world from a track (sim/AUTONOMY.md step 4): every cone of the track's file as the
rules' cone (DD.1.1), with its colours and stripes, on a ground plane, and the car as a model with
no physics that carries the OS1 as a gpu_lidar.

    gen_world.py TRACK.json --sensor sensors/os1.toml --out DIR [--plugin NAME]

Writes DIR/world.sdf and DIR/meshes/*.obj. The world has no physics system: the plant is the
car's physics, and the pose pipe plugin (plugin/pose_pipe.cc, named by --plugin) puts the car
where the plant says before each scan. Each band of a cone (its body, its stripes) is a mesh of
its own, so each has its own laser_retro, which the gpu_lidar reports as the points' intensity.

Only the standard library: CI runs its tests (test_gen_world.py) without Gazebo.
"""
import argparse
import json
import math
import tomllib
from pathlib import Path

# DD.1.1: small cones 228 x 228 mm at the base and 325 mm high; large 285 x 285 and 505 mm.
# Each: a square base plate, then a frustum in bands (z from, z to, part), the stripes where the
# FSG/FSAE cones have them. The frustum's radius runs from r_bottom at the plate to r_top at the tip
CONES = {
    "small": {
        "base": 0.228, "plate": 0.02, "height": 0.325, "r_bottom": 0.09, "r_top": 0.02,
        "bands": [(0.02, 0.12, "body"), (0.12, 0.20, "stripe"), (0.20, 0.325, "body")],
    },
    "large": {
        "base": 0.285, "plate": 0.025, "height": 0.505, "r_bottom": 0.12, "r_top": 0.025,
        "bands": [(0.025, 0.18, "body"), (0.18, 0.26, "stripe"), (0.26, 0.34, "body"), (0.34, 0.42, "stripe"),
                  (0.42, 0.505, "body")],
    },
}

# Each cone colour: its size, its body's material and its stripes' (DD.1.1: blue with a white
# stripe, yellow with a black one, small orange with a white one, large orange with two white)
KINDS = {
    "blue": ("small", "blue", "white"),
    "yellow": ("small", "yellow", "black"),
    "orange": ("small", "orange", "white"),
    "orange_large": ("large", "orange", "white"),
}

RGB = {
    "blue": (0.05, 0.2, 0.9),
    "yellow": (1.0, 0.85, 0.0),
    "orange": (1.0, 0.4, 0.0),
    "white": (0.95, 0.95, 0.95),
    "black": (0.05, 0.05, 0.05),
    "ground": (0.3, 0.3, 0.3),
}

SEGMENTS = 24  # around a band


def colour_of(cone):
    """A track cone's colour, as the plant has it (cone_sensor.cpp colour_of): its DV colour, else
    orange in the start chute, yellow on the right and blue on the left."""
    c = cone.get("color")
    if c in KINDS:
        return c
    if cone.get("role") == "start chute":
        return "orange"
    return "yellow" if cone.get("side") == "right" else "blue"


def radius(size, z):
    s = CONES[size]
    f = (z - s["plate"]) / (s["height"] - s["plate"])
    return s["r_bottom"] + (s["r_top"] - s["r_bottom"]) * f


def band_obj(size, z0, z1, cap):
    """An OBJ of one band of a cone: the frustum's side from z0 to z1 (and its tip closed if cap),
    with normals, centred on the cone's axis, z up from the ground."""
    r0, r1 = radius(size, z0), radius(size, z1)
    # The side's normal leans up by the frustum's slope
    slope = math.atan2(r0 - r1, z1 - z0)
    lines = [f"# {size} cone band {z0:.3f}-{z1:.3f} m, gen_world.py"]
    for i in range(SEGMENTS):
        a = 2 * math.pi * i / SEGMENTS
        ca, sa = math.cos(a), math.sin(a)
        lines.append(f"v {r0 * ca:.5f} {r0 * sa:.5f} {z0:.5f}")
        lines.append(f"v {r1 * ca:.5f} {r1 * sa:.5f} {z1:.5f}")
        lines.append(f"vn {math.cos(slope) * ca:.5f} {math.cos(slope) * sa:.5f} {math.sin(slope):.5f}")
    for i in range(SEGMENTS):
        j = (i + 1) % SEGMENTS
        b0, t0, b1, t1 = 2 * i + 1, 2 * i + 2, 2 * j + 1, 2 * j + 2
        n0, n1 = i + 1, j + 1
        lines.append(f"f {b0}//{n0} {b1}//{n1} {t1}//{n1}")
        lines.append(f"f {b0}//{n0} {t1}//{n1} {t0}//{n0}")
    if cap:
        lines.append(f"v 0 0 {z1:.5f}")
        lines.append("vn 0 0 1")
        c, nc = 2 * SEGMENTS + 1, SEGMENTS + 1
        for i in range(SEGMENTS):
            j = (i + 1) % SEGMENTS
            lines.append(f"f {2 * i + 2}//{nc} {2 * j + 2}//{nc} {c}//{nc}")
    return "\n".join(lines) + "\n"


def material(part, retro):
    r, g, b = RGB[part]
    return (f"<material><ambient>{r} {g} {b} 1</ambient><diffuse>{r} {g} {b} 1</diffuse></material>"
            f"<laser_retro>{retro[part]}</laser_retro>")


def cone_model(name, x, y, kind, retro, meshes):
    size, body, stripe = KINDS[kind]
    s = CONES[size]
    plate = s["plate"]
    visuals = [
        f'<visual name="plate"><pose>0 0 {plate / 2:.4f} 0 0 0</pose><geometry><box><size>{s["base"]} {s["base"]} '
        f'{plate}</size></box></geometry>{material(body, retro)}</visual>'
    ]
    for i, (z0, z1, part) in enumerate(s["bands"]):
        p = body if part == "body" else stripe
        visuals.append(
            f'<visual name="band{i}"><geometry><mesh><uri>file://{meshes}/{size}_band{i}.obj</uri></mesh></geometry>'
            f"{material(p, retro)}</visual>"
        )
    return (f'<model name="{name}"><static>true</static><pose>{x:.4f} {y:.4f} 0 0 0 0</pose><link name="l">'
            + "".join(visuals) + "</link></model>")


def lidar_sensor(c):
    half = math.radians(c["vertical_fov_deg"]) / 2
    noise = ""
    if c.get("range_sigma_m", 0) > 0:
        noise = f'<noise><type>gaussian</type><mean>0</mean><stddev>{c["range_sigma_m"]}</stddev></noise>'
    # Its update rate is high on purpose: the world steps one scan period at a time
    # (max_step_size), so it renders at every step, which is when the pose pipe asks
    return (
        f'<sensor name="os1" type="gpu_lidar"><pose>{c["mount_x"]} {c["mount_y"]} {c["mount_z"]} 0 '
        f'{math.radians(c.get("mount_pitch_deg", 0)):.6f} 0</pose>'
        f"<always_on>1</always_on><update_rate>1000</update_rate><topic>os1</topic>"
        f"<lidar><scan><horizontal><samples>{c['columns']}</samples><resolution>1</resolution>"
        f"<min_angle>{-math.pi:.6f}</min_angle><max_angle>{math.pi * (1 - 2 / c['columns']):.6f}</max_angle></horizontal>"
        f"<vertical><samples>{c['channels']}</samples><resolution>1</resolution>"
        f"<min_angle>{-half:.6f}</min_angle><max_angle>{half:.6f}</max_angle></vertical></scan>"
        f"<range><min>{c['range_min_m']}</min><max>{c['range_max_m']}</max><resolution>0.001</resolution></range>"
        f"{noise}</lidar></sensor>"
    )


def world(track, sensor, plugin, meshes):
    retro = sensor["retro"]
    period = 1.0 / sensor["rate_hz"]
    cones = [cone_model(f"cone{i}_{colour_of(c)}", c["x"], c["y"], colour_of(c), retro, meshes)
             for i, c in enumerate(track["cones"])]
    xs = [c["x"] for c in track["cones"]] or [0]
    ys = [c["y"] for c in track["cones"]] or [0]
    cx, cy = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
    side = max(max(xs) - min(xs), max(ys) - min(ys)) + 400  # past the LiDAR's range at every edge
    plugin_xml = ""
    if plugin:
        plugin_xml = (f'<plugin filename="{plugin}" name="ksu::PosePipe"><model>car</model>'
                      f"<topic>os1/points</topic></plugin>")
    return f"""<?xml version="1.0"?>
<sdf version="1.11">
<!-- {track.get("name", "track")}: {len(cones)} cones, generated by sim/gazebo/gen_world.py. No physics: the
     plant is the car's, and the pose pipe sets the car's pose before each {period:.3f} s step. -->
  <world name="track">
    <physics name="scan" type="ignored"><max_step_size>{period}</max_step_size><real_time_factor>0</real_time_factor></physics>
    <plugin filename="gz-sim-sensors-system" name="gz::sim::systems::Sensors"><render_engine>ogre2</render_engine></plugin>
    <plugin filename="gz-sim-scene-broadcaster-system" name="gz::sim::systems::SceneBroadcaster"/>
    {plugin_xml}
    <scene><ambient>0.6 0.6 0.6 1</ambient><background>0.7 0.8 0.9 1</background><grid>false</grid></scene>
    <light type="directional" name="sun"><cast_shadows>false</cast_shadows><pose>0 0 10 0 0 0</pose>
      <diffuse>1 1 1 1</diffuse><direction>-0.5 0.1 -0.9</direction></light>
    <model name="ground"><static>true</static><pose>{cx:.1f} {cy:.1f} 0 0 0 0</pose><link name="l">
      <visual name="v"><geometry><plane><normal>0 0 1</normal><size>{side:.0f} {side:.0f}</size></plane></geometry>
        {material("ground", retro)}</visual></link></model>
    {chr(10).join("    " + c for c in cones).strip()}
    <model name="car"><pose>0 0 0 0 0 0</pose><link name="base_link">{lidar_sensor(sensor)}</link></model>
  </world>
</sdf>
"""


def write(track_path, sensor_path, out, plugin="ksu-gz-pose-pipe"):
    track = json.loads(Path(track_path).read_text())
    sensor = tomllib.loads(Path(sensor_path).read_text())
    out = Path(out)
    (out / "meshes").mkdir(parents=True, exist_ok=True)
    for size, s in CONES.items():
        for i, (z0, z1, _) in enumerate(s["bands"]):
            (out / "meshes" / f"{size}_band{i}.obj").write_text(band_obj(size, z0, z1, i == len(s["bands"]) - 1))
    (out / "world.sdf").write_text(world(track, sensor, plugin, (out / "meshes").resolve()))
    return out / "world.sdf"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("track", help="a track's file (software/daq/tracks/NAME.json)")
    ap.add_argument("--sensor", required=True, help="the LiDAR's numbers (sensors/os1.toml)")
    ap.add_argument("--out", required=True, help="the directory to write world.sdf and meshes/ in")
    ap.add_argument("--plugin", default="ksu-gz-pose-pipe",
                    help="the pose pipe plugin's library; empty: none (a world to look at)")
    args = ap.parse_args()
    print(write(args.track, args.sensor, args.out, args.plugin))


if __name__ == "__main__":
    main()
