# PlatformIO pre-script: FW_VERSION = `git describe --always --dirty`.
import subprocess

Import("env")  # noqa: F821 - provided by PlatformIO

try:
    version = subprocess.check_output(
        ["git", "describe", "--always", "--dirty", "--tags"], cwd=env["PROJECT_DIR"],
        stderr=subprocess.DEVNULL).decode().strip()
except Exception:
    version = "unknown"

env.Append(CPPDEFINES=[("FW_VERSION", env.StringifyMacro(version))])
