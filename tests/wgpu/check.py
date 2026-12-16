"""Install, run and remove only our own disposable arm64 debug probe."""
from pathlib import Path
import shlex
import subprocess
import sys
import time

PACKAGE = "org.tvp.wgputest"
APK = Path(__file__).parent / "host/build/outputs/apk/debug/SurfaceProbe-debug.apk"


def adb(*args):
    return subprocess.check_output(["adb", *args], text=True, timeout=60).strip()


def shell(*args):
    return adb("shell", "-T", shlex.join(args))


def run():
    shell("am", "force-stop", PACKAGE)
    shell("am", "start", "-W", "-n", PACKAGE + "/.Probe")
    pid = shell("pidof", PACKAGE)
    if not pid.isdigit():
        raise SystemExit("missing probe process")
    deadline = time.monotonic() + 20
    while True:
        logs = shell("logcat", "-d", "--pid=" + pid, "-s", "SurfaceProbe", "SDL",
                     "AndroidRuntime", "libc")
        for failure in ("Fatal signal", "FATAL EXCEPTION", "uncaptured ", "device lost",
                        "reader failed", "rebuild failed", "surface failed", "probe failed"):
            if failure in logs:
                raise SystemExit(f"probe failed with {failure}")
        if "Finished main function" in logs:
            break
        if time.monotonic() >= deadline:
            raise SystemExit("probe did not finish")
        time.sleep(1)
    for marker, count in (("backend: Vulkan", 1), ("offscreen passed", 1),
                          ("invalid size", 2), ("reader passed", 1), ("surface passed", 2),
                          ("output closed", 2), ("rebuild passed", 1)):
        if logs.count(marker) != count:
            raise SystemExit(f"unexpected count for {marker}")
    print("Vulkan, readback, two readers and Surface recreation passed", flush=True)


if __name__ == "__main__":
    if sys.argv[1:] != ["--isolated"]:
        raise SystemExit("requires --isolated")
    if PACKAGE in shell("pm", "list", "packages", PACKAGE):
        raise SystemExit("test package already installed")
    if "Success" not in adb("install", str(APK)):
        raise SystemExit("installation failed")
    try:
        for _ in range(3):
            run()
    finally:
        adb("uninstall", PACKAGE)
