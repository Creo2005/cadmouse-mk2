# PlatformIO pre-build script: FIRMWARE_VERSION from the git tag.
#   tagged commit    -> MK2-v1.1
#   3 commits later  -> MK2-v1.1+3
#   uncommitted edits add "*"
# Without git or tags it leaves FIRMWARE_VERSION to config.h (fallback value).
import subprocess

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)


def git(*args):
    return subprocess.check_output(["git", *args], cwd=env.subst("$PROJECT_DIR"),  # noqa: F821
                                   stderr=subprocess.DEVNULL, text=True).strip()


try:
    desc = git("describe", "--tags", "--match", "v*", "--dirty=*", "--long")
except Exception:
    desc = ""

if desc:
    dirty = desc.endswith("*")
    tag, ahead, _sha = desc.rstrip("*").rsplit("-", 2)
    version = "MK2-" + tag + ("" if ahead == "0" else "+" + ahead) + ("*" if dirty else "")
    print("Firmware version:", version)
    env.Append(CPPDEFINES=[("FIRMWARE_VERSION", env.StringifyMacro(version))])  # noqa: F821
