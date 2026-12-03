# PlatformIO pre-build script: FIRMWARE_VERSION from git (tools/versioning.py).
#   release tag v1.2.0                          -> MK2-v1.2.0
#   3 commits after v1.1 that include a feat    -> MK2-v1.2.0-dev.3 (next version from the commits)
#   uncommitted edits add "*"
# Without git or tags it leaves FIRMWARE_VERSION to config.h (fallback value).
import os
import sys

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

sys.path.insert(0, os.path.join(env.subst("$PROJECT_DIR"), "tools"))  # noqa: F821
try:
    import versioning

    version = versioning.firmware_version(env.subst("$PROJECT_DIR"))  # noqa: F821
except Exception as e:  # never break the build over the version
    print("Firmware version: git not usable (%s)" % e)
    version = None

if version:
    version = "MK2-" + version
    print("Firmware version:", version)
    env.Append(CPPDEFINES=[("FIRMWARE_VERSION", env.StringifyMacro(version))])  # noqa: F821
