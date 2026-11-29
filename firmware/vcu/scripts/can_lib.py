# PlatformIO extra script: the car's CAN library (car.h, car.c), generated
# from this repo's DBC (protocols/can, `nix build .#can_lib`) for the env's
# custom_vehicle. It's a library like any in lib/: LDF finds it by car.h.
#
# VCU_CAN_LIB=path/to/can_lib (a `nix build ../../protocols/can#can_lib`
# output) skips the build, for builds without Nix or the rest of the repo.
import os
import shutil
import subprocess
from pathlib import Path

Import("env")

project = Path(env.subst("$PROJECT_DIR"))
vehicle = env.GetProjectOption("custom_vehicle")

libs = os.environ.get("VCU_CAN_LIB")
if not libs:
    libs = subprocess.run(
        ["nix", "build", "--no-link", "--print-out-paths", f"{project / '../../protocols/can'}#can_lib"],
        check=True, capture_output=True, text=True).stdout.strip()
src = Path(libs) / vehicle
if not (src / "car.h").exists():
    raise SystemExit(f"{src}: no car.h, is {vehicle} in protocols/can's spec/cars.toml?")
print(f"CAN library: {src}")

# A storage of its own per env, holding just this car's can_lib
storage = Path(env.subst("$PROJECT_WORKSPACE_DIR")) / "can_lib" / env.subst("$PIOENV")
link = storage / "can_lib"
storage.mkdir(parents=True, exist_ok=True)
if link.is_symlink() and link.readlink() != src:
    link.unlink()
if not link.is_symlink():
    link.symlink_to(src)
env.Append(LIBSOURCE_DIRS=[str(storage)])

# Before this, can_lib came from a release tarball into libdeps: one left
# there would be a second library with car.h
shutil.rmtree(Path(env.subst("$PROJECT_LIBDEPS_DIR")) / env.subst("$PIOENV") / "can_lib",
              ignore_errors=True)
