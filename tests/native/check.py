"""Install, run and remove only our own disposable arm64 debug probe."""
from pathlib import Path
import struct
import shlex
import subprocess
import sys
import time

PACKAGE = "org.tvp.nativewgpu"
APK = Path(__file__).parent / "host/build/outputs/apk/debug/NativeProbe-debug.apk"


def adb(*args):
    return subprocess.check_output(["adb", *args], text=True, timeout=60).strip()


def shell(*args):
    return adb("shell", "-T", shlex.join(args))


def check_screen(changed):
    # Inspect four RGB triples in memory. Never persist screenshots.
    if PACKAGE not in shell("dumpsys", "activity", "top", "-s"):
        raise SystemExit("probe no longer active")
    data = subprocess.check_output(["adb", "exec-out", "screencap"], timeout=8)
    w, h, fmt = struct.unpack_from("<III", data)
    start = len(data) - w * h * 4
    if fmt not in (1, 2) or start not in (12, 16):
        raise SystemExit("requires raw RGBA or RGBX screencap")
    expected = ((255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255))
    for i, rgb in enumerate(expected):
        if i == changed:
            rgb = (255, 255, 0)
        x, y = (1 + 2 * (i % 2)) * w // 4, (1 + 2 * (i // 2)) * h // 4
        offset = start + 4 * (y * w + x)
        if any(abs(a - b) > 4 for a, b in zip(rgb, data[offset:offset + 3])):
            raise SystemExit(f"displayed quadrant {i} mismatch")
    return w, h


def wait(pid, text):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        logs = shell("logcat", "-d", "--pid=" + pid, "-s", "NativeProbe")
        if "failed" in logs:
            raise SystemExit("native error")
        if text in logs:
            return
        time.sleep(.15)
    raise SystemExit("timeout: " + text)


def run():
    for i in range(1, 5):
        shell("am", "start", "-W", "--activity-single-top", "-n", PACKAGE + "/.Probe")
        if i == 1:
            pid = shell("pidof", PACKAGE)
            if not pid.isdigit():
                raise SystemExit("missing process")
        wait(pid, f"present {i} -1")
        if "libsdl" in shell("run-as", PACKAGE, "cat", f"/proc/{pid}/maps").lower():
            raise SystemExit("unexpected SDL mapping")
        time.sleep(.4)
        w, h = check_screen(-1)
        q = i - 1
        shell("input", "tap", str(w * (1 + 2*(q % 2)) // 4), str(h * (1 + 2*(q // 2)) // 4))
        wait(pid, f"present {i} {q}")
        time.sleep(.3)
        check_screen(q)
        shell("input", "keyevent", "KEYCODE_HOME" if i < 4 else "KEYCODE_BACK")
        wait(pid, f"closed {i}")
        print(f"generation {i} passed", flush=True)


if __name__ == "__main__":
    if sys.argv[1:] != ["--isolated"] or shell("pm", "list", "packages", PACKAGE):
        raise SystemExit("requires --isolated and unused package name")
    adb("install", str(APK))
    try:
        run()
    finally:
        adb("uninstall", PACKAGE)
