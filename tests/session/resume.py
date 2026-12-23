"""R6A admission check using only the disposable SDK test process."""
import re
import struct
import subprocess
import sys
import time

from check import ANIMATION, PACKAGE, run, shell


def foreground():
    top = shell("dumpsys", "activity", "activities")
    return any(PACKAGE in line and "ResumedActivity" in line for line in top.splitlines())


def sample(black=False):
    if not foreground():
        raise SystemExit("test activity is not in foreground")
    frame = subprocess.check_output(["adb", "exec-out", "screencap"], timeout=8)
    w, h, fmt = struct.unpack_from("<III", frame)
    offset = len(frame) - w * h * 4
    if fmt not in (1, 2) or offset not in (12, 16) or w <= h:
        raise SystemExit("requires landscape raw RGBA or RGBX screencap")
    scale = min(w / 640, h / 360)
    for x, y, color in ((80, 45, (231, 59, 64)), (560, 315, (40, 118, 219)),
                        (320, 100, (22, 51, 68))):
        if black:
            color = (0, 0, 0)
        px = int(w / 2 + (x - 320) * scale)
        py = int(h / 2 + (y - 180) * scale)
        pos = offset + 4 * (py * w + px)
        if any(abs(a - b) > 5 for a, b in zip(frame[pos:pos + 3], color)):
            raise SystemExit(f"unexpected RGB at {x},{y}: {tuple(frame[pos:pos+3])}")


def resume(mode, static=False):
    scene = ANIMATION + "\nprobeTimer.enabled = false;\n" if static else ANIMATION
    run("B-" + mode, scene, "vulkan", trace_resume=static,
        expected=("Render backend initialized: vulkan", "Startup script ended.",
                  "KR Vulkan ready: driver=vulkan filter=" + mode))
    pid = shell("pidof", PACKAGE)
    sample()
    for i in range(10):
        if not foreground():
            raise SystemExit("test activity lost focus")
        shell("input", "keyevent", "KEYCODE_HOME")
        time.sleep(1.2)
        shell("am", "start", "-W", "--activity-single-top", "-n", PACKAGE + "/.Probe")
        time.sleep(1.7 if static else 1)
        if shell("pidof", PACKAGE) != pid:
            raise SystemExit("test process changed")
        logs = shell("logcat", "-d", "--pid=" + pid, "-s", "KRKRWGPU3", "SDL", "SDL/APP")
        if (logs.count("surfaceDestroyed()") != i + 1 or
                logs.count("surfaceCreated()") != i + 2 or
                "Vulkan filter unavailable" in logs or
                logs.count("Startup script ended.") != 1):
            raise SystemExit(f"unexpected lifecycle at cycle {i + 1}")
        if static:
            trace = shell("logcat", "-d", "--pid=" + pid, "-s", "KRResume")
            results = re.findall(r"dark=(\d+) .*firstLit=(-?\d+)", trace)
            if len(results) != i + 1:
                raise SystemExit("missing or duplicated resume sample")
            dark, first = map(int, results[-1])
            print(f"firstLit={first}ms dark={dark}", flush=True)
            # TB375FC regression threshold, well below the 500 ms idle interval.
            if dark or not 0 <= first < 250:
                raise SystemExit("late or dark static frame")
        sample()
        print(f"B-{mode} cycle {i + 1} passed", flush=True)


if __name__ == "__main__":
    if sys.argv[1:] not in (["--isolated"], ["--isolated", "--static"]):
        raise SystemExit("requires --isolated")
    try:
        for mode in ("direct", "cas"):
            resume(mode, "--static" in sys.argv)
    finally:
        shell("am", "force-stop", PACKAGE)
