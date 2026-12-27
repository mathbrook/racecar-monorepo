# PlatformIO extra script: the car's CAN codec, generated from this repo's CAN
# spec (protocols/can, `nix build .#codec`) for the env's custom_vehicle:
# ksu_can.hpp (every message of the car's DBC, typed) and ksu_can_core.hpp,
# a header-only library like any in lib/. KSU_CAN_VECTORS is the path of the
# car's test vectors.
#
# VCU_CAN_CODEC=path (a `nix build ../../protocols/can#codec` output) skips
# the build, for builds without Nix or the rest of the repo.
import os
import shutil
import subprocess
from pathlib import Path

Import("env")

project = Path(env.subst("$PROJECT_DIR"))
vehicle = env.GetProjectOption("custom_vehicle")

codec = os.environ.get("VCU_CAN_CODEC")
if not codec:
    codec = subprocess.run(
        ["nix", "build", "--no-link", "--print-out-paths", f"{project / '../../protocols/can'}#codec"],
        check=True, capture_output=True, text=True).stdout.strip()
codec = Path(codec)
if not (codec / vehicle / "ksu_can.hpp").exists():
    raise SystemExit(f"{codec}: no codec for {vehicle}, is it in protocols/can's spec/cars.toml?")
print(f"CAN codec: {codec / vehicle}")


def link(path, target):
    if path.is_symlink() and path.readlink() != target:
        path.unlink()
    if not path.is_symlink():
        path.symlink_to(target)


# A storage of its own per env, holding just this car's codec
storage = Path(env.subst("$PROJECT_WORKSPACE_DIR")) / "can_lib" / env.subst("$PIOENV")
ksu_can = storage / "ksu_can"
ksu_can.mkdir(parents=True, exist_ok=True)
link(ksu_can / "ksu_can.hpp", codec / vehicle / "ksu_can.hpp")
link(ksu_can / "ksu_can_core.hpp", codec / "include" / "ksu_can_core.hpp")
link(ksu_can / "ksu_link.hpp", codec / "include" / "ksu_link.hpp")  # the on-board links (#582)
link(ksu_can / "car.dbc", codec / vehicle / "car.dbc")  # for the Python tools (ksu_can.load)
link(ksu_can / "runtime.json", codec / vehicle / "runtime.json")
env.Append(LIBSOURCE_DIRS=[str(storage)])
# Headers only: on every file's include path, so a library that reaches it
# through a header in include/ (not its own #include) still finds it
env.Append(CPPPATH=[str(ksu_can)])
env.Append(CPPDEFINES=[("KSU_CAN_VECTORS", env.StringifyMacro(str(codec / vehicle / "vectors.txt")))])

# dbcc's can_lib (car.h, car.c), which the codec replaced: from this script
# before it, or from a release tarball in libdeps before that
old = storage / "can_lib"
if old.is_symlink():
    old.unlink()
shutil.rmtree(Path(env.subst("$PROJECT_LIBDEPS_DIR")) / env.subst("$PIOENV") / "can_lib",
              ignore_errors=True)
