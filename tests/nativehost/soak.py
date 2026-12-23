"""Soak/long-run mixed checks for the standalone Android native host (06).

Runs against the already installed disposable org.tvp.nativehost package
(group C wgpu or group D software) and the isolated game fixtures prepared by
the main session under files/fixture/other/{g2,l2d,video}. The script never
installs or uninstalls the APK and never reads or writes the original saves on
the device: it moves fixed fixture entries between other/<phase> and the
fixture root, writes root savedata from read-only copies of the two save zips
streamed over `adb exec-out cat`, and clears only the isolated
files/fixture/savedata directory.

Phases (fractions of --minutes): G2 new game/save/load/menu 30%, G2 Emote
10%, Live2D 40%, Video 20%. Each phase is entered with the default launch
arguments (no rawargs), mixed with background/resume, rotation, media volume
changes and cold/graceful restarts, sampled every ~5 s into a CSV (memory, RSS,
threads, FDs, GPU layers/output generations, AAudio opens/close underruns,
error count, tap latency) and checked for log errors, duplicate startup/quit,
black screenshots, save file integrity, Emote/Live2D/video markers. Live2D
phase also samples SurfaceFlinger presentation intervals when available.

Incomplete coverage exits 2 (PARTIAL), runtime failures exit 1 (FAIL).
Exits 0 with a final `soak: PASS ...` line only when no fatal/ShowException/
TJS script/Unhandled exception/ANR/AAudio error or unexpected process death
was observed; on failure it prints diagnostics, cleans up with force-stop and
returns non-zero without deleting fixture files.
"""
import argparse
import csv
import math
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys
import tempfile
import time
import zipfile

PACKAGE = "org.tvp.nativehost"
ACTIVITY = PACKAGE + "/.NativeEngineActivity"
FIXTURE = "files/fixture"
BASE_W, BASE_H = 2944, 1840

GAME_ENTRIES = {
    "g2": ["adultsonly.xp3", "data.xp3", "emote.xp3", "emotewin.xp3", "emotewin_low.xp3",
           "evimage.xp3", "patch.tjs", "patch.xp3", "patch2.xp3", "plugin", "voice.xp3"],
    "l2d": ["data.xp3", "evimage.xp3", "fgimage.xp3", "image.xp3", "live2d.xp3",
            "patch.xp3", "patch2.xp3", "plugin", "scn.xp3", "video.xp3", "voice.xp3",
            "voice2.xp3"],
    "video": ["startup.tjs", "sample.mp4"],
}
PHASES_ORDER = [("g2_new", 0.30), ("g2_emote", 0.10), ("l2d", 0.40), ("video", 0.20)]
INTERACTION_INTERVAL = {"g2_new": 2.5, "g2_emote": 3.0, "l2d": 3.0, "video": 2.5}

# Game screen coordinates measured on the 2944x1840 TB375FC device; scaled
# proportionally from wm size on other resolutions.
COORDS = {
    "ok": (1803, 1012),
    "game_start": (2656, 632),
    "data_load": (2656, 839),
    "qs": (2541, 1492),
    "ql": (2541, 1607),
    "gear": (2817, 1607),
    "config_back": (2770, 1650),
    "slot01_load": (1008, 612),
    "center": (1200, 800),
    "l2d_continue": (1078, 1493),
    "l2d_slot": (500, 500),
    "l2d_load": (1776, 1674),
    "l2d_yes": (1270, 865),
}

G2_SAVE_REQUIREMENTS = {
    "data100.bmp": (20_000, 8_000_000),
    "datasc.ksd": (500, 8_000_000),
    "datasu.ksd": (500, 8_000_000),
}

ERROR_MARKERS = (
    "FATAL EXCEPTION", "Fatal signal", "ShowException:", "TJS script error",
    "Unhandled exception", "AAudio error=", "AAudio open failed", "AAudio unavailable:",
)
GLOBAL_ERROR_MARKERS = ("ANR in " + PACKAGE,)
SELECT_RE = re.compile(r"Render selection: requested=(.*?) effective=(\w+)")
GEN_RE = re.compile(r"KR (wgpu|software) submitted generation (\d+)(?!\d)")
AAUDIO_CLOSE_RE = re.compile(
    r"AAudio close submitted=(\d+) played=(\d+) underruns=(\d+) "
    r"underrunFrames=(\d+) latencyMs=([0-9.]+)")

CSV_FIELDS = [
    "elapsed_s", "phase", "pid", "pss_mb", "rss_mb", "threads", "fds", "gpu_layers",
    "output_gen_count", "output_gen_latest", "output_attach_count",
    "aaudio_opens", "aaudio_closes",
    "aaudio_errors", "underruns", "underrun_frames", "error_count", "tap_ms",
    "frame_count", "frame_p50_ms", "frame_p95_ms", "frame_p99_ms", "frame_max_ms",
    "frame_over_100ms", "note",
]

SERIAL = ""
GROUP = "c"
BACKEND = "wgpu"
READY_MARKER = "KR wgpu ready: Vulkan"
ALLOW_MISSING_L2D = False
DEVICE_W, DEVICE_H = BASE_W, BASE_H
TOTAL_SECONDS = 1200.0
RUN_START = 0.0
CURRENT_PID = None
CURRENT_PHASE = None
PHASE_DURATIONS = {}
PHASE_RESULTS = []
METRIC_ROWS = []
TAP_PROBES = {}
FRAME_RESULTS = []
METRICS_PATH = ""
METRICS_FILE = None
METRICS_WRITER = None
FD_STATE = {"unavailable": False}
ORIGINAL_ROTATION = {"accel": None, "user": None}
PENDING_VOLUME = None
LAUNCH_META = {"time": 0.0}
AUDIO = {
    "opens_base": 0, "closes_base": 0, "submitted_base": 0, "played_base": 0,
    "underruns_base": 0, "underrun_frames_base": 0, "finalized_pid": None,
    "latencies": [],
}
GEN = {"count_base": 0, "attach_base": 0, "finalized_pid": None}
ATTACH_MARKERS = ("EngineOutput attach generation=", "SoftwareOutput attach generation=")
LOG_STATE = {"startup_pid": None, "startup_seen": False}
STATS = {
    "home_resume": 0, "rotate": 0, "audio": 0, "cold": 0, "graceful": 0,
    "launch": 0, "errors": 0, "rotate_attempts": 0, "audio_attempts": 0, "frame_attempts": 0,
}


class SoakFailure(Exception):
    pass


class SkipPhase(Exception):
    pass


def adb_cmd(args, timeout=30):
    command = ["adb"]
    if SERIAL:
        command += ["-s", SERIAL]
    try:
        return subprocess.check_output(command + list(args), timeout=timeout)
    except FileNotFoundError:
        raise SystemExit("adb not found in PATH") from None
    except subprocess.TimeoutExpired:
        raise SoakFailure(f"adb {' '.join(args[:2])} timed out after {timeout}s") from None


def adb(*args, timeout=30):
    return adb_cmd(args, timeout=timeout).decode("utf-8", "replace").strip()


def shell(*args, timeout=30, data=None):
    command = ["adb"]
    if SERIAL:
        command += ["-s", SERIAL]
    command += ["shell", "-T", shlex.join([str(arg) for arg in args])]
    try:
        result = subprocess.run(command, input=data, text=True, errors="replace",
                                capture_output=True, timeout=timeout)
    except FileNotFoundError:
        raise SystemExit("adb not found in PATH") from None
    except subprocess.TimeoutExpired:
        raise SoakFailure(f"device command timed out after {timeout}s: {args[0]}") from None
    if result.returncode != 0:
        detail = result.stderr.strip().splitlines()
        hint = f": {detail[-1]}" if detail else ""
        raise SoakFailure(f"device command failed (exit {result.returncode}): {args[0]}{hint}")
    return result.stdout.strip()


def shell_optional(*args, timeout=15):
    command = ["adb"]
    if SERIAL:
        command += ["-s", SERIAL]
    command += ["shell", "-T", shlex.join([str(arg) for arg in args])]
    try:
        result = subprocess.run(command, text=True, errors="replace", capture_output=True,
                                timeout=timeout)
    except (OSError, subprocess.TimeoutExpired):
        return None
    if result.returncode != 0:
        return None
    return result.stdout.strip()


def run_as(*args, timeout=30):
    return shell("run-as", PACKAGE, *args, timeout=timeout)


# ---------------------------------------------------------------- process helpers

def pids():
    out = shell_optional("pidof", PACKAGE, timeout=10)
    return out.split() if out else []


def pid_alive(pid):
    return str(pid) in pids()


def ensure_single_pid(context, expected=None):
    current = pids()
    if not current:
        STATS["errors"] += 1
        raise SoakFailure(f"{context}: {PACKAGE} process is gone")
    if len(current) > 1:
        STATS["errors"] += 1
        raise SoakFailure(f"{context}: duplicate {PACKAGE} processes: {current}")
    if expected is not None and current[0] != str(expected):
        STATS["errors"] += 1
        raise SoakFailure(f"{context}: process changed {expected} -> {current[0]}")
    return current[0]


def wait_pid_single(timeout=25):
    deadline = time.monotonic() + timeout
    while True:
        current = pids()
        if len(current) > 1:
            STATS["errors"] += 1
            raise SoakFailure(f"duplicate {PACKAGE} processes: {current}")
        if len(current) == 1:
            return current[0]
        if time.monotonic() >= deadline:
            STATS["errors"] += 1
            raise SoakFailure(f"{PACKAGE}: process did not start")
        time.sleep(0.1)


def stop_package():
    shell_optional("am", "force-stop", PACKAGE, timeout=10)
    deadline = time.monotonic() + 3.0
    while pids():
        if time.monotonic() >= deadline:
            raise SoakFailure(f"failed to stop {PACKAGE}")
        time.sleep(0.1)


def foreground():
    top = shell_optional("dumpsys", "activity", "activities", timeout=15)
    if not top:
        return False
    return any(PACKAGE in line and "ResumedActivity" in line for line in top.splitlines())


def wait_foreground(context, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if foreground():
            return
        time.sleep(0.2)
    raise SoakFailure(f"{context}: {PACKAGE} is not in foreground")


# ---------------------------------------------------------------- log helpers

def logs_for(pid, timeout=20):
    return shell("logcat", "-d", "--pid=" + str(pid), timeout=timeout)


def generation_entries(logs):
    return [(match.group(1), int(match.group(2))) for match in GEN_RE.finditer(logs)]


def gen_count(logs, target):
    return sum(1 for backend, number in generation_entries(logs)
               if backend == BACKEND and number == target)


def max_generation(logs):
    values = [number for backend, number in generation_entries(logs) if backend == BACKEND]
    return max(values) if values else 0


def generation_snapshot(pid, logs):
    values = [number for backend, number in generation_entries(logs) if backend == BACKEND]
    latest = max(values) if values else 0
    attach = sum(logs.count(marker) for marker in ATTACH_MARKERS)
    if GEN["finalized_pid"] == str(pid):
        return GEN["count_base"], latest, GEN["attach_base"]
    return GEN["count_base"] + len(values), latest, GEN["attach_base"] + attach


def finalize_generations(pid, logs):
    if GEN["finalized_pid"] == str(pid):
        return
    values = [number for backend, number in generation_entries(logs) if backend == BACKEND]
    GEN["count_base"] += len(values)
    GEN["attach_base"] += sum(logs.count(marker) for marker in ATTACH_MARKERS)
    GEN["finalized_pid"] = str(pid)


def log_excerpt(logs, context, limit=30):
    lines = [line for line in logs.splitlines()
             if any(token in line for token in (
                 "KRKRWGPU3", "VID-", "AAudio", "krkrwgpu3-emote", "Live2D", "FATAL",
                 "ShowException", "TJS", "Exception", "AndroidRuntime", "Fatal signal"))]
    if not lines:
        return
    print(f"log excerpt ({context}):", file=sys.stderr)
    for line in lines[-limit:]:
        print("  " + line, file=sys.stderr)


def check_errors(logs, context):
    for marker in ERROR_MARKERS:
        if marker in logs:
            STATS["errors"] += max(1, logs.count(marker))
            log_excerpt(logs, context)
            raise SoakFailure(f"{context}: unexpected log marker {marker!r}")


def assert_single_startup(logs, context):
    count = logs.count("Startup script ended.")
    if count != 1:
        if count > 1:
            STATS["errors"] += count - 1
        raise SoakFailure(f"{context}: expected one 'Startup script ended.', got {count}")


def check_startup_log(pid, logs, context):
    count = logs.count("Startup script ended.")
    if count > 1:
        STATS["errors"] += count - 1
        raise SoakFailure(f"{context}: expected one 'Startup script ended.', got {count}")
    if count == 1:
        LOG_STATE["startup_pid"] = str(pid)
        LOG_STATE["startup_seen"] = True
        return
    # A long-running phase may rotate the logcat ring buffer; the marker was
    # verified once at startup and may legitimately scroll out later.
    if not (LOG_STATE["startup_pid"] == str(pid) and LOG_STATE["startup_seen"]):
        raise SoakFailure(f"{context}: missing 'Startup script ended.'")


def assert_no_duplicate_quit(logs, context):
    count = logs.count("KRKRWGPU3 quit successfully!")
    if count > 1:
        STATS["errors"] += count - 1
        raise SoakFailure(f"{context}: duplicate quit logs ({count})")


def refresh_logs(pid, context):
    logs = logs_for(pid)
    check_errors(logs, context)
    check_startup_log(pid, logs, context)
    assert_no_duplicate_quit(logs, context)
    return logs


def wait_for_log(pid, marker_or_predicate, timeout, context):
    deadline = time.monotonic() + timeout
    while True:
        logs = logs_for(pid)
        check_errors(logs, context)
        if not pid_alive(pid):
            STATS["errors"] += 1
            log_excerpt(logs, context)
            raise SoakFailure(f"{context}: process {pid} died while waiting")
        matched = (marker_or_predicate(logs) if callable(marker_or_predicate)
                   else marker_or_predicate in logs)
        if matched:
            return logs
        if time.monotonic() >= deadline:
            log_excerpt(logs, context)
            desc = "<predicate>" if callable(marker_or_predicate) else marker_or_predicate
            raise SoakFailure(f"{context}: timeout waiting for {desc!r} after {timeout:.0f}s")
        time.sleep(0.15)


def check_global_anr(context):
    logs = shell_optional("logcat", "-d", timeout=20)
    if not logs:
        return
    for marker in GLOBAL_ERROR_MARKERS:
        if marker in logs:
            STATS["errors"] += max(1, logs.count(marker))
            log_excerpt(logs, context)
            raise SoakFailure(f"{context}: unexpected global log marker {marker!r}")


# ---------------------------------------------------------------- fixture helpers

def stage_fixture(phase):
    lines = []
    for owner, entries in GAME_ENTRIES.items():
        for entry in entries:
            root = f"{FIXTURE}/{entry}"
            home = f"{FIXTURE}/other/{owner}/{entry}"
            if owner == "video" and entry == "startup.tjs":
                # Keep the canonical copy in other/video; a stale/test script at
                # the root must not shadow the next game's startup.
                lines.append(
                    f'if [ -e "{root}" ] && [ -e "{home}" ]; then rm -f "{root}"; '
                    f'elif [ -e "{root}" ]; then mv "{root}" "{home}"; fi')
            else:
                lines.append(f'if [ -e "{root}" ] && [ ! -e "{home}" ]; then mv "{root}" "{home}"; fi')
    for entry in GAME_ENTRIES[phase]:
        root = f"{FIXTURE}/{entry}"
        home = f"{FIXTURE}/other/{phase}/{entry}"
        # software.py/menu tests may leave a same-named root file (startup.tjs);
        # always restore the canonical fixture entry for this phase. Keep a
        # canonical copy of the tiny video startup.tjs in other/video so a test
        # script left at the root can never overwrite it on the next staging.
        if entry == "startup.tjs" and phase == "video":
            lines.append(f'if [ -e "{home}" ]; then cp -f "{home}" "{root}"; fi')
        else:
            lines.append(f'if [ -e "{home}" ]; then rm -rf "{root}"; mv "{home}" "{root}"; fi')
    lines.append(f'mkdir -p "{FIXTURE}/savedata"')
    for entry in GAME_ENTRIES[phase]:
        root = f"{FIXTURE}/{entry}"
        lines.append(f'if [ ! -e "{root}" ]; then echo "MISSING:{entry}"; fi')
    out = run_as("sh", "-c", "\n".join(lines), timeout=30)
    missing = [line.split(":", 1)[1] for line in out.splitlines()
               if line.startswith("MISSING:")]
    if missing:
        raise SoakFailure(
            f"fixture phase {phase} incomplete: missing {', '.join(missing)} "
            f"(main session must prepare files/fixture/other/{phase})")
    print(f"fixture staged phase={phase}", flush=True)


def clear_savedata():
    script = (
        f'mkdir -p "{FIXTURE}/savedata"; '
        f'rm -rf "{FIXTURE}/savedata"/*; '
        f'rm -rf "{FIXTURE}/savedata"/.[!.]* "{FIXTURE}/savedata"/..?* 2>/dev/null; '
        f'mkdir -p "{FIXTURE}/savedata"'
    )
    run_as("sh", "-c", script, timeout=15)


def write_fixture_bytes(relative, data):
    remote = f"{FIXTURE}/{relative}"
    command = ["adb"]
    if SERIAL:
        command += ["-s", SERIAL]
    command += ["shell", "-T",
                shlex.join(["run-as", PACKAGE, "sh", "-c", f'cat > "{remote}"'])]
    try:
        result = subprocess.run(command, input=data, capture_output=True, timeout=60)
    except FileNotFoundError:
        raise SystemExit("adb not found in PATH") from None
    except subprocess.TimeoutExpired:
        raise SoakFailure(f"timed out writing {relative}") from None
    if result.returncode != 0:
        raise SoakFailure(f"failed to write {relative} (exit {result.returncode})")
    size_text = run_as("wc", "-c", remote, timeout=15)
    parts = size_text.split()
    if not parts or not parts[0].isdigit() or int(parts[0]) != len(data):
        raise SoakFailure(f"{relative}: size mismatch after upload ({size_text})")


def extract_savedata_from_device_zip(zip_path, pattern, required, label):
    clear_savedata()
    written = []
    with tempfile.TemporaryDirectory(prefix="krsoak_zip_") as temp_dir:
        local = Path(temp_dir) / "saves.zip"
        command = ["adb"]
        if SERIAL:
            command += ["-s", SERIAL]
        command += ["exec-out", "cat", zip_path]
        try:
            with open(local, "wb") as target:
                result = subprocess.run(command, stdout=target, stderr=subprocess.PIPE,
                                        timeout=240)
        except FileNotFoundError:
            raise SystemExit("adb not found in PATH") from None
        except subprocess.TimeoutExpired:
            raise SoakFailure(f"{label}: timed out reading {zip_path}") from None
        if result.returncode != 0:
            detail = result.stderr.decode("utf-8", "replace").strip().splitlines()
            hint = f": {detail[-1]}" if detail else ""
            raise SoakFailure(f"{label}: cannot read {zip_path} "
                              f"(exit {result.returncode}){hint}")
        if local.stat().st_size == 0:
            raise SoakFailure(f"{label}: {zip_path} is empty")
        try:
            with zipfile.ZipFile(local) as archive:
                matched = []
                for info in archive.infolist():
                    if info.is_dir():
                        continue
                    base = info.filename.rsplit("/", 1)[-1]
                    if pattern.match(base):
                        matched.append((info.filename, base))
                names = {base for _, base in matched}
                missing = []
                for requirement in required:
                    if requirement.endswith("*"):
                        if not any(name.startswith(requirement[:-1]) for name in names):
                            missing.append(requirement)
                    elif requirement not in names:
                        missing.append(requirement)
                if missing:
                    raise SoakFailure(
                        f"{label}: {zip_path} missing required save entries {missing}; "
                        f"matched={sorted(names)}")
                for name, base in matched:
                    data = archive.read(name)
                    write_fixture_bytes(f"savedata/{base}", data)
                    written.append(f"{base}:{len(data)}")
        except zipfile.BadZipFile:
            raise SoakFailure(f"{label}: {zip_path} is not a valid zip") from None
    print(f"savedata prepared label={label} files={','.join(written)}", flush=True)


def prepare_phase_fixture(phase):
    if phase == "g2_new":
        stage_fixture("g2")
        clear_savedata()
    elif phase == "g2_emote":
        stage_fixture("g2")
        extract_savedata_from_device_zip(
            "/sdcard/galgame/猫娘乐园1_saves.zip",
            re.compile(r"^(datasc\.ksd|datasu\.ksd|data_anchor\.ksd|data0\.bmp|"
                       r"data\.cfu|savecheck)$"),
            ["datasc.ksd", "datasu.ksd", "data_anchor.ksd", "data0.bmp",
             "data.cfu", "savecheck"],
            "g2_emote")
    elif phase == "l2d":
        stage_fixture("l2d")
        extract_savedata_from_device_zip(
            "/sdcard/galgame/炎孕6_saves.zip",
            re.compile(r"^(savecheck|datasc\.ksd|datasu\.ksd|data\.cfu|"
                       r"data_anchor\.ksd|data_0001_01.*)$"),
            ["savecheck", "datasc.ksd", "datasu.ksd", "data.cfu", "data_anchor.ksd",
             "data_0001_01*"],
            "l2d")
    elif phase == "video":
        stage_fixture("video")
        run_as("mkdir", "-p", f"{FIXTURE}/savedata", timeout=10)


# ---------------------------------------------------------------- input/screenshot helpers

def tap_base(x, y, timeout=15):
    px = int(round(x * DEVICE_W / BASE_W))
    py = int(round(y * DEVICE_H / BASE_H))
    started = time.monotonic()
    shell("input", "tap", str(px), str(py), timeout=timeout)
    return (time.monotonic() - started) * 1000.0


def tap_coord(name, delay=0.0, timeout=15):
    x, y = COORDS[name]
    elapsed = tap_base(x, y, timeout=timeout)
    if delay:
        time.sleep(delay)
    return elapsed


def raw_capture(timeout=15):
    frame = adb_cmd(["exec-out", "screencap"], timeout=timeout)
    if len(frame) < 16:
        raise SoakFailure("raw screencap returned truncated data")
    w, h, fmt = struct.unpack_from("<III", frame)
    if fmt not in (1, 2) or w <= 0 or h <= 0:
        raise SoakFailure(f"requires raw RGBA/RGBX screencap, got {w}x{h} fmt={fmt}")
    offset = len(frame) - w * h * 4
    if offset not in (12, 16) or len(frame) != offset + w * h * 4:
        raise SoakFailure(f"unsupported raw screencap layout: size={len(frame)} "
                          f"{w}x{h} offset={offset}")
    return frame, w, h, offset


def screenshot_nonblack(name, retries=1, min_samples=3):
    detail = ""
    for attempt in range(retries + 1):
        if attempt:
            time.sleep(0.6)
        if not foreground():
            raise SoakFailure(f"{name}: test activity is not in foreground for screenshot")
        frame, w, h, offset = raw_capture()
        nonblack = 0
        total = 0
        max_luma = 0
        grid = 24
        for gy in range(grid):
            y = int(h * (0.08 + 0.84 * gy / (grid - 1)))
            row_base = offset + 4 * y * w
            for gx in range(grid):
                x = int(w * (0.08 + 0.84 * gx / (grid - 1)))
                pos = row_base + 4 * x
                value = max(frame[pos], frame[pos + 1], frame[pos + 2])
                total += 1
                if value > 12:
                    nonblack += 1
                if value > max_luma:
                    max_luma = value
        detail = f"nonblack={nonblack}/{total} max={max_luma} size={w}x{h}"
        if nonblack >= min_samples:
            return nonblack / float(total) if total else 0.0
    raise SoakFailure(f"{name}: screenshot is black ({detail})")


# ---------------------------------------------------------------- preflight / launch

def parse_wm_size():
    out = shell("wm", "size", timeout=10)
    override = re.findall(r"Override size:\s*(\d+)x(\d+)", out)
    physical = re.findall(r"Physical size:\s*(\d+)x(\d+)", out)
    displays = shell_optional("dumpsys", "window", "displays", timeout=10) or ""
    current = re.findall(r"\bcur=(\d+)x(\d+)", displays)
    if current:
        width, height = (int(value) for value in current[-1])
    elif override:
        width, height = (int(value) for value in override[-1])
    elif physical:
        width, height = (int(value) for value in physical[-1])
    else:
        raise SystemExit(f"cannot parse wm size output: {out!r}")
    if width <= 0 or height <= 0:
        raise SystemExit(f"invalid display size {width}x{height}")
    return width, height


def preflight():
    global DEVICE_W, DEVICE_H
    abi = shell_optional("getprop", "ro.product.cpu.abi", timeout=10) or ""
    abilist = shell_optional("getprop", "ro.product.cpu.abilist", timeout=10) or ""
    if "arm64" not in abi and "arm64" not in abilist:
        raise SystemExit(f"requires arm64-v8a device, got abi={abi!r}")
    sdk_text = shell_optional("getprop", "ro.build.version.sdk", timeout=10) or ""
    if not sdk_text.isdigit():
        raise SystemExit(f"unexpected ro.build.version.sdk: {sdk_text!r}")
    sdk = int(sdk_text)
    min_sdk = 29 if GROUP == "c" else 26
    if sdk < min_sdk:
        raise SystemExit(f"group {GROUP} requires API {min_sdk}+, device is API {sdk}")
    release = shell_optional("getprop", "ro.build.version.release", timeout=10) or "?"
    model = shell_optional("getprop", "ro.product.model", timeout=10) or "?"
    installed = shell_optional("pm", "path", PACKAGE, timeout=10)
    if not installed or not installed.startswith("package:"):
        raise SystemExit(f"{PACKAGE} is not installed; this script never installs or "
                         "uninstalls APKs")
    dirs = run_as(
        "sh", "-c",
        'for d in g2 l2d video; do if [ -d "files/fixture/other/$d" ]; then '
        'echo "OK:$d"; else echo "MISSING:$d"; fi; done',
        timeout=15)
    missing_dirs = [line.split(":", 1)[1] for line in dirs.splitlines()
                    if line.startswith("MISSING:")]
    if missing_dirs:
        raise SystemExit(
            "missing fixture directories files/fixture/other/"
            + ", ".join(missing_dirs)
            + "; have the main session prepare the isolated fixtures")
    checks = []
    for owner in ("g2", "l2d", "video"):
        for entry in GAME_ENTRIES[owner]:
            checks.append(
                f'if [ ! -e "{FIXTURE}/other/{owner}/{entry}" ] && '
                f'[ ! -e "{FIXTURE}/{entry}" ]; then echo "MISSING:{owner}:{entry}"; fi')
    entries_out = run_as("sh", "-c", "\n".join(checks), timeout=15)
    missing_entries = [line.split(":", 1)[1] for line in entries_out.splitlines()
                       if line.startswith("MISSING:")]
    if missing_entries:
        raise SystemExit(
            "fixture incomplete: missing " + ", ".join(missing_entries)
            + "; have the main session prepare files/fixture/other/{g2,l2d,video}")
    DEVICE_W, DEVICE_H = parse_wm_size()
    if DEVICE_W <= DEVICE_H:
        raise SystemExit(f"requires landscape display, got {DEVICE_W}x{DEVICE_H}")
    if (DEVICE_W, DEVICE_H) != (BASE_W, BASE_H):
        print(f"info: scaling tap coordinates from {BASE_W}x{BASE_H} "
              f"to {DEVICE_W}x{DEVICE_H}", flush=True)
    print(f"device model={model} release={release} sdk={sdk} abi={abi} "
          f"size={DEVICE_W}x{DEVICE_H} group={GROUP} backend={BACKEND}", flush=True)


def verify_render_selection(effective):
    if effective != BACKEND:
        raise SoakFailure(
            f"installed build does not match --group {GROUP}: "
            f"Render selection effective={effective}, expected {BACKEND}")


def wait_startup_logs(pid, timeout, require_startup=True):
    deadline = time.monotonic() + timeout
    while True:
        logs = logs_for(pid)
        check_errors(logs, "startup")
        if not pid_alive(pid):
            STATS["errors"] += 1
            log_excerpt(logs, "startup")
            raise SoakFailure(f"startup: process {pid} died before becoming ready")
        selections = SELECT_RE.findall(logs)
        if selections:
            verify_render_selection(selections[-1][1])
        if BACKEND == "wgpu" and "falling back to software" in logs:
            log_excerpt(logs, "startup")
            raise SoakFailure("group c wgpu startup fell back to software")
        ready = (bool(selections)
                 and READY_MARKER in logs
                 and f"Render backend initialized: {BACKEND}" in logs)
        startup = (not require_startup) or (
            "Startup script ended." in logs and gen_count(logs, 1) >= 1)
        if ready and startup:
            if BACKEND == "software" and (
                    "KR wgpu ready:" in logs or "KR wgpu submitted generation" in logs):
                raise SoakFailure("group d software host unexpectedly logged wgpu output")
            if require_startup:
                assert_single_startup(logs, "startup")
                if gen_count(logs, 1) != 1:
                    raise SoakFailure(
                        f"startup: expected one 'submitted generation 1', "
                        f"got {gen_count(logs, 1)}")
                LOG_STATE["startup_pid"] = str(pid)
                LOG_STATE["startup_seen"] = True
            return logs
        if time.monotonic() >= deadline:
            missing = []
            if not selections:
                missing.append("Render selection")
            if READY_MARKER not in logs:
                missing.append(READY_MARKER)
            if f"Render backend initialized: {BACKEND}" not in logs:
                missing.append(f"Render backend initialized: {BACKEND}")
            if require_startup and "Startup script ended." not in logs:
                missing.append("Startup script ended.")
            if require_startup and gen_count(logs, 1) < 1:
                missing.append("submitted generation 1")
            log_excerpt(logs, "startup")
            raise SoakFailure(f"startup timeout ({timeout:.0f}s): missing "
                              + ", ".join(missing or ["unknown"]))
        time.sleep(0.15)


def verify_group_probe():
    stage_fixture("g2")
    clear_savedata()
    stop_package()
    adb("logcat", "-c", timeout=15)
    shell("am", "start", "-W", "-n", ACTIVITY, timeout=45)
    pid = wait_pid_single(timeout=25)
    logs = wait_startup_logs(pid, timeout=30, require_startup=False)
    check_errors(logs, "group-probe")
    stop_package()
    print(f"group check ok group={GROUP} backend={BACKEND} pid={pid}", flush=True)


def launch_phase(phase, destroy_delay_ms=None):
    global CURRENT_PID
    stop_package()
    adb("logcat", "-c", timeout=15)
    extras = []
    if destroy_delay_ms is not None:
        extras = ["--ez", "destroy", "true", "--ei", "destroyDelayMs",
                  str(int(destroy_delay_ms))]
    LAUNCH_META["time"] = time.monotonic()
    out = shell("am", "start", "-W", "-n", ACTIVITY, *extras, timeout=45)
    status = re.search(r"Status:\s*(\S+)", out)
    if status and status.group(1) != "ok":
        raise SoakFailure(f"{phase}: am start failed with status {status.group(1)}")
    pid = wait_pid_single(timeout=25)
    wait_startup_logs(pid, timeout=35 if phase == "video" else 60)
    wait_foreground(f"{phase}/start", timeout=10)
    CURRENT_PID = pid
    STATS["launch"] += 1
    return pid


# ---------------------------------------------------------------- audio / metrics

def parse_aaudio_closes(logs):
    return [(int(submitted), int(played), int(underruns), int(underrun_frames),
             float(latency))
            for submitted, played, underruns, underrun_frames, latency
            in AAUDIO_CLOSE_RE.findall(logs)]


def audio_snapshot(pid, logs):
    if AUDIO["finalized_pid"] == str(pid):
        return (AUDIO["opens_base"], AUDIO["closes_base"], AUDIO["underruns_base"],
                AUDIO["underrun_frames_base"])
    closes = parse_aaudio_closes(logs)
    return (AUDIO["opens_base"] + logs.count("AAudio open"),
            AUDIO["closes_base"] + len(closes),
            AUDIO["underruns_base"] + sum(item[2] for item in closes),
            AUDIO["underrun_frames_base"] + sum(item[3] for item in closes))


def finalize_audio(pid, logs):
    if AUDIO["finalized_pid"] == str(pid):
        return
    closes = parse_aaudio_closes(logs)
    AUDIO["opens_base"] += logs.count("AAudio open")
    AUDIO["closes_base"] += len(closes)
    AUDIO["submitted_base"] += sum(item[0] for item in closes)
    AUDIO["played_base"] += sum(item[1] for item in closes)
    AUDIO["underruns_base"] += sum(item[2] for item in closes)
    AUDIO["underrun_frames_base"] += sum(item[3] for item in closes)
    AUDIO["latencies"].extend(item[4] for item in closes)
    AUDIO["finalized_pid"] = str(pid)
    finalize_generations(pid, logs)


def parse_status(text):
    values = {}
    for line in text.splitlines():
        if ":" in line:
            key, _, rest = line.partition(":")
            values[key.strip()] = rest.strip()
    rss_kb = None
    match = re.match(r"(\d+)\s*kB", values.get("VmRSS", ""))
    if match:
        rss_kb = int(match.group(1))
    threads = None
    raw_threads = values.get("Threads", "")
    if raw_threads.isdigit():
        threads = int(raw_threads)
    return rss_kb, threads


def parse_meminfo(text):
    pss = rss = None
    match = re.search(r"TOTAL\s+PSS\s*:\s*([\d,]+)", text, re.I)
    if match:
        pss = int(match.group(1).replace(",", ""))
    match = re.search(r"TOTAL\s+RSS\s*:\s*([\d,]+)", text, re.I)
    if match:
        rss = int(match.group(1).replace(",", ""))
    if "App Summary" in text:
        summary = text.split("App Summary", 1)[1]
        match = re.search(r"^\s*TOTAL:\s*([\d,]+)(?:\s+[kK][bB]?)?(?:\s+([\d,]+))?",
                          summary, re.M)
        if match:
            if pss is None:
                pss = int(match.group(1).replace(",", ""))
            if rss is None and match.group(2):
                rss = int(match.group(2).replace(",", ""))
    if pss is None:
        match = re.search(r"^\s*TOTAL\s+([\d,]+)", text, re.M)
        if match:
            pss = int(match.group(1).replace(",", ""))
    return pss, rss


def read_fd_count(pid):
    if FD_STATE["unavailable"]:
        return None
    out = shell_optional("run-as", PACKAGE, "sh", "-c",
                         f"ls /proc/{pid}/fd 2>/dev/null | wc -l", timeout=10)
    parts = out.split() if out else []
    if not parts or not parts[0].isdigit() or int(parts[0]) == 0:
        FD_STATE["unavailable"] = True
        print("warning: fd count unavailable via run-as; recording null", flush=True)
        return None
    return int(parts[0])


def read_gpu_layers():
    out = shell_optional("dumpsys", "SurfaceFlinger", "--list", timeout=15)
    if out is None:
        return None
    return sum(1 for line in out.splitlines() if "tvp wgpu" in line.lower())


def record_row(row):
    METRIC_ROWS.append(row)
    if METRICS_WRITER is not None:
        METRICS_WRITER.writerow({key: ("" if row.get(key) is None else row.get(key))
                                 for key in CSV_FIELDS})
        METRICS_FILE.flush()


def sample_metrics(phase, pid, note="sample", tap_ms=None, frame=None):
    status = shell_optional("run-as", PACKAGE, "cat", f"/proc/{pid}/status", timeout=10)
    if not status:
        status = shell_optional("cat", f"/proc/{pid}/status", timeout=10) or ""
    vm_rss, threads = parse_status(status)
    meminfo = shell_optional("dumpsys", "meminfo", str(pid), timeout=20) or ""
    pss, rss = parse_meminfo(meminfo)
    if rss is None:
        rss = vm_rss
    fds = read_fd_count(pid)
    gpu_layers = read_gpu_layers()
    logs = refresh_logs(pid, f"metrics/{phase}")
    generation_count, generation_latest, attach_count = generation_snapshot(pid, logs)
    opens, closes, underruns, underrun_frames = audio_snapshot(pid, logs)
    elapsed = round(time.monotonic() - RUN_START, 1)
    row = {
        "elapsed_s": elapsed,
        "phase": phase,
        "pid": pid,
        "pss_mb": None if pss is None else round(pss / 1024.0, 1),
        "rss_mb": None if rss is None else round(rss / 1024.0, 1),
        "threads": threads,
        "fds": fds,
        "gpu_layers": gpu_layers,
        "output_gen_count": generation_count,
        "output_gen_latest": generation_latest,
        "output_attach_count": attach_count,
        "aaudio_opens": opens,
        "aaudio_closes": closes,
        "aaudio_errors": 0,
        "underruns": underruns,
        "underrun_frames": underrun_frames,
        "error_count": STATS["errors"],
        "tap_ms": None if tap_ms is None else round(tap_ms, 1),
        "frame_count": None,
        "frame_p50_ms": None,
        "frame_p95_ms": None,
        "frame_p99_ms": None,
        "frame_max_ms": None,
        "frame_over_100ms": None,
        "note": note,
    }
    if frame is not None:
        row.update({
            "frame_count": frame["frames"],
            "frame_p50_ms": round(frame["p50"], 2),
            "frame_p95_ms": round(frame["p95"], 2),
            "frame_p99_ms": round(frame["p99"], 2),
            "frame_max_ms": round(frame["max"], 2),
            "frame_over_100ms": frame["over100"],
        })
    record_row(row)
    return row


def tap_probe(phase, pid):
    ensure_single_pid(f"tap_probe/{phase}", pid)
    elapsed_ms = tap_base(*COORDS["center"])
    TAP_PROBES.setdefault(phase, []).append((time.monotonic() - RUN_START, elapsed_ms))
    sample_metrics(phase, pid, note="tap_probe", tap_ms=elapsed_ms)
    print(f"tap_probe phase={phase} target=center ms={elapsed_ms:.1f}", flush=True)
    return elapsed_ms


# ---------------------------------------------------------------- frame intervals

def find_frame_layer():
    layers = shell_optional("dumpsys", "SurfaceFlinger", "--list", timeout=15)
    if not layers:
        return None

    def layer_name(line):
        return line.removeprefix("RequestedLayerState{").split(" parentId=")[0]

    matches = [layer_name(line) for line in layers.splitlines()
               if "tvp wgpu" in line.lower()]
    if not matches:
        matches = [layer_name(line) for line in layers.splitlines()
                   if PACKAGE in line and "SurfaceView" in line and "(BLAST)" in line]
    if not matches:
        return None
    if len(matches) > 1:
        # SurfaceFlinger can list an empty parent before its active BBQ child.
        # Select by actual presentation timestamps, independently of listing order.
        samples = [(max(times), layer) for layer in matches
                   if (times := latency_sample(layer))]
        return max(samples)[1] if samples else None
    return matches[0]


def latency_sample(layer):
    out = shell_optional("dumpsys", "SurfaceFlinger", "--latency", layer, timeout=10)
    if not out:
        return None
    times = set()
    for line in out.splitlines():
        fields = line.split()
        if len(fields) == 3 and fields[1].isdigit():
            timestamp = int(fields[1])
            if 0 < timestamp < 2**62:
                times.add(timestamp)
    return times if times else None


def measure_frame_intervals(seconds):
    try:
        layer = find_frame_layer()
        if not layer:
            print("warning: frame interval sampling skipped: no layer found", flush=True)
            return None
        previous = latency_sample(layer)
        if not previous:
            print("warning: frame interval sampling skipped: no presentation timestamps",
                  flush=True)
            return None
        start = max(previous)
        frames = set()
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            time.sleep(min(1.0, max(0.05, deadline - time.monotonic())))
            current = latency_sample(layer)
            if not current:
                print("warning: frame interval sampling aborted: latency query failed",
                      flush=True)
                return None
            if not previous.intersection(current):
                print("warning: frame interval sampling aborted: frame history lost",
                      flush=True)
                return None
            frames.update(timestamp for timestamp in current if timestamp > start)
            previous = current
        if find_frame_layer() != layer:
            print("warning: frame interval sampling aborted: surface changed", flush=True)
            return None
        if len(frames) < 2:
            print("warning: frame interval sampling aborted: insufficient frames", flush=True)
            return None
        times = sorted(frames)
        gaps = sorted((b - a) / 1e6 for a, b in zip(times, times[1:]))

        def percentile(value):
            index = math.ceil(value * len(gaps) / 100) - 1
            return gaps[max(0, min(len(gaps) - 1, index))]

        return {
            "frames": len(times),
            "p50": percentile(50),
            "p95": percentile(95),
            "p99": percentile(99),
            "max": gaps[-1],
            "over100": sum(1 for gap in gaps if gap > 100),
        }
    except (OSError, ValueError, ZeroDivisionError, SoakFailure) as error:
        print(f"warning: frame interval sampling failed: {error}", flush=True)
        return None


def frame_probe(phase, pid, seconds):
    ensure_single_pid(f"frames/{phase}", pid)
    print(f"frame_probe phase={phase} seconds={seconds:.0f} start", flush=True)
    STATS["frame_attempts"] += 1
    result = measure_frame_intervals(seconds)
    if result is None:
        print(f"frame_probe phase={phase} skipped", flush=True)
        return
    FRAME_RESULTS.append({"phase": phase, "seconds": seconds, **result})
    print(f"frame_probe phase={phase} seconds={seconds:.0f} frames={result['frames']} "
          f"P50={result['p50']:.2f}ms P95={result['p95']:.2f}ms "
          f"P99={result['p99']:.2f}ms max={result['max']:.2f}ms "
          f"over100={result['over100']}", flush=True)
    sample_metrics(phase, ensure_single_pid(f"frames/{phase}", pid),
                   note=f"frame_intervals seconds={seconds:.0f}", frame=result)


# ---------------------------------------------------------------- lifecycle actions

def home_resume_action(phase):
    pid = ensure_single_pid(f"home/{phase}", CURRENT_PID)
    logs_before = refresh_logs(pid, f"home/{phase}/before")
    gen_before = max_generation(logs_before)
    gens_before = len(generation_entries(logs_before))
    shell("input", "keyevent", "KEYCODE_HOME", timeout=15)
    time.sleep(1.2)
    ensure_single_pid(f"home/{phase}/background", pid)
    shell("am", "start", "-W", "--activity-single-top", "-n", ACTIVITY, timeout=30)
    time.sleep(1.2)
    ensure_single_pid(f"home/{phase}/resume", pid)
    wait_foreground(f"home/{phase}/resume", timeout=8)
    logs_after = refresh_logs(pid, f"home/{phase}/after")
    gen_after = max_generation(logs_after)
    gens_after = len(generation_entries(logs_after))
    if gen_after < gen_before or gens_after < gens_before:
        raise SoakFailure(f"home/{phase}: output generation regressed "
                          f"{gen_before}->{gen_after}")
    screenshot_nonblack(f"home/{phase}/resumed", retries=2)
    STATS["home_resume"] += 1
    print(f"lifecycle home_resume phase={phase} pid={pid} same=1 "
          f"gen={gen_before}->{gen_after} gens={gens_before}->{gens_after} "
          f"shot=ok errors=0", flush=True)


def read_rotation_settings():
    accel = shell_optional("settings", "get", "system", "accelerometer_rotation", timeout=10)
    user = shell_optional("settings", "get", "system", "user_rotation", timeout=10)
    if accel not in ("0", "1") or user not in ("0", "1", "2", "3"):
        return None
    if ORIGINAL_ROTATION["accel"] is None:
        ORIGINAL_ROTATION["accel"] = accel
    if ORIGINAL_ROTATION["user"] is None:
        ORIGINAL_ROTATION["user"] = user
    return accel, user


def restore_rotation_settings():
    if ORIGINAL_ROTATION["user"] is not None:
        shell_optional("settings", "put", "system", "user_rotation",
                       ORIGINAL_ROTATION["user"], timeout=10)
    if ORIGINAL_ROTATION["accel"] is not None:
        shell_optional("settings", "put", "system", "accelerometer_rotation",
                       ORIGINAL_ROTATION["accel"], timeout=10)


def rotate_action(phase):
    pid = ensure_single_pid(f"rotate/{phase}", CURRENT_PID)
    logs_before = refresh_logs(pid, f"rotate/{phase}/before")
    gen_before = max_generation(logs_before)
    resizes_before = logs_before.count("Resize")
    STATS["rotate_attempts"] += 1
    settings = read_rotation_settings()
    if not settings:
        print(f"lifecycle rotate phase={phase} skip(settings unreadable)", flush=True)
        return
    before_size = parse_wm_size()
    target = str((int(settings[1]) + 1) % 4)
    applied = False
    logs_mid = logs_before
    try:
        shell_optional("settings", "put", "system", "accelerometer_rotation", "0", timeout=10)
        if shell_optional("settings", "put", "system", "user_rotation", target,
                          timeout=10) is not None:
            applied = True
        time.sleep(2.0)
        ensure_single_pid(f"rotate/{phase}/mid", pid)
        mid_size = parse_wm_size()
        logs_mid = refresh_logs(pid, f"rotate/{phase}/mid")
        screenshot_nonblack(f"rotate/{phase}/mid", retries=3)
    finally:
        restore_rotation_settings()
    time.sleep(1.5)
    ensure_single_pid(f"rotate/{phase}/end", pid)
    wait_foreground(f"rotate/{phase}/end", timeout=8)
    logs_after = refresh_logs(pid, f"rotate/{phase}/end")
    gen_after = max_generation(logs_after)
    resizes_after = logs_after.count("Resize")
    if parse_wm_size() != before_size:
        raise SoakFailure("display size did not recover after rotation")
    if not applied:
        result = "skip(rotation settings unavailable)"
    elif (mid_size == before_size[::-1] and mid_size != before_size
          and (max_generation(logs_mid) > gen_before or logs_mid.count("Resize") > resizes_before)):
        STATS["rotate"] += 1
        result = f"changed(gen {gen_before}->{gen_after}, resize {resizes_before}->{resizes_after})"
    else:
        result = f"skip(no change gen={gen_after}, resize={resizes_after})"
    screenshot_nonblack(f"rotate/{phase}/end", retries=2)
    print(f"lifecycle rotate phase={phase} {result} pid={pid} shot=ok errors=0", flush=True)


def volume_query():
    for command in (("cmd", "media_session"), ("media",)):
        args = (*command, "volume", "--stream", "3")
        out = shell_optional(*args, "--get", timeout=8) or ""
        match = re.search(r"volume is (\d+) in range \[(\d+)\.\.(\d+)\]", out, re.I)
        if match:
            value, low, high = map(int, match.groups())
            if low <= value <= high and low < high:
                return args, value, low, high
    return None


def restore_volume():
    global PENDING_VOLUME
    if PENDING_VOLUME is None:
        return
    args, before, _, _ = PENDING_VOLUME
    shell(*args, "--set", str(before), timeout=8)
    current = volume_query()
    # Some vendor builds acknowledge --set without changing the stream.
    # Only undo a single confirmed step while the test host has focus.
    if current and abs(current[1] - before) == 1:
        wait_foreground("audio/restore", timeout=3)
        key = "KEYCODE_VOLUME_UP" if current[1] < before else "KEYCODE_VOLUME_DOWN"
        shell("input", "keyevent", key, timeout=8)
        time.sleep(0.5)
        current = volume_query()
    if not current or current[1] != before:
        raise SoakFailure(f"media volume restore unverified, expected {before}")
    PENDING_VOLUME = None


def volume_probe():
    global PENDING_VOLUME
    initial = volume_query()
    if not initial:
        return None
    _, before, low, _ = initial
    target = before - 1 if before > low else before + 1
    PENDING_VOLUME = initial
    try:
        key = "KEYCODE_VOLUME_DOWN" if target < before else "KEYCODE_VOLUME_UP"
        shell("input", "keyevent", key, timeout=8)
        time.sleep(0.5)
        current = volume_query()
        if current and current[1] == target:
            return before, target
        return None
    finally:
        restore_volume()


def audio_action(phase):
    pid = ensure_single_pid(f"audio/{phase}", CURRENT_PID)
    STATS["audio_attempts"] += 1
    wait_foreground(f"audio/{phase}", timeout=3)
    change = volume_probe()
    logs = refresh_logs(pid, f"audio/{phase}")
    if change is None:
        print(f"lifecycle audio phase={phase} skip(volume unverified)", flush=True)
        return
    before, after = change
    STATS["audio"] += 1
    print(f"lifecycle audio phase={phase} volume={before}->{after}->{before} "
          f"aaudio_open={logs.count('AAudio open')} aaudio_close={logs.count('AAudio close')} "
          "errors=0", flush=True)


def finalize_launch(pid, context):
    logs = logs_for(pid)
    check_errors(logs, context)
    check_startup_log(pid, logs, context)
    assert_no_duplicate_quit(logs, context)
    finalize_audio(pid, logs)
    check_global_anr(context)
    return logs


def cold_restart_force(phase):
    global CURRENT_PID
    old_pid = ensure_single_pid(f"cold/{phase}", CURRENT_PID)
    finalize_launch(old_pid, f"cold/{phase}/old")
    stop_package()
    new_pid = launch_phase(phase)
    if new_pid == old_pid:
        raise SoakFailure(f"cold/{phase}: pid did not change ({new_pid})")
    CURRENT_PID = new_pid
    enter_phase(phase, new_pid)
    STATS["cold"] += 1
    print(f"lifecycle cold_restart phase={phase} mode=force pid={old_pid}->{new_pid} "
          f"startup=1 gen1=1 ok", flush=True)
    return new_pid


def cold_restart_graceful(phase):
    global CURRENT_PID
    old_pid = ensure_single_pid(f"graceful/{phase}", CURRENT_PID)
    finalize_launch(old_pid, f"graceful/{phase}/old")
    stop_package()
    if TOTAL_SECONDS >= 1200:
        delay_ms = 40_000
    elif TOTAL_SECONDS >= 300:
        delay_ms = 30_000
    else:
        delay_ms = 25_000
    pid = launch_phase(phase, destroy_delay_ms=delay_ms)
    if pid == old_pid:
        raise SoakFailure(f"graceful/{phase}: pid did not change ({pid})")
    launch_time = LAUNCH_META["time"]
    if phase == "g2_new":
        time.sleep(1.2)
        tap_coord("ok", 1.5)
        tap_coord("game_start", 2.2)
        tap_coord("center", 0.3)
        tap_coord("center", 0.3)
        tap_coord("qs", 1.0)
        print(f"graceful qsave probe sizes={read_savedata_sizes()}", flush=True)
    elif phase == "video":
        wait_for_log(pid, "VID-START", timeout=15, context=f"graceful/{phase}")
    deadline = launch_time + delay_ms / 1000.0 + 25.0
    logs = ""
    quit_seen_at = None
    while True:
        logs = logs_for(pid)
        check_errors(logs, f"graceful/{phase}")
        alive = pid_alive(pid)
        quit_count = logs.count("KRKRWGPU3 quit successfully!")
        if quit_count >= 1:
            if not alive:
                break
            # Android 16 may keep the finished process cached; the engine has
            # already exited once the quit log appears and the Activity leaves
            # the foreground.
            if quit_seen_at is None:
                quit_seen_at = time.monotonic()
            if not foreground() or time.monotonic() - quit_seen_at >= 2.0:
                break
        if time.monotonic() >= deadline:
            log_excerpt(logs, f"graceful/{phase}")
            raise SoakFailure(
                f"graceful/{phase}: destroy did not finish within {delay_ms}ms "
                f"(alive={alive}, quit={quit_count})")
        time.sleep(0.3)
    logs = logs_for(pid)
    check_errors(logs, f"graceful/{phase}")
    check_startup_log(pid, logs, f"graceful/{phase}")
    quit_count = logs.count("KRKRWGPU3 quit successfully!")
    if quit_count != 1:
        raise SoakFailure(f"graceful/{phase}: expected one quit log, got {quit_count}")
    finalize_audio(pid, logs)
    check_global_anr(f"graceful/{phase}")
    stop_package()
    STATS["cold"] += 1
    STATS["graceful"] += 1
    print(f"lifecycle cold_restart phase={phase} mode=graceful pid={old_pid}->{pid} "
          f"quit=1 startup=1 ok", flush=True)
    new_pid = launch_phase(phase)
    if new_pid == pid:
        raise SoakFailure(f"graceful/{phase}: relaunch pid did not change ({new_pid})")
    CURRENT_PID = new_pid
    enter_phase(phase, new_pid)
    return new_pid


# ---------------------------------------------------------------- G2 / Emote / Live2D / video

def read_savedata_sizes(names=tuple(G2_SAVE_REQUIREMENTS)):
    parts = []
    for name in names:
        path = f"{FIXTURE}/savedata/{name}"
        parts.append(
            f'if [ -f "{path}" ]; then printf "%s %s\\n" "{name}" '
            f'"$(wc -c < "{path}")"; else printf "%s MISSING\\n" "{name}"; fi')
    out = run_as("sh", "-c", " ; ".join(parts), timeout=15)
    sizes = {}
    for line in out.splitlines():
        fields = line.split()
        if len(fields) == 2:
            name, value = fields
            sizes[name] = None if value == "MISSING" else (
                int(value) if value.isdigit() else None)
    return sizes


def verify_savedata(context):
    deadline = time.monotonic() + 6.0
    previous = None
    while True:
        sizes = read_savedata_sizes()
        ok = all(sizes.get(name) is not None and low <= sizes[name] <= high
                 for name, (low, high) in G2_SAVE_REQUIREMENTS.items())
        if ok and previous == sizes:
            return sizes
        previous = sizes if ok else None
        if time.monotonic() >= deadline:
            raise SoakFailure(f"{context}: savedata missing or unreasonable sizes {sizes}")
        time.sleep(0.25)


def g2_save_load_check(phase, pid):
    sizes = None
    for attempt in range(3):
        tap_coord("center", 0.5)
        tap_coord("qs", 0.3 if attempt == 0 else 0.5)
        try:
            sizes = verify_savedata(f"{phase}/qsave")
            break
        except SoakFailure:
            if attempt == 2:
                raise
            time.sleep(0.8)
    time.sleep(0.8)
    tap_coord("ql", 1.6)
    tap_coord("center", 0.7)
    screenshot_nonblack(f"{phase}/qload")
    refresh_logs(pid, f"{phase}/qload")
    print(f"g2_save_load phase={phase} pid={pid} sizes={sizes} qload=shot-ok", flush=True)


def g2_menu_check(phase, pid):
    tap_coord("gear", 1.2)
    screenshot_nonblack(f"{phase}/config")
    tap_coord("config_back", 1.0)
    screenshot_nonblack(f"{phase}/config_closed")
    refresh_logs(pid, f"{phase}/config")
    print(f"g2_menu phase={phase} pid={pid} open=shot-ok close=shot-ok", flush=True)


def enter_g2_new(phase, pid):
    time.sleep(1.0)
    screenshot_nonblack(f"{phase}/launch")
    # The first-boot language page (UILoader) finishes loading well after
    # "Startup script ended.", especially on the software/emulator path.
    wait_for_log(pid, "UILoader.tjs", timeout=35, context=f"{phase}/language")
    time.sleep(0.5)
    tap_coord("ok", 2.0)
    screenshot_nonblack(f"{phase}/title")
    tap_coord("game_start", 0.5)
    wait_for_log(pid, "KAGEnvPlayer.tjs", timeout=25, context=f"{phase}/story-load")
    time.sleep(3.5)
    screenshot_nonblack(f"{phase}/story")
    refresh_logs(pid, f"{phase}/story")
    g2_save_load_check(phase, pid)
    g2_menu_check(phase, pid)
    print(f"enter phase={phase} pid={pid} startup=1 qsave=ok qload=ok menu=ok", flush=True)


def enter_g2_emote(phase, pid):
    time.sleep(1.0)
    screenshot_nonblack(f"{phase}/launch")
    wait_for_log(pid, "UILoader.tjs", timeout=35, context=f"{phase}/title")
    time.sleep(0.5)
    tap_coord("data_load", 1.5)
    screenshot_nonblack(f"{phase}/loadlist")
    load_click = time.monotonic()
    tap_coord("slot01_load", 0.0)
    logs = wait_for_log(pid, lambda text: "krkrwgpu3-emote:" in text, timeout=25,
                        context=f"{phase}/load")
    remaining = 8.0 - (time.monotonic() - load_click)
    if remaining > 0:
        time.sleep(remaining)
    time.sleep(0.8)
    screenshot_nonblack(f"{phase}/scene")
    logs = refresh_logs(pid, f"{phase}/scene")
    if "krkrwgpu3-emote:" not in logs:
        log_excerpt(logs, f"{phase}/scene")
        raise SoakFailure(f"{phase}: missing krkrwgpu3-emote log after load")
    emote_lines = sum(1 for line in logs.splitlines() if "krkrwgpu3-emote:" in line)
    g2_menu_check(phase, pid)
    print(f"enter phase={phase} pid={pid} emote_logs={emote_lines} startup=1 "
          f"menu=ok shot=ok", flush=True)


def enter_l2d(phase, pid):
    wait_for_log(pid, "Startup script ended.", timeout=30, context=f"{phase}/startup")
    time.sleep(8.0)
    screenshot_nonblack(f"{phase}/title")
    tap_coord("l2d_continue", 5.0)
    tap_coord("l2d_slot", 2.0)
    tap_coord("l2d_load", 4.0)
    tap_coord("l2d_yes", 0.0)

    def l2d_loaded(text):
        return ("Live2D hooks registered" in text
                and "Live2DModel.draw" in text
                and "Live2D underlay hook" in text)

    logs = wait_for_log(pid, l2d_loaded, timeout=40, context=f"{phase}/load")
    time.sleep(1.5)
    logs = refresh_logs(pid, f"{phase}/scene")
    required = ("Live2D hooks registered", "Live2DModel.draw masks",
                "Live2D underlay hook")
    missing = [marker for marker in required if marker not in logs]
    if missing:
        log_excerpt(logs, f"{phase}/scene")
        if ALLOW_MISSING_L2D:
            raise SkipPhase(f"{phase}: missing Live2D markers {missing} "
                            "(allowed by --allow-missing-l2d)")
        raise SoakFailure(f"{phase}: missing Live2D markers {missing}")
    screenshot_nonblack(f"{phase}/scene")
    print(f"enter phase={phase} pid={pid} live2d_markers=ok startup=1 shot=ok", flush=True)


def parse_vid_ticks(logs):
    ticks = []
    for line in logs.splitlines():
        if "VID-TICK" not in line:
            continue
        elapsed = re.search(r"\be=(-?\d+)", line)
        position = re.search(r"\bpos=(-?\d+)", line)
        frame = re.search(r"\bframe=(-?\d+)", line)
        if position and frame:
            ticks.append((int(elapsed.group(1)) if elapsed else -1,
                          int(position.group(1)), int(frame.group(1))))
    return ticks


def video_has_progress(logs):
    ticks = parse_vid_ticks(logs)
    if len(ticks) < 2:
        return False
    positions = [tick[1] for tick in ticks]
    frames = [tick[2] for tick in ticks]
    if max(positions) <= min(positions) or max(frames) <= min(frames):
        return False
    elapsed = [tick[0] for tick in ticks if tick[0] >= 0]
    if len(elapsed) >= 2 and max(elapsed) <= min(elapsed):
        return False
    return True


def enter_video(phase, pid):
    wait_for_log(pid, "VID-START", timeout=25, context=f"{phase}/start")
    wait_for_log(pid, "AAudio open", timeout=15, context=f"{phase}/audio")
    wait_for_log(pid, video_has_progress, timeout=20, context=f"{phase}/tick")
    time.sleep(1.0)
    screenshot_nonblack(f"{phase}/scene")
    logs = refresh_logs(pid, f"{phase}/enter")
    ticks = parse_vid_ticks(logs)
    print(f"enter phase={phase} pid={pid} vid_start=1 aaudio_open=1 "
          f"ticks={len(ticks)} startup=1 shot=ok", flush=True)


def verify_video_progress(phase, pid):
    logs = refresh_logs(pid, f"{phase}/progress")
    if "VID-START" not in logs:
        raise SoakFailure(f"{phase}: missing VID-START log")
    if "AAudio open" not in logs:
        raise SoakFailure(f"{phase}: missing AAudio open log")
    if not video_has_progress(logs):
        log_excerpt(logs, f"{phase}/progress")
        ticks = parse_vid_ticks(logs)
        raise SoakFailure(f"{phase}: VID-TICK pos/frame did not advance "
                          f"(ticks={len(ticks)})")
    ticks = parse_vid_ticks(logs)
    positions = [tick[1] for tick in ticks]
    frames = [tick[2] for tick in ticks]
    print(f"video_check phase={phase} ticks={len(ticks)} "
          f"pos={min(positions)}..{max(positions)} "
          f"frame={min(frames)}..{max(frames)}", flush=True)


def enter_phase(phase, pid):
    if phase == "g2_new":
        enter_g2_new(phase, pid)
    elif phase == "g2_emote":
        enter_g2_emote(phase, pid)
    elif phase == "l2d":
        enter_l2d(phase, pid)
    elif phase == "video":
        enter_video(phase, pid)


def interact_phase(phase, pid, index):
    if phase == "g2_new":
        if index % 5 == 4:
            g2_menu_check(phase, pid)
        elif index % 3 == 2:
            g2_save_load_check(phase, pid)
        else:
            tap_coord("center", 0.5)
    elif phase == "g2_emote":
        if index % 8 == 3:
            g2_menu_check(phase, pid)
        elif index % 4 == 0:
            screenshot_nonblack(f"{phase}/periodic")
            refresh_logs(pid, f"{phase}/interact")
            tap_coord("center", 0.5)
        else:
            tap_coord("center", 0.5)
    elif phase == "l2d":
        if index % 4 == 0:
            screenshot_nonblack(f"{phase}/periodic")
            refresh_logs(pid, f"{phase}/interact")
        tap_coord("center", 0.5)
    elif phase == "video":
        logs = refresh_logs(pid, f"{phase}/interact")
        ticks = parse_vid_ticks(logs)
        if index % 4 == 0:
            screenshot_nonblack(f"{phase}/periodic")
            if ticks:
                print(f"video_progress phase={phase} ticks={len(ticks)} "
                      f"pos={ticks[-1][1]} frame={ticks[-1][2]}", flush=True)


# ---------------------------------------------------------------- phase runner

def allocate_counts(total, fractions):
    raw = [total * fraction for fraction in fractions]
    allocated = [int(value) for value in raw]
    remaining = total - sum(allocated)
    order = sorted(range(len(raw)), key=lambda i: (-(raw[i] - allocated[i]),
                                                    -fractions[i], i))
    for index in order[:max(0, remaining)]:
        allocated[index] += 1
    return allocated


def finish_phase(phase):
    pid = ensure_single_pid(f"{phase}/finish", CURRENT_PID)
    if phase == "video":
        verify_video_progress(phase, pid)
    finalize_launch(pid, f"{phase}/finish")
    stop_package()


def run_phase(phase, duration, actions):
    global CURRENT_PID, CURRENT_PHASE
    CURRENT_PHASE = phase
    PHASE_DURATIONS[phase] = duration
    print(f"phase {phase} start duration={duration:.1f}s actions={actions}", flush=True)
    try:
        prepare_phase_fixture(phase)
        pid = launch_phase(phase)
        CURRENT_PID = pid
        enter_phase(phase, pid)
        sample_metrics(phase, pid)
        events = []

        def add_events(kind, count, start_fraction, end_fraction, arg=None, order=0):
            for index in range(count):
                fraction = start_fraction + (end_fraction - start_fraction) * (
                    index + 0.5) / count
                events.append((duration * fraction, order, kind, arg))

        add_events("home_resume", actions.get("home_resume", 0), 0.20, 0.85, order=2)
        add_events("rotate", actions.get("rotate", 0), 0.25, 0.88, order=3)
        add_events("audio", actions.get("audio", 0), 0.18, 0.80, order=4)
        add_events("cold", actions.get("cold", 0), 0.35, 0.55, order=1)
        probe_count = max(5, int(round(duration / 120.0)))
        add_events("tap_probe", probe_count, 0.06, 0.85, order=5)
        if phase == "l2d":
            if TOTAL_SECONDS >= 1199:
                rounds = [(0.28, 60.0), (0.48, 60.0), (0.68, 60.0)]
            elif duration >= 40:
                rounds = [(0.45, max(5.0, min(12.0, duration * 0.15)))]
            else:
                rounds = []
            for fraction, seconds in rounds:
                events.append((duration * fraction, 0, "frame", seconds))
        events.sort(key=lambda item: (item[0], item[1], item[2]))

        phase_start = time.monotonic()
        phase_end = phase_start + duration
        index = 0
        next_metrics = time.monotonic() + 5.0
        next_interaction = time.monotonic() + INTERACTION_INTERVAL[phase]
        last_progress = time.monotonic()
        interaction_index = 0
        while True:
            now = time.monotonic()
            if index < len(events) and phase_start + events[index][0] <= now:
                offset, _order, kind, arg = events[index]
                index += 1
                started = time.monotonic()
                if kind == "home_resume":
                    home_resume_action(phase)
                elif kind == "rotate":
                    rotate_action(phase)
                elif kind == "audio":
                    audio_action(phase)
                elif kind == "cold":
                    if phase == "g2_new":
                        cold_restart_graceful(phase)
                    else:
                        cold_restart_force(phase)
                elif kind == "tap_probe":
                    pid = ensure_single_pid(f"tap_probe/{phase}", CURRENT_PID)
                    tap_probe(phase, pid)
                elif kind == "frame":
                    pid = ensure_single_pid(f"frames/{phase}", CURRENT_PID)
                    frame_probe(phase, pid, arg)
                if kind in ("home_resume", "rotate", "audio", "cold", "frame"):
                    print(f"event phase={phase} kind={kind} offset={offset:.1f}s "
                          f"took={time.monotonic() - started:.1f}s", flush=True)
                continue
            if index >= len(events) and now >= phase_end:
                break
            if now >= next_metrics:
                pid = ensure_single_pid(f"metrics/{phase}", CURRENT_PID)
                row = sample_metrics(phase, pid)
                next_metrics = now + 5.0
                if now - last_progress >= 55.0:
                    print(f"progress phase={phase} elapsed={now - RUN_START:.0f}s "
                          f"pid={pid} pss={row['pss_mb']} rss={row['rss_mb']} "
                          f"threads={row['threads']} fds={row['fds']} "
                          f"gen={row['output_gen_latest']}/{row['output_gen_count']} "
                          f"underruns={row['underruns']}", flush=True)
                    last_progress = now
                continue
            if now >= next_interaction and now < phase_end:
                pid = ensure_single_pid(f"interact/{phase}", CURRENT_PID)
                interact_phase(phase, pid, interaction_index)
                interaction_index += 1
                next_interaction = time.monotonic() + INTERACTION_INTERVAL[phase]
                continue
            wake = []
            if index < len(events):
                wake.append(phase_start + events[index][0])
            if now < phase_end:
                wake.extend((next_metrics, next_interaction, phase_end))
            wake = [stamp for stamp in wake if stamp > now]
            if not wake:
                time.sleep(0.05)
            else:
                time.sleep(min(0.25, max(0.02, min(wake) - now)))
        finish_phase(phase)
        PHASE_RESULTS.append((phase, "ok"))
        print(f"phase {phase} done pid={CURRENT_PID} errors=0", flush=True)
    except SkipPhase as skip:
        print(f"warning: {skip}", flush=True)
        PHASE_RESULTS.append((phase, "skipped"))
        try:
            stop_package()
        except SoakFailure:
            pass
    except SoakFailure:
        PHASE_RESULTS.append((phase, "failed"))
        raise


def run_all_phases(total_seconds):
    fractions = [fraction for _, fraction in PHASES_ORDER]
    scale = total_seconds / 1200.0
    home_total = max(1, int(round(10 * scale)))
    rotate_total = max(1, int(round(10 * scale)))
    audio_total = max(1, int(round(10 * scale)))
    home_counts = allocate_counts(home_total, fractions)
    rotate_counts = allocate_counts(rotate_total, fractions)
    audio_counts = allocate_counts(audio_total, fractions)
    cold_total = 3 if total_seconds >= 900 else (2 if total_seconds >= 240 else 1)
    cold_counts = [0, 0, 0, 0]
    cold_counts[0] = 1
    if cold_total >= 2:
        cold_counts[2] = 1
    if cold_total >= 3:
        cold_counts[3] = 1
    for index, (phase, fraction) in enumerate(PHASES_ORDER):
        run_phase(phase, total_seconds * fraction, {
            "home_resume": home_counts[index],
            "rotate": rotate_counts[index],
            "audio": audio_counts[index],
            "cold": cold_counts[index],
        })


# ---------------------------------------------------------------- summary

def median(values):
    ordered = sorted(values)
    count = len(ordered)
    if count == 0:
        return 0.0
    if count % 2:
        return ordered[count // 2]
    return (ordered[count // 2 - 1] + ordered[count // 2]) / 2.0


def format_trend(pairs):
    if not pairs:
        return "n/a"
    times = [pair[0] for pair in pairs]
    values = [float(pair[1]) for pair in pairs]
    delta = values[-1] - values[0]
    if len(pairs) > 1 and times[-1] > times[0]:
        slope = delta / max((times[-1] - times[0]) / 60.0, 1e-9)
    else:
        slope = 0.0
    return (f"start={values[0]:.4g} mid={values[len(values) // 2]:.4g} "
            f"end={values[-1]:.4g} min={min(values):.4g} max={max(values):.4g} "
            f"delta={delta:+.4g} slope={slope:+.4g}/min")


def print_trends():
    print(f"soak metrics: rows={len(METRIC_ROWS)} path={METRICS_PATH}", flush=True)
    for field in ("pss_mb", "rss_mb", "threads", "fds", "gpu_layers",
                  "output_gen_latest", "output_gen_count", "output_attach_count",
                  "aaudio_opens", "aaudio_closes", "underruns", "underrun_frames",
                  "error_count", "tap_ms"):
        pairs = [(row["elapsed_s"], row[field]) for row in METRIC_ROWS
                 if row.get(field) is not None]
        print(f"trend {field}: {format_trend(pairs)}", flush=True)
    all_taps = [elapsed for values in TAP_PROBES.values() for _, elapsed in values]
    if all_taps:
        print(f"tap latency all: n={len(all_taps)} min={min(all_taps):.1f}ms "
              f"median={median(all_taps):.1f}ms max={max(all_taps):.1f}ms", flush=True)
    for phase, values in TAP_PROBES.items():
        if values:
            elapsed = [value for _, value in values]
            print(f"tap latency phase={phase} n={len(elapsed)} "
                  f"min={min(elapsed):.1f}ms median={median(elapsed):.1f}ms "
                  f"max={max(elapsed):.1f}ms", flush=True)
    for item in FRAME_RESULTS:
        print(f"frames phase={item['phase']} seconds={item['seconds']:.0f} "
              f"frames={item['frames']} P50={item['p50']:.2f}ms "
              f"P95={item['p95']:.2f}ms P99={item['p99']:.2f}ms "
              f"max={item['max']:.2f}ms over100={item['over100']}", flush=True)
    if AUDIO["closes_base"]:
        print(f"aaudio close totals: closes={AUDIO['closes_base']} "
              f"submitted={AUDIO['submitted_base']} played={AUDIO['played_base']} "
              f"underruns={AUDIO['underruns_base']} "
              f"underrunFrames={AUDIO['underrun_frames_base']} errors=0", flush=True)
    if AUDIO["latencies"]:
        print(f"aaudio latencyMs: closes={len(AUDIO['latencies'])} "
              f"min={min(AUDIO['latencies']):.2f} "
              f"max={max(AUDIO['latencies']):.2f}", flush=True)


def coverage_gaps():
    gaps = [name for name, _ in PHASES_ORDER if (name, "ok") not in PHASE_RESULTS]
    expected = max(1, int(round(10 * TOTAL_SECONDS / 1200.0)))
    for name in ("rotate", "audio", "home_resume"):
        if STATS[name] < expected:
            gaps.append(f"{name}={STATS[name]}/{expected}")
    required = max(STATS["frame_attempts"], 3 if TOTAL_SECONDS >= 1199 else 0)
    if len(FRAME_RESULTS) < required:
        gaps.append(f"frames={len(FRAME_RESULTS)}/{required}")
    return gaps


def summary_line(success, reason=None):
    gaps = coverage_gaps()
    status = "FAIL" if not success else ("PARTIAL" if gaps else "PASS")
    elapsed_minutes = (time.monotonic() - RUN_START) / 60.0 if RUN_START else 0.0
    phases = ",".join(f"{name}={status}" for name, status in PHASE_RESULTS) or "none"
    line = (f"soak: {status} group={GROUP} "
            f"minutes={elapsed_minutes:.2f} phases={phases} "
            f"home_resume={STATS['home_resume']} rotate={STATS['rotate']} "
            f"audio={STATS['audio']} cold={STATS['cold']} "
            f"audio_attempts={STATS['audio_attempts']} "
            f"audio_skips={STATS['audio_attempts'] - STATS['audio']} "
            f"rotate_attempts={STATS['rotate_attempts']} "
            f"rotate_skips={STATS['rotate_attempts'] - STATS['rotate']} "
            f"frames={len(FRAME_RESULTS)}/{STATS['frame_attempts']} "
            f"errors={STATS['errors']}")
    if gaps:
        line += " missing=" + ",".join(gaps)
    if not success and reason:
        line += " reason=" + " ".join(str(reason).split())
    print(line, flush=True)
    return {"PASS": 0, "PARTIAL": 2, "FAIL": 1}[status]


def main():
    global SERIAL, GROUP, BACKEND, READY_MARKER, ALLOW_MISSING_L2D, TOTAL_SECONDS
    global RUN_START, METRICS_PATH, METRICS_FILE, METRICS_WRITER
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--isolated", action="store_true", required=True,
                        help="confirm this is a disposable test package install")
    parser.add_argument("--group", choices=("c", "d"), required=True,
                        help="installed host group: c=wgpu, d=software")
    parser.add_argument("--minutes", type=float, default=20.0,
                        help="mixed run duration in minutes (default 20; fractions allowed)")
    parser.add_argument("--dry-seconds", type=float, default=None,
                        help="override total duration in seconds for short dry tuning")
    parser.add_argument("--metrics-out", default=None,
                        help="CSV metrics path (default /tmp/soak_<group>_metrics.csv)")
    parser.add_argument("--allow-missing-l2d", action="store_true",
                        help="skip the Live2D phase with a warning if Live2D markers "
                             "are missing (default: fail)")
    args = parser.parse_args()
    if args.minutes <= 0:
        parser.error("--minutes must be positive")
    if args.dry_seconds is not None and args.dry_seconds <= 0:
        parser.error("--dry-seconds must be positive")
    SERIAL = os.environ.get("ANDROID_SERIAL", "").strip()
    if not SERIAL:
        raise SystemExit("ANDROID_SERIAL is required")
    GROUP = args.group
    BACKEND = "wgpu" if GROUP == "c" else "software"
    READY_MARKER = ("KR wgpu ready: Vulkan" if GROUP == "c"
                    else "KR software ready: native")
    ALLOW_MISSING_L2D = args.allow_missing_l2d
    TOTAL_SECONDS = (args.dry_seconds if args.dry_seconds is not None
                     else args.minutes * 60.0)
    METRICS_PATH = args.metrics_out or f"/tmp/soak_{GROUP}_metrics.csv"
    success = False
    reason = None
    try:
        preflight()
        verify_group_probe()
        metrics_file = Path(METRICS_PATH)
        try:
            metrics_file.parent.mkdir(parents=True, exist_ok=True)
            METRICS_FILE = open(metrics_file, "w", newline="", encoding="utf-8")
        except OSError as error:
            raise SystemExit(f"cannot open metrics file {METRICS_PATH}: {error}") from None
        METRICS_WRITER = csv.DictWriter(METRICS_FILE, fieldnames=CSV_FIELDS,
                                        extrasaction="ignore")
        METRICS_WRITER.writeheader()
        METRICS_FILE.flush()
        RUN_START = time.monotonic()
        print(f"soak start group={GROUP} backend={BACKEND} "
              f"seconds={TOTAL_SECONDS:.1f} metrics={METRICS_PATH}", flush=True)
        run_all_phases(TOTAL_SECONDS)
        print(f"soak lifecycle: home_resume={STATS['home_resume']} "
              f"rotate={STATS['rotate']} audio={STATS['audio']} "
              f"cold={STATS['cold']} graceful={STATS['graceful']} "
              f"launches={STATS['launch']}", flush=True)
        print_trends()
        success = True
    except SoakFailure as failure:
        reason = str(failure)
        print(f"soak error: {reason}", file=sys.stderr, flush=True)
        print_trends()
    finally:
        try:
            restore_volume()
        except SoakFailure as cleanup:
            success = False
            reason = f"{reason or ''} volume cleanup failed: {cleanup}"
        try:
            stop_package()
        except Exception as cleanup:
            print(f"cleanup warning: {cleanup}", file=sys.stderr)
        try:
            restore_rotation_settings()
        except Exception as cleanup:
            print(f"rotation cleanup warning: {cleanup}", file=sys.stderr)
        if METRICS_FILE is not None:
            try:
                METRICS_FILE.close()
            except OSError:
                pass
    return summary_line(success, reason)


if __name__ == "__main__":
    sys.exit(main())
