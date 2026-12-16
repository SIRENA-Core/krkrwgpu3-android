"""Install, run and remove only our own disposable arm64 debug probe."""
from pathlib import Path
import re
import struct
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


def check_screen(stop):
    # Inspect four RGB triples in memory. Never persist screenshots.
    if PACKAGE not in shell("dumpsys", "activity", "top", "-s"):
        raise SystemExit("probe no longer active")
    data = subprocess.check_output(["adb", "exec-out", "screencap"], timeout=8)
    w, h, fmt = struct.unpack_from("<III", data)
    start = len(data) - w * h * 4
    if fmt not in (1, 2) or start not in (12, 16):
        raise SystemExit("requires raw RGBA or RGBX screencap")
    expected = ((255, 0, 0), (0, 128, 0), (0, 0, 0), (0, 0, 255))
    if stop > 4:
        expected = ((255, 0, 255) if stop != 6 else (0, 255, 255),) * 4
    for i, rgb in enumerate(expected):
        x, y = (1 + 2 * (i % 2)) * w // 4, (1 + 2 * (i // 2)) * h // 4
        offset = start + 4 * (y * w + x)
        if any(abs(a - b) > 4 for a, b in zip(rgb, data[offset:offset + 3])):
            raise SystemExit(f"displayed quadrant {i} mismatch")


def run(stop):
    shell("am", "force-stop", PACKAGE)
    shell("am", "start", "-W", "-n", PACKAGE + "/.Probe", "--ei", "finishAt", str(stop))
    pid = shell("pidof", PACKAGE)
    if not pid.isdigit():
        raise SystemExit("missing probe process")
    deadline = time.monotonic() + 25
    visible = "visible candidate 1" if stop <= 4 else ("visible software" if stop == 6 else "visible GLES")
    screen = False
    while True:
        logs = shell("logcat", "-d", "--pid=" + pid, "-s", "SurfaceProbe", "SDL",
                     "AndroidRuntime", "libc")
        for failure in ("Fatal signal", "FATAL EXCEPTION", "uncaptured ", "device lost",
                        "failed", "ANR in"):
            if failure in logs:
                raise SystemExit(f"probe {stop} failed with {failure}")
        if not screen and visible in logs:
            time.sleep(0.3)
            check_screen(stop)
            screen = True
        if "SDLActivity thread ends" in logs:
            break
        if time.monotonic() >= deadline:
            raise SystemExit("probe did not finish")
        time.sleep(0.25)
    if not screen:
        raise SystemExit("no screen verification")
    if stop > 4:
        reason = {7: "adapter unavailable", 8: "device rejected", 9: "configuration rejected"}
        markers = [reason.get(stop, "startup shader rejected"), "output closed", "detach 1",
                   "output retired", "Vulkan window released", "trying GLES"]
        if stop == 6:
            markers.extend(["injected GLES rejection", "trying software"])
        markers.extend([visible, "fallback passed", "Finished main function"])
        position = 0
        for marker in markers:
            if logs.count(marker) != 1:
                raise SystemExit(f"unexpected count for {marker}")
            position = logs.index(marker, position) + len(marker)
        if "visible candidate" in logs:
            raise SystemExit("preflight presented to the window")
        print(f"case {stop}: {visible} fallback passed", flush=True)
        return
    for marker, count in (("backend: Vulkan", 1), ("offscreen passed", 1),
                          ("invalid size", 2), ("reader passed", 1), ("surface passed", stop),
                          ("output closed", stop), ("output retired", stop), ("rebuild passed", 1),
                          ("Deferring nativeQuit", 1), ("Finished main function", 1)):
        if logs.count(marker) != count:
            raise SystemExit(f"unexpected count for {marker}")
    position = 0
    for i in range(1, stop + 1):
        markers = [f"visible candidate {i}", f"checkpoint {i}", "output closed",
                   f"detach {i} ms=", "surfaceDestroyed()"]
        if i == stop:
            markers.append("destroy returned ms=")
        markers.extend(["retiring revoked swapchain", "surface passed", "output retired"])
        for marker in markers:
            position = logs.index(marker, position) + len(marker)
    times = [int(ms) for ms in re.findall(r"(?:detach \d+|destroy returned) ms=(\d+)", logs)]
    if len(times) != stop + 1 or max(times) >= 200:
        raise SystemExit(f"UI teardown outside 200 ms test budget: {times}")
    print(f"finish at {stop}: display/retirement OK, detach and destroy ms {times}", flush=True)


if __name__ == "__main__":
    if sys.argv[1:] != ["--isolated"]:
        raise SystemExit("requires --isolated")
    if PACKAGE in shell("pm", "list", "packages", PACKAGE):
        raise SystemExit("test package already installed")
    if "Success" not in adb("install", str(APK)):
        raise SystemExit("installation failed")
    try:
        for stop in (7, 8, 9, 5, 6, 1, 2, 3, 4):
            run(stop)
    finally:
        adb("uninstall", PACKAGE)
