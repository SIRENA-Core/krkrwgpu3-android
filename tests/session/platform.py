"""S5a platform service checks (clock, logs, CPU, locale-independent tools).

Runs on the disposable org.tvp.sessiontest host by default (or the group C
org.tvp.nativehost host with --native-host) on an API 29+ arm64 device selected
by ANDROID_SERIAL. Only writes a self-made startup.tjs into the package's private
files/fixture directory, never touches game assets or saves, reads logcat in
memory, and force-stops the package between runs and on exit.

Checks per run:
- System.getTickCount() before/after a ~200 ms busy loop: S5-TICK start end
  delta with end >= start and delta in 150..800 ms, plus a rapid consecutive
  pair (S5-RAPID) that must not go backwards; executed in two separate runs.
- Debug.message("S5-LOG 中文テスト") appears exactly once under logcat tag
  KRKRWGPU3, and a >2048-byte message with Japanese text survives the dynamic
  TVPConsoleLog buffer unchanged.
- Startup logs contain CPU Vendor:, CPU cores:, CPU RAM: and CPU features:
  exactly once each, and no fatal markers appear.
- System.platformName == "Android", System.processorNum >= 1 and
  System.screenWidth/Height > 0 (tTVPScreen via the window logical size).
- Safe destroy (Probe/NativeEngineActivity finish) ends with a single
  "KRKRWGPU3 quit successfully!" log.

TVPGetCurrentLanguage is not exposed through TJS and TVPOpenPatchLibUrl only
runs from the startup-patch failure dialog; both are covered by code review
(and the explicit "TVPOpenPatchLibUrl: no host activity" error path when no
host opener is registered).
"""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parent
ANIMATION = (ROOT.parent / "render/startup.tjs").read_text(encoding="utf-8")
PACKAGE = "org.tvp.sessiontest"
ACTIVITY = PACKAGE + "/.Probe"
NATIVE_PACKAGE = "org.tvp.nativehost"
NATIVE_ACTIVITY = NATIVE_PACKAGE + "/.NativeEngineActivity"
FATAL = ("FATAL EXCEPTION", "Fatal signal", "ShowException:", "TJS script error",
         "Unhandled exception")
LONG_TEXT = "A" * 2100
S5_SCRIPT = ANIMATION + f"""
var tickStart = System.getTickCount();
while (System.getTickCount() - tickStart < 200) {{}}
var tickEnd = System.getTickCount();
Debug.message("S5-TICK " + tickStart + " " + tickEnd + " " + (tickEnd - tickStart));
var rapidA = System.getTickCount();
var rapidB = System.getTickCount();
Debug.message("S5-RAPID " + rapidA + " " + rapidB);
Debug.message("S5-LOG 中文テスト");
Debug.message("S5-LONG {LONG_TEXT} 終");
Debug.message("S5-SYS platform=" + System.platformName + " cpu=" + System.processorNum
    + " screen=" + System.screenWidth + "x" + System.screenHeight);
"""
TICK_RE = re.compile(r"S5-TICK (\d+) (\d+) (\d+)")
RAPID_RE = re.compile(r"S5-RAPID (\d+) (\d+)")
SYS_RE = re.compile(r"S5-SYS platform=(\S+) cpu=(\d+) screen=(\d+)x(\d+)")

SERIAL = ""
NATIVE_HOST = False
RENDERER = "wgpu"


def shell(*args, data=None, timeout=30):
    command = ["adb", "-s", SERIAL, "shell", "-T", shlex.join(args)]
    try:
        result = subprocess.run(
            command, input=data, text=True, errors="replace",
            capture_output=True, timeout=timeout
        )
    except FileNotFoundError:
        raise SystemExit("adb not found in PATH") from None
    except subprocess.TimeoutExpired:
        raise SystemExit(f"device command timed out: {args[0]}") from None
    if result.returncode != 0:
        detail = result.stderr.strip().splitlines()
        hint = f": {detail[-1]}" if detail else ""
        raise SystemExit(f"device command failed (exit {result.returncode}): {args[0]}{hint}")
    return result.stdout.strip()


def shell_optional(*args, timeout=15):
    command = ["adb", "-s", SERIAL, "shell", "-T", shlex.join(args)]
    try:
        result = subprocess.run(
            command, text=True, errors="replace", capture_output=True, timeout=timeout
        )
    except (OSError, subprocess.TimeoutExpired):
        return None
    if result.returncode != 0:
        return None
    return result.stdout.strip()


def adb(*args, timeout=20):
    command = ["adb", "-s", SERIAL, *args]
    try:
        result = subprocess.run(
            command, text=True, errors="replace", capture_output=True, timeout=timeout
        )
    except FileNotFoundError:
        raise SystemExit("adb not found in PATH") from None
    except subprocess.TimeoutExpired:
        raise SystemExit(f"adb {args[0]} timed out") from None
    if result.returncode != 0:
        detail = result.stderr.strip().splitlines()
        hint = f": {detail[-1]}" if detail else ""
        raise SystemExit(f"adb {args[0]} failed (exit {result.returncode}){hint}")
    return result.stdout.strip()


def package():
    return NATIVE_PACKAGE if NATIVE_HOST else PACKAGE


def read_pid():
    out = shell_optional("pidof", package())
    if not out or not out.isdigit():
        return None
    return out


def stop_package():
    shell("am", "force-stop", package(), timeout=10)
    deadline = time.monotonic() + 2.0
    while read_pid() is not None:
        if time.monotonic() >= deadline:
            raise SystemExit(f"failed to stop {package()}")
        time.sleep(0.05)


def prepare_script(script):
    shell("run-as", package(), "mkdir", "-p", "files/fixture/savedata", timeout=15)
    shell("run-as", package(), "tee", "files/fixture/startup.tjs", data=script, timeout=15)


def launch():
    if NATIVE_HOST:
        args = ["am", "start", "-W", "-n", NATIVE_ACTIVITY,
                "--ez", "destroy", "true", "--ei", "destroyDelayMs", "5000"]
    else:
        args = ["am", "start", "-W", "-n", ACTIVITY,
                "--es", "renderer", RENDERER, "--ez", "array", "false",
                "--es", "test", "s5-platform", "--ez", "touch", "false",
                "--ez", "destroy", "true", "--ez", "traceResume", "false"]
    shell(*args, timeout=30)


def wait_pid(timeout=4.0):
    deadline = time.monotonic() + timeout
    while True:
        pid = read_pid()
        if pid:
            return pid
        if time.monotonic() >= deadline:
            return None
        time.sleep(0.05)


def run_once(index):
    stop_package()
    prepare_script(S5_SCRIPT)
    adb("logcat", "-c", timeout=15)
    launch()
    pid = wait_pid()
    if not pid:
        raise SystemExit(f"run {index}: {package()} process did not start")
    deadline = time.monotonic() + 20.0
    all_logs = ""
    while True:
        all_logs = shell("logcat", "-d", "--pid=" + pid, timeout=20)
        for marker in FATAL:
            if marker in all_logs:
                raise SystemExit(f"run {index}: test process reported {marker}")
        if "KRKRWGPU3 quit successfully!" in all_logs:
            break
        if time.monotonic() >= deadline:
            raise SystemExit(f"run {index}: timeout waiting for quit log")
        time.sleep(0.15)
    time.sleep(0.2)
    all_logs = shell("logcat", "-d", "--pid=" + pid, timeout=20)
    krkrwgpu3_logs = shell("logcat", "-d", "--pid=" + pid, "-s", "KRKRWGPU3", timeout=20)
    for marker in FATAL:
        if marker in all_logs:
            raise SystemExit(f"run {index}: test process reported {marker}")
    if all_logs.count("KRKRWGPU3 quit successfully!") != 1:
        raise SystemExit(f"run {index}: expected one quit log")
    if all_logs.count("Startup script ended.") != 1:
        raise SystemExit(f"run {index}: startup script did not end exactly once")

    ticks = TICK_RE.findall(krkrwgpu3_logs)
    if len(ticks) != 1:
        raise SystemExit(f"run {index}: expected one S5-TICK log, got {len(ticks)}")
    start, end, delta = (int(value) for value in ticks[0])
    if end < start:
        raise SystemExit(f"run {index}: tick went backwards {start} -> {end}")
    if delta != end - start:
        raise SystemExit(f"run {index}: tick delta mismatch {start} {end} {delta}")
    if not 150 <= delta <= 800:
        raise SystemExit(f"run {index}: tick delta {delta} ms outside 150..800 ms")

    rapid = RAPID_RE.findall(krkrwgpu3_logs)
    if len(rapid) != 1:
        raise SystemExit(f"run {index}: expected one S5-RAPID log, got {len(rapid)}")
    rapid_a, rapid_b = (int(value) for value in rapid[0])
    if rapid_b < rapid_a:
        raise SystemExit(f"run {index}: rapid tick went backwards {rapid_a} -> {rapid_b}")

    if krkrwgpu3_logs.count("S5-LOG 中文テスト") != 1:
        raise SystemExit(f"run {index}: missing or duplicated UTF-8 log marker")
    long_marker = "S5-LONG " + LONG_TEXT + " 終"
    if krkrwgpu3_logs.count(long_marker) != 1:
        raise SystemExit(f"run {index}: long UTF-8 log message was truncated or duplicated")
    for marker in ("CPU Vendor:", "CPU cores:", "CPU RAM:", "CPU features:"):
        count = krkrwgpu3_logs.count(marker)
        if count != 1:
            raise SystemExit(f"run {index}: expected one {marker} log, got {count}")

    system = SYS_RE.findall(krkrwgpu3_logs)
    if len(system) != 1:
        raise SystemExit(f"run {index}: expected one S5-SYS log, got {len(system)}")
    platform, cpu, width, height = system[0]
    if platform != "Android":
        raise SystemExit(f"run {index}: unexpected platform {platform}")
    if int(cpu) < 1 or int(width) <= 0 or int(height) <= 0:
        raise SystemExit(f"run {index}: invalid cpu/screen {cpu} {width}x{height}")
    print(f"run {index}: tick {start}->{end} ({delta} ms) rapid {rapid_a}->{rapid_b} "
          f"screen {width}x{height} cpu {cpu}", flush=True)


def main():
    global SERIAL, NATIVE_HOST, RENDERER
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--isolated", action="store_true", required=True,
                        help="confirm this is a disposable test package install")
    parser.add_argument("--native-host", action="store_true",
                        help="target org.tvp.nativehost (group C) instead of Probe")
    parser.add_argument("--renderer", default="wgpu", choices=("wgpu", "software"),
                        help="Probe renderer extra (default wgpu; session host only)")
    parser.add_argument("--runs", type=int, default=2,
                        help="separate launch runs (default 2)")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be at least 1")
    SERIAL = os.environ.get("ANDROID_SERIAL", "").strip()
    if not SERIAL:
        raise SystemExit("ANDROID_SERIAL is required")
    NATIVE_HOST = args.native_host
    RENDERER = args.renderer
    sdk = shell_optional("getprop", "ro.build.version.sdk", timeout=10)
    if not sdk or not sdk.isdigit() or int(sdk) < 29:
        raise SystemExit("requires an API 29+ device")
    installed = shell_optional("pm", "path", package(), timeout=10)
    if not installed or not installed.startswith("package:"):
        raise SystemExit(f"{package()} is not installed")
    try:
        for index in range(1, args.runs + 1):
            run_once(index)
        print("S5a platform checks passed", flush=True)
    finally:
        try:
            stop_package()
        except BaseException as cleanup:
            print(f"cleanup warning: {cleanup}", file=sys.stderr)


if __name__ == "__main__":
    main()
