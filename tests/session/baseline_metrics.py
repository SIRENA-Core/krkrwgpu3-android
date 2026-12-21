#!/usr/bin/env python3
"""Collect S0 baseline metrics on the disposable org.tvp.sessiontest host.

Requires ANDROID_SERIAL (all adb calls use adb -s) and the debug Probe host with
the wgpu kernel. Only writes files/fixture/startup.tjs in the test package's
private directory via run-as; no commercial assets, save data or raw logs are
read or saved. All output is key=value lines on stdout; failures exit non-zero.

Methods, units and assumptions (times in ms unless noted):
- cold_{i}_*: each run force-stops the test package, clears logcat, samples
  device "date +%s%3N", runs "am start -W" and parses TotalTime. Log cat
  "-d -v epoch --pid=<pid>" supplies timestamps (same device clock) for
  "Render backend initialized: <backend>", "Startup script ended." and
  "KR wgpu submitted generation 1" (up to 15 s). start_to_* includes the adb
  round-trip between the date sample and am start; backend_to_first_present is
  a pure logcat delta. Medians over --cold-runs.
- static_*: static scene (probeTimer disabled), 3 s warm-up. CPU% is
  (utime+stime tick delta) / (CLK_TCK * wall seconds) * 100 measured around
  --static-seconds from /proc/<pid>/stat; it is summed over all process threads
  relative to one core (read via shell cat, or run-as fallback). CLK_TCK comes
  from getconf or defaults to 100. Threads and VmRSS/VmHWM are from
  /proc/<pid>/status (thread count also checked via /proc/<pid>/task when
  readable). PSS/RSS (KiB -> MB by /1024) come from "dumpsys meminfo <pid>"
  App Summary TOTAL (or explicit TOTAL PSS / TOTAL RSS lines); RSS falls back
  to VmRSS if meminfo has no RSS column, as noted by static_rss_source.
- input_{i}_*: static scene foreground. A raw/PNG screencap header gives the
  current landscape display size. Before each tap the latest SurfaceFlinger
  --latency presentation timestamp is recorded; "input tap" is sent at screen
  center; polling ~25 ms (plus adb latency) up to 2 s waits for a newer
  timestamp. input_{i}_to_frame_host_ms is host monotonic from issuing the tap
  until the newer timestamp is observed (upper bound, includes adb round-trip
  and poll granularity, and may catch the 500 ms keepalive frame instead of the
  input-driven one). tap_cmd_ms is the synchronous tap command duration.
  input_to_frame_sf_ms is unmeasured (no device input-event alignment).
- animation_*: frame_intervals.measure(serial, --seconds, "[BBQ] TVP wgpu") on a
  foreground animation scene; reports frames, >100ms gaps, P50/P95/P99/max ms.
  Fails if the required wgpu layer or process changes.
- resume_{i}_*: static scene with --ez traceResume true; --cycles rounds of
  KEYCODE_HOME -> 1.2 s -> "am start -W --activity-single-top". Same pid,
  single "Startup script ended.", and exactly one generation 1..N log are
  required. restore_ms is am start -W TotalTime; present_ms is the generation
  N logcat epoch minus device epoch sampled immediately before that am start
  (includes adb launch latency). first/firstLit/empty/dark/lit/invalid/other
  come from the latest KRResume summary line (ResumeTrace, ms offsets from its
  1.5 s PixelCopy window start) and are emitted as-is, including negative
  first/firstLit. Under the wgpu session host the legacy ResumeTrace PixelCopy
  reads the parent SurfaceView while wgpu presents in the separate child
  layer, so firstLit is not measured (observed first=-1, firstLit=-1, lit=0,
  dark=0, empty~170, invalid=1); use restore_ms, present_ms and the
  same-pid/single-start/per-generation log checks as the resume baseline.
  Medians are reported.
- exit_{i}_*: animation scene with --ez destroy true (Probe calls finish()
  2500 ms after onCreate). Android 16 caches the process of a finished
  Activity, so pidof keeps returning the same pid; exit latency is measured
  from engine/host logs (tags KRKRWGPU3, SDL and SDL/APP), never by waiting for the pid
  to disappear. onPause(), "KRKRWGPU3 quit successfully!", "Finished main
  function" and onDestroy() must each appear exactly once, with onPause() <=
  quit <= Finished main function and onPause() <= onDestroy(); normally
  onDestroy() follows "Finished main function" by about 0.5 s (after
  surfaceDestroyed()/nativePause()/onStop()). pause_to_quit_ms = quit -
  onPause(); quit_to_return_ms = Finished main function - quit;
  pause_to_main_return_ms = Finished main function - onPause();
  pause_to_destroy_ms = onDestroy() - onPause(). Medians over --exit-runs;
  each run ends with am force-stop for cleanup only.
"""

import argparse
import contextlib
import io
import os
from pathlib import Path
import re
import shlex
import statistics
import struct
import subprocess
import sys
import time

PACKAGE = "org.tvp.sessiontest"
ACTIVITY = PACKAGE + "/.Probe"
ROOT = Path(__file__).resolve().parent
ANIMATION = (ROOT.parent / "render/startup.tjs").read_text(encoding="utf-8")
STATIC = ANIMATION + "\nprobeTimer.enabled = false;\n"
WGPU_LAYER = "[BBQ] TVP wgpu"
FIRST_PRESENT = "KR wgpu submitted generation 1"
SECTIONS = ("cold", "static", "input", "animation", "resume", "exit")
FATAL = ("FATAL EXCEPTION", "Fatal signal", "ShowException:")

sys.path.insert(0, str(ROOT.parent / "render"))
from frame_intervals import find_layer, measure, sample as sf_sample  # noqa: E402

SERIAL = ""
RENDERER = "wgpu"


# ---------------------------------------------------------------- adb helpers

def emit(key, value):
    print(f"{key}={value}", flush=True)


def fmt_ms(value):
    return f"{value:.1f}"


def adb_text(*args, timeout=20):
    if not SERIAL:
        raise SystemExit("ANDROID_SERIAL is required")
    try:
        result = subprocess.run(
            ["adb", "-s", SERIAL, *args], text=True, capture_output=True, timeout=timeout
        )
    except FileNotFoundError:
        raise SystemExit("adb not found in PATH") from None
    except subprocess.TimeoutExpired:
        raise SystemExit(f"adb {args[0]} timed out") from None
    if result.returncode != 0:
        detail = result.stderr.strip().splitlines()
        hint = f": {detail[-1]}" if detail else ""
        raise SystemExit(f"adb {args[0]} failed (exit {result.returncode}){hint}")
    return result.stdout


def adb_bytes(*args, timeout=20):
    if not SERIAL:
        raise SystemExit("ANDROID_SERIAL is required")
    try:
        result = subprocess.run(
            ["adb", "-s", SERIAL, *args], stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, timeout=timeout
        )
    except FileNotFoundError:
        raise SystemExit("adb not found in PATH") from None
    except subprocess.TimeoutExpired:
        raise SystemExit(f"adb {args[0]} timed out") from None
    if result.returncode != 0:
        raise SystemExit(f"adb {args[0]} failed (exit {result.returncode})")
    return result.stdout


def shell(*args, data=None, timeout=30):
    if not SERIAL:
        raise SystemExit("ANDROID_SERIAL is required")
    command = ["adb", "-s", SERIAL, "shell", "-T", shlex.join(args)]
    try:
        result = subprocess.run(
            command, input=data, text=True, capture_output=True, timeout=timeout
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
    """Run a shell command returning None on any failure (for fallbacks/polling)."""
    if not SERIAL:
        raise SystemExit("ANDROID_SERIAL is required")
    command = ["adb", "-s", SERIAL, "shell", "-T", shlex.join(args)]
    try:
        result = subprocess.run(command, text=True, capture_output=True, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired):
        return None
    if result.returncode != 0:
        return None
    return result.stdout.strip()


def read_pid():
    out = shell_optional("pidof", PACKAGE)
    if not out:
        return None
    parts = out.split()
    if len(parts) != 1 or not parts[0].isdigit():
        raise SystemExit(f"expected one {PACKAGE} process, found {len(parts)}")
    return parts[0]


def wait_pid(timeout=3.0):
    deadline = time.monotonic() + timeout
    while True:
        pid = read_pid()
        if pid is not None:
            return pid
        if time.monotonic() >= deadline:
            raise SystemExit(f"test process {PACKAGE} did not start")
        time.sleep(0.05)


def force_stop():
    shell("am", "force-stop", PACKAGE)
    deadline = time.monotonic() + 2.0
    while read_pid() is not None:
        if time.monotonic() >= deadline:
            raise SystemExit(f"failed to stop {PACKAGE}")
        time.sleep(0.05)


def clear_logcat():
    adb_text("logcat", "-c")


def prepare(scene):
    force_stop()
    shell("run-as", PACKAGE, "mkdir", "-p", "files/fixture/savedata")
    shell("run-as", PACKAGE, "tee", "files/fixture/startup.tjs", data=scene)


def device_ms():
    out = shell("date", "+%s%3N")
    if not out.isdigit():
        raise SystemExit(f"unexpected device date output: {out!r}")
    return int(out)


def am_start(test=None, extras=(), single_top=False):
    args = ["am", "start", "-W"]
    if single_top:
        args.append("--activity-single-top")
    args += ["-n", ACTIVITY]
    if not single_top:
        args += ["--es", "renderer", RENDERER, "--es", "test", test]
    args += list(extras)
    out = shell(*args, timeout=30)
    status = re.search(r"Status:\s*(\S+)", out)
    if status and status.group(1) != "ok":
        raise SystemExit(f"am start -W failed with status {status.group(1)}")
    total = re.search(r"TotalTime:\s*(\d+)", out)
    if not total:
        raise SystemExit("am start -W did not report TotalTime")
    return int(total.group(1))


def foreground():
    top = shell("dumpsys", "activity", "activities")
    return any(PACKAGE in line and "ResumedActivity" in line for line in top.splitlines())


# ---------------------------------------------------------------- log helpers

def log_entries(pid, *tags):
    args = ["logcat", "-d", "-v", "epoch", "--pid=" + pid]
    if tags:
        args += ["-s", *tags]
    entries = []
    for line in shell(*args, timeout=20).splitlines():
        head = line.split(None, 1)[0]
        try:
            ts = float(head)
        except ValueError:
            continue
        entries.append((ts, line))
    return entries


def marker_hits(entries, marker):
    # 防止 "generation 1" 误匹配 "generation 10"
    if marker.startswith("KR wgpu submitted generation "):
        pattern = re.compile(re.escape(marker) + r"(?!\d)")
        return [(ts, line) for ts, line in entries if pattern.search(line)]
    return [(ts, line) for ts, line in entries if marker in line]


def check_fatal(entries):
    for marker in FATAL:
        if any(marker in line for _, line in entries):
            raise SystemExit(f"test process reported {marker}")


def ready_markers(backend):
    markers = [f"Render backend initialized: {backend}", "Startup script ended."]
    if backend == "wgpu":
        markers.append(FIRST_PRESENT)
    return markers


def wait_markers(pid, markers, timeout=15.0):
    deadline = time.monotonic() + timeout
    while True:
        entries = log_entries(pid)
        check_fatal(entries)
        found = {}
        missing = []
        for marker in markers:
            hits = marker_hits(entries, marker)
            if len(hits) > 1:
                raise SystemExit(f"duplicate log marker: {marker} ({len(hits)})")
            if hits:
                found[marker] = hits[0][0]
            else:
                missing.append(marker)
        if not missing:
            return found
        if time.monotonic() >= deadline:
            missing_backend = [m for m in missing if m.startswith("Render backend initialized: ")]
            actual = [
                line.split("Render backend initialized: ", 1)[1].strip()
                for _, line in entries if "Render backend initialized: " in line
            ]
            if missing_backend and actual:
                raise SystemExit(f"unexpected render backend: {actual[-1]}")
            raise SystemExit("timeout waiting for log markers: " + ", ".join(missing))
        time.sleep(0.1)


# ---------------------------------------------------------------- device info

def device_info():
    model = shell("getprop", "ro.product.model")
    release = shell("getprop", "ro.build.version.release")
    sdk = shell("getprop", "ro.build.version.sdk")
    abi = shell("getprop", "ro.product.cpu.abi")
    size_raw = shell("wm", "size")
    density_raw = shell("wm", "density")
    size = re.search(r"Override size:\s*(\d+x\d+)", size_raw) or re.search(
        r"Physical size:\s*(\d+x\d+)", size_raw)
    density = re.search(r"Override density:\s*(\d+)", density_raw) or re.search(
        r"Physical density:\s*(\d+)", density_raw)
    if not size or not density:
        raise SystemExit("cannot parse wm size/density")
    paths = [line for line in (shell_optional("pm", "path", PACKAGE) or "").splitlines()
             if line.strip()]
    if not paths:
        raise SystemExit(f"{PACKAGE} is not installed")
    emit("device_model", model)
    emit("device_release", release)
    emit("device_sdk", sdk)
    emit("device_abi", abi)
    emit("wm_size", size.group(1))
    emit("wm_density", density.group(1))
    emit("package_path_count", len(paths))


# ---------------------------------------------------------------- 1. cold start

def run_cold(runs, backend):
    wgpu = backend == "wgpu"
    results = []
    for run in range(1, runs + 1):
        prepare(ANIMATION)
        clear_logcat()
        start_ms = device_ms()
        total_ms = am_start(f"metrics-cold-{run}")
        pid = wait_pid()
        times = wait_markers(pid, ready_markers(backend), timeout=15.0)
        if read_pid() != pid:
            raise SystemExit("test process changed during cold start")
        backend_ms = times[f"Render backend initialized: {backend}"] * 1000.0
        row = {
            "am_total_ms": total_ms,
            "start_to_backend_ms": backend_ms - start_ms,
        }
        if wgpu:
            present_ms = times[FIRST_PRESENT] * 1000.0
            row["start_to_first_present_ms"] = present_ms - start_ms
            row["backend_to_first_present_ms"] = present_ms - backend_ms
        else:
            row["start_to_first_present_ms"] = None
            row["backend_to_first_present_ms"] = None
        results.append(row)
        for key, value in row.items():
            if value is None:
                emit(f"cold_{run}_{key}", "unmeasured")
            elif key == "am_total_ms":
                emit(f"cold_{run}_{key}", int(value))
            else:
                emit(f"cold_{run}_{key}", fmt_ms(value))
        force_stop()
    for key in ("am_total_ms", "start_to_backend_ms", "start_to_first_present_ms",
                "backend_to_first_present_ms"):
        values = [row[key] for row in results if row[key] is not None]
        if values:
            emit(f"cold_median_{key}", fmt_ms(statistics.median(values)))
        else:
            emit(f"cold_median_{key}", "unmeasured")


# ---------------------------------------------------------------- 2. static CPU/memory

def read_proc_file(pid, name):
    for args in (("cat", f"/proc/{pid}/{name}"),
                 ("run-as", PACKAGE, "cat", f"/proc/{pid}/{name}")):
        out = shell_optional(*args)
        if out:
            return out
    raise SystemExit(f"cannot read /proc/{pid}/{name} via shell or run-as")


def proc_cpu_ticks(pid):
    text = read_proc_file(pid, "stat")
    tail = text.rsplit(")", 1)[-1].split()
    if len(tail) < 13:
        raise SystemExit("unexpected /proc/<pid>/stat format")
    # tail[0] 是 state（field 3），utime/stime 是 field 14/15
    return int(tail[11]) + int(tail[12])


def parse_status(text):
    values = {}
    for line in text.splitlines():
        if ":" not in line:
            continue
        key, _, rest = line.partition(":")
        values[key.strip()] = rest.strip()

    def kb(name):
        match = re.match(r"(\d+)\s*kB", values.get(name, ""))
        return int(match.group(1)) if match else None

    threads_raw = values.get("Threads", "")
    threads = int(threads_raw) if threads_raw.isdigit() else None
    return kb("VmRSS"), kb("VmHWM"), threads


def parse_meminfo(text):
    """Parse App Summary TOTAL (or explicit TOTAL PSS/RSS) in KiB."""
    pss = rss = None
    pss_field = rss_field = None
    match = re.search(r"TOTAL\s+PSS\s*:\s*([\d,]+)", text, re.I)
    if match:
        pss = int(match.group(1).replace(",", ""))
        pss_field = "TOTAL_PSS"
    match = re.search(r"TOTAL\s+RSS\s*:\s*([\d,]+)", text, re.I)
    if match:
        rss = int(match.group(1).replace(",", ""))
        rss_field = "TOTAL_RSS"
    if "App Summary" in text:
        summary = text.split("App Summary", 1)[1]
        match = re.search(r"^\s*TOTAL:\s*([\d,]+)(?:\s+[kK][bB]?)?(?:\s+([\d,]+))?",
                          summary, re.M)
        if match:
            if pss is None:
                pss = int(match.group(1).replace(",", ""))
                pss_field = "AppSummary_TOTAL_PSS"
            if rss is None and match.group(2):
                rss = int(match.group(2).replace(",", ""))
                rss_field = "AppSummary_TOTAL_RSS"
    if pss is None:
        match = re.search(r"^\s*TOTAL\s+([\d,]+)", text, re.M)
        if match:
            pss = int(match.group(1).replace(",", ""))
            pss_field = "Table_TOTAL"
    return pss, rss, pss_field, rss_field


def clk_tck():
    out = shell_optional("getconf", "CLK_TCK")
    if out and out.isdigit() and int(out) > 0:
        return int(out), "getconf"
    return 100, "fallback_100"


def task_thread_count(pid):
    listing = shell_optional("run-as", PACKAGE, "ls", f"/proc/{pid}/task")
    if not listing:
        listing = shell_optional("ls", f"/proc/{pid}/task")
    if not listing:
        return None
    count = len([line for line in listing.splitlines() if line.strip().isdigit()])
    return count or None


def run_static(backend, seconds):
    prepare(STATIC)
    clear_logcat()
    am_start("metrics-static")
    pid = wait_pid()
    wait_markers(pid, ready_markers(backend), timeout=15.0)
    time.sleep(3.0)  # 预热，等待静态场景首帧与保活稳定
    if read_pid() != pid or not foreground():
        raise SystemExit("static scene not foreground before sampling")
    tck, tck_source = clk_tck()
    t0 = time.monotonic()
    ticks0 = proc_cpu_ticks(pid)
    time.sleep(seconds)
    ticks1 = proc_cpu_ticks(pid)
    elapsed = time.monotonic() - t0
    if elapsed <= 0 or ticks1 < ticks0:
        raise SystemExit("invalid CPU sampling interval")
    cpu_percent = (ticks1 - ticks0) / tck / elapsed * 100.0
    if read_pid() != pid or not foreground():
        raise SystemExit("static scene changed during CPU sampling")
    vm_rss_kb, vm_hwm_kb, threads = parse_status(read_proc_file(pid, "status"))
    if vm_rss_kb is None or vm_hwm_kb is None:
        raise SystemExit("missing VmRSS/VmHWM in /proc/<pid>/status")
    if threads is None:
        threads = task_thread_count(pid)
    if threads is None:
        raise SystemExit("cannot read thread count from /proc/<pid>/status or task")
    task_threads = task_thread_count(pid)
    meminfo = shell("dumpsys", "meminfo", pid, timeout=20)
    pss_kb, rss_kb, pss_field, rss_field = parse_meminfo(meminfo)
    if pss_kb is None:
        raise SystemExit("cannot parse TOTAL PSS from dumpsys meminfo")
    if rss_kb is None:
        rss_kb = vm_rss_kb
        rss_field = "proc_status_VmRSS"
    if read_pid() != pid or not foreground():
        raise SystemExit("static scene changed during memory sampling")
    emit("static_cpu_percent", f"{cpu_percent:.2f}")
    emit("static_cpu_ticks", ticks1 - ticks0)
    emit("static_cpu_window_s", f"{elapsed:.3f}")
    emit("static_clk_tck", tck)
    emit("static_clk_tck_source", tck_source)
    emit("static_threads", threads)
    emit("static_task_threads", task_threads if task_threads is not None else "unmeasured")
    emit("static_pss_mb", f"{pss_kb / 1024:.2f}")
    emit("static_rss_mb", f"{rss_kb / 1024:.2f}")
    emit("static_vm_rss_mb", f"{vm_rss_kb / 1024:.2f}")
    emit("static_vm_hwm_mb", f"{vm_hwm_kb / 1024:.2f}")
    emit("static_pss_source", "meminfo:" + (pss_field or "unknown"))
    emit("static_rss_source", "meminfo:" + rss_field if not rss_field.startswith("proc_status")
         else rss_field)
    force_stop()


# ---------------------------------------------------------------- 3. input to frame

def call_frame_intervals(func, *args):
    try:
        return func(*args)
    except SystemExit as error:
        raise SystemExit(f"SurfaceFlinger sampling failed: {error}") from None
    except subprocess.SubprocessError as error:
        raise SystemExit(f"SurfaceFlinger sampling command failed: {error}") from None


def screen_size():
    data = adb_bytes("exec-out", "screencap", timeout=20)
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        if len(data) < 24:
            raise SystemExit("truncated PNG screencap header")
        width, height = struct.unpack_from(">II", data, 16)
    else:
        if len(data) < 12:
            raise SystemExit("truncated screencap header")
        width, height = struct.unpack_from("<II", data, 0)
    if not (100 <= width <= 10000 and 100 <= height <= 10000):
        raise SystemExit(f"unexpected screencap size {width}x{height}")
    if width <= height:
        raise SystemExit(f"landscape display required, got {width}x{height}")
    return width, height


def run_input(backend, runs):
    if backend != "wgpu":
        raise SystemExit("input metrics require renderer wgpu/default ([BBQ] TVP wgpu layer)")
    prepare(STATIC)
    clear_logcat()
    am_start("metrics-input")
    pid = wait_pid()
    wait_markers(pid, ready_markers(backend), timeout=15.0)
    if not foreground():
        raise SystemExit("input scene not foreground")
    time.sleep(1.0)  # 确认静态场景首帧稳定
    try:
        layer = call_frame_intervals(find_layer, SERIAL, WGPU_LAYER)
    except SystemExit as error:
        raise SystemExit(f"required wgpu child layer {WGPU_LAYER!r} not found: {error}") from None
    call_frame_intervals(sf_sample, SERIAL, layer)
    width, height = screen_size()
    cx, cy = width // 2, height // 2
    results = []
    for run in range(1, runs + 1):
        if read_pid() != pid or not foreground():
            raise SystemExit("test session changed before input run")
        before = call_frame_intervals(sf_sample, SERIAL, layer)
        base = max(before)
        t0 = time.monotonic()
        shell("input", "tap", str(cx), str(cy), timeout=15)
        t1 = time.monotonic()
        deadline = time.monotonic() + 2.0
        observed = None
        while time.monotonic() < deadline:
            time.sleep(0.025)
            current = call_frame_intervals(sf_sample, SERIAL, layer)
            if any(ts > base for ts in current):
                observed = time.monotonic()
                break
        if observed is None:
            raise SystemExit(f"input run {run}: no new presentation timestamp within 2s")
        host_ms = (observed - t0) * 1000.0
        tap_ms = (t1 - t0) * 1000.0
        results.append(host_ms)
        emit(f"input_{run}_to_frame_host_ms", fmt_ms(host_ms))
        emit(f"input_{run}_tap_cmd_ms", fmt_ms(tap_ms))
    if read_pid() != pid or not foreground():
        raise SystemExit("test session changed during input runs")
    if call_frame_intervals(find_layer, SERIAL, WGPU_LAYER) != layer:
        raise SystemExit("wgpu layer changed during input runs")
    emit("input_median_to_frame_host_ms", fmt_ms(statistics.median(results)))
    emit("input_to_frame_sf_ms", "unmeasured")


# ---------------------------------------------------------------- 4. animation

def run_animation(backend, seconds):
    if backend != "wgpu":
        raise SystemExit("animation metrics require renderer wgpu/default ([BBQ] TVP wgpu layer)")
    prepare(ANIMATION)
    clear_logcat()
    am_start("metrics-animation")
    pid = wait_pid()
    wait_markers(pid, ready_markers(backend), timeout=15.0)
    if read_pid() != pid or not foreground():
        raise SystemExit("animation scene not foreground")
    try:
        call_frame_intervals(find_layer, SERIAL, WGPU_LAYER)
    except SystemExit as error:
        raise SystemExit(f"required wgpu child layer {WGPU_LAYER!r} not found: {error}") from None
    buffer = io.StringIO()
    try:
        with contextlib.redirect_stdout(buffer):
            call_frame_intervals(measure, SERIAL, seconds, WGPU_LAYER)
    except SystemExit as error:
        raise SystemExit(f"animation sampling failed: {error}") from None
    text = buffer.getvalue()
    frames = re.search(r"frames=(\d+)\s+>100ms=(\d+)", text)
    gaps = {p: re.search(rf"P{p}=([0-9.]+)ms", text) for p in (50, 95, 99, 100)}
    if not frames or not all(gaps.values()):
        raise SystemExit("unexpected frame_intervals measure output")
    if read_pid() != pid or not foreground():
        raise SystemExit("test session changed during animation sampling")
    emit("animation_seconds", seconds)
    emit("animation_frames", int(frames.group(1)))
    emit("animation_gt100ms", int(frames.group(2)))
    for p in (50, 95, 99):
        emit(f"animation_p{p}_ms", gaps[p].group(1))
    emit("animation_max_ms", gaps[100].group(1))


# ---------------------------------------------------------------- 5. Home resume

KR_RESUME_RE = re.compile(
    r"empty=(\d+) invalid=(\d+) other=(\d+) dark=(\d+) lit=(\d+) "
    r"first=(-?\d+) firstLit=(-?\d+)"
)


def run_resume(cycles, backend):
    if backend != "wgpu":
        raise SystemExit("resume metrics require renderer wgpu/default (wgpu generation markers)")
    prepare(STATIC)
    clear_logcat()
    am_start("metrics-resume", ("--ez", "traceResume", "true"))
    pid = wait_pid()
    wait_markers(pid, ready_markers(backend), timeout=15.0)
    if not foreground():
        raise SystemExit("resume scene not foreground")
    time.sleep(1.0)
    rows = []
    for cycle in range(1, cycles + 1):
        if not foreground():
            raise SystemExit(f"test activity lost foreground before resume cycle {cycle}")
        shell("input", "keyevent", "KEYCODE_HOME")
        time.sleep(1.2)
        dev_ms = device_ms()
        restore_ms = am_start(single_top=True)
        time.sleep(1.7)
        generation = cycle + 1
        gen_marker = f"KR wgpu submitted generation {generation}"
        deadline = time.monotonic() + 3.0
        while True:
            entries = log_entries(pid)
            check_fatal(entries)
            gen_hits = marker_hits(entries, gen_marker)
            summaries = [line for _, line in entries if "empty=" in line and "firstLit=" in line]
            if len(gen_hits) > 1:
                raise SystemExit(f"duplicate generation log: generation {generation}")
            if len(summaries) > cycle:
                raise SystemExit("duplicate KRResume sample")
            if len(gen_hits) == 1 and len(summaries) == cycle:
                break
            if time.monotonic() >= deadline:
                raise SystemExit(
                    f"resume cycle {cycle}: missing generation {generation} marker or KRResume sample")
            time.sleep(0.1)
        if read_pid() != pid:
            raise SystemExit(f"test process changed during resume cycle {cycle}")
        entries = log_entries(pid)
        check_fatal(entries)
        if len(marker_hits(entries, "Startup script ended.")) != 1:
            raise SystemExit(f"resume cycle {cycle}: startup script did not run exactly once")
        for gen in range(1, generation + 1):
            marker = f"KR wgpu submitted generation {gen}"
            if len(marker_hits(entries, marker)) != 1:
                raise SystemExit(f"resume cycle {cycle}: expected one {marker} log")
        summaries = [line for _, line in entries if "empty=" in line and "firstLit=" in line]
        if len(summaries) != cycle:
            raise SystemExit(f"resume cycle {cycle}: expected {cycle} KRResume samples, got {len(summaries)}")
        match = KR_RESUME_RE.search(summaries[-1])
        if not match:
            raise SystemExit("cannot parse KRResume summary line")
        empty, invalid, other, dark, lit, first, first_lit = map(int, match.groups())
        gen_ts = marker_hits(entries, gen_marker)[0][0]
        present_ms = gen_ts * 1000.0 - dev_ms
        if not foreground():
            raise SystemExit(f"test activity not in foreground after resume cycle {cycle}")
        row = {
            "restore_ms": restore_ms,
            "present_ms": present_ms,
            "first_ms": first,
            "firstLit_ms": first_lit,
            "empty": empty,
            "dark": dark,
            "lit": lit,
            "invalid": invalid,
            "other": other,
        }
        rows.append(row)
        # first/firstLit 保留原值（含负值）：wgpu 会话宿主下旧 ResumeTrace 用
        # PixelCopy 读父 SurfaceView，未采到独立子图层内容，firstLit 未测
        # （实测 first=-1/firstLit=-1/lit=0/dark=0/empty≈170/invalid=1）；
        # resume 以 restore_ms/present_ms 与同一 pid/脚本只启动一次/代次日志为准。
        emit(f"resume_{cycle}_restore_ms", restore_ms)
        emit(f"resume_{cycle}_present_ms", fmt_ms(present_ms))
        emit(f"resume_{cycle}_first_ms", first)
        emit(f"resume_{cycle}_firstLit_ms", first_lit)
        emit(f"resume_{cycle}_empty", empty)
        emit(f"resume_{cycle}_dark", dark)
        emit(f"resume_{cycle}_lit", lit)
        emit(f"resume_{cycle}_invalid", invalid)
        emit(f"resume_{cycle}_other", other)
    for key in ("restore_ms", "present_ms", "first_ms", "firstLit_ms", "empty", "dark"):
        value = statistics.median(row[key] for row in rows)
        if key.endswith("_ms"):
            emit(f"resume_median_{key}", fmt_ms(value))
        else:
            emit(f"resume_median_{key}", f"{value:g}")


# ---------------------------------------------------------------- 6. exit latency

EXIT_MARKERS = (
    "onPause()",
    "KRKRWGPU3 quit successfully!",
    "Finished main function",
    "onDestroy()",
)


def run_exit(runs):
    rows = []
    for run in range(1, runs + 1):
        prepare(ANIMATION)
        clear_logcat()
        am_start(f"metrics-exit-{run}", ("--ez", "destroy", "true"))
        pid = wait_pid()
        # Android 16 会缓存 finish 后的进程（pidof 长时间仍返回同一 pid），
        # 退出延迟以引擎/宿主日志（标签 KRKRWGPU3、SDL 与 SDL/APP）为准，不等待进程消失。
        deadline = time.monotonic() + 15.0
        while True:
            entries = log_entries(pid, "KRKRWGPU3", "SDL", "SDL/APP")
            check_fatal(entries)
            found = {}
            missing = []
            for marker in EXIT_MARKERS:
                hits = marker_hits(entries, marker)
                if len(hits) > 1:
                    raise SystemExit(
                        f"exit run {run}: duplicate log marker: {marker} ({len(hits)})")
                if hits:
                    found[marker] = hits[0][0] * 1000.0
                else:
                    missing.append(marker)
            if not missing:
                break
            if time.monotonic() >= deadline:
                raise SystemExit(
                    f"exit run {run}: timeout waiting for log markers: " + ", ".join(missing))
            time.sleep(0.1)
        startup_hits = marker_hits(entries, "Startup script ended.")
        if len(startup_hits) != 1:
            raise SystemExit(
                f"exit run {run}: expected one 'Startup script ended.' log, "
                f"got {len(startup_hits)}")
        pause_ms = found["onPause()"]
        quit_ms = found["KRKRWGPU3 quit successfully!"]
        return_ms = found["Finished main function"]
        destroy_ms = found["onDestroy()"]
        if startup_hits[0][0] * 1000.0 > pause_ms:
            raise SystemExit(f"exit run {run}: startup ended after onPause()")
        if not (pause_ms <= quit_ms <= return_ms):
            raise SystemExit(f"exit run {run}: unexpected onPause/quit/main-return log order")
        if not (pause_ms <= destroy_ms):
            raise SystemExit(f"exit run {run}: onDestroy() logged before onPause()")
        row = {
            "pause_to_quit_ms": quit_ms - pause_ms,
            "quit_to_return_ms": return_ms - quit_ms,
            "pause_to_main_return_ms": return_ms - pause_ms,
            "pause_to_destroy_ms": destroy_ms - pause_ms,
        }
        rows.append(row)
        for key, value in row.items():
            emit(f"exit_{run}_{key}", fmt_ms(value))
        # 仅用于下一轮准备与脚本清理；Android 16 缓存 finish 的进程，不等 pid 消失。
        force_stop()
    for key in ("pause_to_quit_ms", "quit_to_return_ms",
                "pause_to_main_return_ms", "pause_to_destroy_ms"):
        emit(f"exit_median_{key}", fmt_ms(statistics.median(row[key] for row in rows)))


# ---------------------------------------------------------------- entry

def parse_args():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--isolated", action="store_true", required=True,
                        help="confirm this is a disposable org.tvp.sessiontest install")
    parser.add_argument("--renderer", default="wgpu",
                        choices=("wgpu", "default", "software", "vulkan", "opengl"),
                        help="Probe renderer extra (default wgpu)")
    parser.add_argument("--seconds", type=int, default=60,
                        help="continuous animation sampling window (default 60)")
    parser.add_argument("--static-seconds", type=float, default=10.0,
                        help="static CPU sampling window (default 10)")
    parser.add_argument("--cycles", type=int, default=10,
                        help="Home resume cycles (default 10)")
    parser.add_argument("--cold-runs", type=int, default=3,
                        help="cold start repetitions (default 3)")
    parser.add_argument("--input-runs", type=int, default=5,
                        help="input tap repetitions (default 5)")
    parser.add_argument("--exit-runs", type=int, default=3,
                        help="exit latency repetitions (default 3)")
    parser.add_argument("--only", default=",".join(SECTIONS),
                        help="comma separated subset of: " + ",".join(SECTIONS))
    args = parser.parse_args()
    if args.seconds < 2:
        parser.error("--seconds must be at least 2")
    if args.static_seconds <= 0:
        parser.error("--static-seconds must be positive")
    if min(args.cycles, args.cold_runs, args.input_runs, args.exit_runs) < 1:
        parser.error("repetition counts must be at least 1")
    selected = []
    for item in args.only.split(","):
        name = item.strip()
        if not name:
            continue
        if name not in SECTIONS:
            parser.error(f"unknown section: {name}")
        if name not in selected:
            selected.append(name)
    if not selected:
        parser.error("--only selects no section")
    args.sections = [name for name in SECTIONS if name in selected]
    return args


def main():
    global SERIAL, RENDERER
    args = parse_args()
    SERIAL = os.environ.get("ANDROID_SERIAL", "").strip()
    if not SERIAL:
        raise SystemExit("ANDROID_SERIAL is required")
    RENDERER = args.renderer
    backend = "wgpu" if args.renderer == "default" else args.renderer
    try:
        device_info()
        if "cold" in args.sections:
            run_cold(args.cold_runs, backend)
        if "static" in args.sections:
            run_static(backend, args.static_seconds)
        if "input" in args.sections:
            run_input(backend, args.input_runs)
        if "animation" in args.sections:
            run_animation(backend, args.seconds)
        if "resume" in args.sections:
            run_resume(args.cycles, backend)
        if "exit" in args.sections:
            run_exit(args.exit_runs)
    except BaseException:
        try:
            force_stop()
        except BaseException as cleanup:
            print(f"cleanup warning: {cleanup}", file=sys.stderr)
        raise
    else:
        force_stop()


if __name__ == "__main__":
    main()
