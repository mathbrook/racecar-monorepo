#!/usr/bin/env python3
"""gen_world.py's worlds, checked without Gazebo (CI never renders): every track's cones in the
world at their places with the rules' sizes and stripes, the meshes whole, the OS1 as the sensor
file has it.

    python3 test_gen_world.py TRACKS_DIR
"""
import json
import math
import sys
import tempfile
import tomllib
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import gen_world  # noqa: E402

TRACKS = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else HERE.parent.parent / "software/daq/tracks"
SENSOR = HERE / "sensors/os1.toml"


def load_obj(path):
    v, f = [], []
    for line in path.read_text().splitlines():
        w = line.split()
        if not w:
            continue
        if w[0] == "v":
            v.append(tuple(float(x) for x in w[1:4]))
        elif w[0] == "f":
            f.append([int(x.split("/")[0]) for x in w[1:]])
    return v, f


class GenWorld(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.sensor = tomllib.loads(SENSOR.read_text())
        cls.worlds = {}
        for track in sorted(TRACKS.glob("*.json")):
            out = Path(cls.tmp.name) / track.stem
            cls.worlds[track.stem] = (json.loads(track.read_text()), ET.parse(gen_world.write(track, SENSOR, out)), out)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_every_cone_where_the_track_has_it(self):
        self.assertIn("dv_autocross_1", self.worlds)
        for name, (track, sdf, _) in self.worlds.items():
            with self.subTest(track=name):
                models = [m for m in sdf.getroot().find("world").findall("model") if m.get("name").startswith("cone")]
                self.assertEqual(len(models), len(track["cones"]))
                for m, c in zip(models, track["cones"]):
                    x, y, z = (float(v) for v in m.find("pose").text.split()[:3])
                    self.assertAlmostEqual(x, c["x"], places=3)
                    self.assertAlmostEqual(y, c["y"], places=3)
                    self.assertEqual(z, 0)
                    self.assertTrue(m.get("name").endswith("_" + gen_world.colour_of(c)))

    def test_the_cones_stripes(self):
        # DD.1.1: blue with a white stripe, yellow with a black one, large orange with two white
        _, sdf, _ = self.worlds["dv_autocross_1"]
        retro = self.sensor["retro"]
        seen = set()
        for m in sdf.getroot().find("world").findall("model"):
            name = m.get("name")
            if not name.startswith("cone"):
                continue
            kind = name.split("_", 1)[1]
            size, body, stripe = gen_world.KINDS[kind]
            bands = [float(v.find("laser_retro").text) for v in m.iter("visual") if v.get("name").startswith("band")]
            parts = [p for _, _, p in gen_world.CONES[size]["bands"]]
            self.assertEqual(len(bands), len(parts))
            for value, part in zip(bands, parts):
                self.assertEqual(value, retro[body if part == "body" else stripe])
            seen.add(kind)
        self.assertEqual(seen, {"blue", "yellow", "orange_large"})
        self.assertEqual(gen_world.CONES["small"]["height"], 0.325)
        self.assertEqual(gen_world.CONES["large"]["height"], 0.505)
        self.assertEqual(gen_world.CONES["small"]["base"], 0.228)
        self.assertEqual(gen_world.CONES["large"]["base"], 0.285)

    def test_the_meshes_are_whole(self):
        _, _, out = self.worlds["dv_autocross_1"]
        for size, s in gen_world.CONES.items():
            top = 0
            for i, (z0, z1, _) in enumerate(s["bands"]):
                with self.subTest(size=size, band=i):
                    v, f = load_obj(out / "meshes" / f"{size}_band{i}.obj")
                    self.assertTrue(f)
                    self.assertTrue(all(1 <= k <= len(v) for face in f for k in face))
                    zs = [p[2] for p in v]
                    self.assertAlmostEqual(min(zs), z0, places=4)
                    self.assertAlmostEqual(max(zs), z1, places=4)
                    radii = [math.hypot(p[0], p[1]) for p in v]
                    self.assertLessEqual(max(radii), s["r_bottom"] + 1e-6)
                    top = max(top, max(zs))
            self.assertAlmostEqual(top, s["height"], places=4)

    def test_the_os1_as_the_sensor_file_has_it(self):
        _, sdf, _ = self.worlds["dv_autocross_1"]
        car = [m for m in sdf.getroot().find("world").findall("model") if m.get("name") == "car"][0]
        lidar = car.find("link/sensor")
        self.assertEqual(lidar.get("type"), "gpu_lidar")
        pose = [float(v) for v in lidar.find("pose").text.split()]
        c = self.sensor
        self.assertEqual(pose[:3], [c["mount_x"], c["mount_y"], c["mount_z"]])
        scan = lidar.find("lidar/scan")
        self.assertEqual(int(scan.find("horizontal/samples").text), c["columns"])
        self.assertEqual(int(scan.find("vertical/samples").text), c["channels"])
        half = math.radians(c["vertical_fov_deg"]) / 2
        self.assertAlmostEqual(float(scan.find("vertical/min_angle").text), -half, places=5)
        self.assertAlmostEqual(float(scan.find("vertical/max_angle").text), half, places=5)
        self.assertEqual(float(lidar.find("lidar/range/max").text), c["range_max_m"])
        # The world steps a scan period at a time, with no physics
        self.assertAlmostEqual(float(sdf.getroot().find("world/physics/max_step_size").text), 1 / c["rate_hz"])
        plugins = [p.get("filename") for p in sdf.getroot().iter("plugin")]
        self.assertIn("ksu-gz-pose-pipe", plugins)
        self.assertNotIn("gz-sim-physics-system", plugins)


if __name__ == "__main__":
    unittest.main()
