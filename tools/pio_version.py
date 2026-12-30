# PlatformIO pre-build script: PlatformIO re-runs CMake only when a
# CMakeLists.txt or sdkconfig is newer than the CMake cache, so a bump of
# OS_VERSION in src/config.h kept the old firmware version (PROJECT_VER).
# When they differ, touch CMakeLists.txt so this build reconfigures.
import json
import os
import re

Import("env")  # noqa: F821 (PlatformIO global)

root = env["PROJECT_DIR"]  # noqa: F821
build = env.subst("$BUILD_DIR")  # noqa: F821
with open(os.path.join(root, "src", "config.h")) as f:
    m = re.search(r'#define OS_VERSION\s+"([^"]+)"', f.read())
want = m.group(1) if m else None
try:
    with open(os.path.join(build, "project_description.json")) as f:
        built = json.load(f).get("project_version")
except (OSError, ValueError):
    built = None  # first build: CMake runs anyway
if want and built and want != built:
    print(f"OS_VERSION {built} -> {want}: reconfiguring")
    os.utime(os.path.join(root, "CMakeLists.txt"))
