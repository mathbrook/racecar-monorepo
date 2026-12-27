# Gazebo

Gazebo (gz Harmonic, gz sim 8) for the sim's rendered sensors: the ZED 2i and the OS1
(sim/AUTONOMY.md, step 4). From `nix-ros-overlay`, which packages it as ROS jazzy's vendor
packages; no ROS.

    nix run ./sim/gazebo#spike              # a world of cones, rendered headless (EGL):
                                            # camera frames and a LiDAR scan, PASS or not
    nix run ./sim/gazebo#spike -- --gui     # the same world in Gazebo's GUI
    nix run ./sim/gazebo#gz -- sim ...      # gz itself, with everything below set
    nix build ./sim/gazebo#os1              # the OS1 on a track's world (big-sim --sensors rendered-lidar)

The first build can take half an hour: ros.cachix.org doesn't always have the overlay's
build. The overlay is pinned in `flake.lock`; moving it rebuilds. Not in CI, nor the root
flake's checks: nothing rendered runs in CI. Only the world generator is checked there,
without Gazebo (`test_gen_world.py`, `.#checks.x86_64-linux.gazebo-world`).

## The OS1 in the loop (`#os1`)

`big-sim --fast --mission autocross --map --sensors rendered-lidar` (sim/README.md) drives the
stack on the cones its LiDAR detector finds in the scans Gazebo renders, instead of the plant's
synthetic cone list (sim/AUTONOMY.md, step 4):

- `gen_world.py TRACK.json --sensor sensors/os1.toml --out DIR`: the track's world. Each cone as
  the rules have it (DD.1.1: 228 mm wide and 325 mm high, large 285 and 505 mm), its body and
  stripes separate meshes, each with its colour and its `laser_retro`, which the gpu_lidar
  reports as each point's intensity: blue with a white stripe, yellow with a black one, large
  orange with two white. A ground plane, no physics, and the car: a model carrying the OS1 where
  analysis/kmslap/chassis puts it, on the nose (1.455 m ahead of the CG, 0.236 m up).
- `sensors/os1.toml`: the OS1-128's numbers (128 beams over 45 degrees, 1024 columns, 10 Hz,
  0.5-90 m, 1 cm range noise) and the intensities. One file: an OS1-64 is `channels = 64`.
- `plugin/pose_pipe.cc` (`ksu::PosePipe`, a Gazebo system): reads a pose a line on fd 3, puts
  the car there, steps the world one scan period, and writes the scan back on fd 4. While no
  pose is asked for, the world waits, so Gazebo steps only when the sim's clock does.
- `os1.nix`: `ksu-gz-os1 TRACK.json` makes the world and runs `gz sim -s --headless-rendering`
  on it with the plugin. `ksu_autonomy_gz_lidar` (software/autonomy) runs it, as its Zenoh side.
- `probe_os1.py KSU_GZ_OS1 TRACK.json --pose X,Y,YAW ...`: scans asked for by hand, without the
  sim. It made the detector's test scans (`--crop 25 --ground-every 10`).

On the laptop (AMD Radeon 760M, Mesa's radeonsi through EGL, headless) a 128 x 1024 scan renders
in about 30 ms once the world has loaded (3-8 s; the first scan 0.6-2.5 s).

## What `gz` sets

- **Its own mesa.** Gazebo uses the mesa of its own nixpkgs, not the system's. A NixOS
  system's GL driver (`/run/opengl-driver`) is built against the system's glibc, which is
  newer than Gazebo's, so it won't load: Qt finds no GLX config and EGL fails, and the
  server crashes making its render window. Outside NixOS (WSL, Ubuntu) Nix programs find
  no GL driver at all. This is what nixGL does. It means software or Mesa's own drivers:
  AMD and Intel GPUs work; NVIDIA's proprietary driver would need its own libraries.
- **GZ_CONFIG_PATH**, so `gz sim` and `gz topic` find their commands.
- **LD_LIBRARY_PATH** to the vendor libraries: gz-transport's `gz topic` helper has no
  RUNPATH to its own library. Not the caller's own: a desktop's (alsa, pipewire) is built
  against the system's newer glibc, and Gazebo then can't load its libraries.

## Gotchas

- A camera renders (and saves frames) only while something subscribes to its topic.
- A world's plugins are configured before its models exist: find a model in the first
  `PreUpdate`, not in `Configure`.
- A program giving Gazebo its pipes from Python: `pass_fds` closes whatever `preexec_fn` put on
  fds 3 and 4; name the fds instead (`KSU_GZ_POSE_FD`, `KSU_GZ_CLOUD_FD`).
- `pkill -f "gz sim"` matches any shell whose command line says "gz sim", yours included.
