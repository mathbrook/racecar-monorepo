# Gazebo

Gazebo (gz Harmonic, gz sim 8) for the sim's rendered sensors: the ZED 2i and the OS1
(sim/AUTONOMY.md, step 4). From `nix-ros-overlay`, which packages it as ROS jazzy's vendor
packages; no ROS.

    nix run ./sim/gazebo#spike              # a world of cones, rendered headless (EGL):
                                            # camera frames and a LiDAR scan, PASS or not
    nix run ./sim/gazebo#spike -- --gui     # the same world in Gazebo's GUI
    nix run ./sim/gazebo#gz -- sim ...      # gz itself, with everything below set

The first build can take half an hour: ros.cachix.org doesn't always have the overlay's
build. The overlay is pinned in `flake.lock`; moving it rebuilds. Not in CI, nor the root
flake's checks: nothing rendered runs in CI.

## What `gz` sets

- **Its own mesa.** Gazebo uses the mesa of its own nixpkgs, not the system's. A NixOS
  system's GL driver (`/run/opengl-driver`) is built against the system's glibc, which is
  newer than Gazebo's, so it won't load: Qt finds no GLX config and EGL fails, and the
  server crashes making its render window. Outside NixOS (WSL, Ubuntu) Nix programs find
  no GL driver at all. This is what nixGL does. It means software or Mesa's own drivers:
  AMD and Intel GPUs work; NVIDIA's proprietary driver would need its own libraries.
- **GZ_CONFIG_PATH**, so `gz sim` and `gz topic` find their commands.
- **LD_LIBRARY_PATH** to the vendor libraries: gz-transport's `gz topic` helper has no
  RUNPATH to its own library.

## Gotchas

- A camera renders (and saves frames) only while something subscribes to its topic.
- `pkill -f "gz sim"` matches any shell whose command line says "gz sim", yours included.
