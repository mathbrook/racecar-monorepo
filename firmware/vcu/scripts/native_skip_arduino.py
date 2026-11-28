# PlatformIO extra script for the native env.
#
# ksu-fw-common bundles Arduino-only sources (logger, gps) next to the portable
# can_tools.cpp we actually want. PIO builds every source in a library, so drop
# the Arduino ones here instead of forking the library.
import os

Import("env")

SKIP = ("logger.cpp", "gps.cpp")

# lib/ksu-fw-common is a symlink to firmware/common, so match either path
COMMON = os.path.realpath(os.path.join(env.subst("$PROJECT_DIR"), "lib", "ksu-fw-common"))


def skip_arduino_sources(node):
    path = node.get_path()
    in_common = "ksu-fw-common" in path or os.path.realpath(path).startswith(COMMON + os.sep)
    if in_common and path.endswith(SKIP):
        return None
    return node


env.AddBuildMiddleware(skip_arduino_sources)
