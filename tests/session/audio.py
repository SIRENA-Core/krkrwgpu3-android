"""S6 AAudio output checks (concurrent streams, pause/resume, seek, end, close).

Runs on the disposable org.tvp.sessiontest host by default (or the group C
org.tvp.nativehost host with --native-host) on an API 29+ arm64 device selected
by ANDROID_SERIAL. Generates three self-made PCM16 WAV tones and a startup
script only in the package's private files/fixture directory, never touches
game assets or saves, reads logcat in memory, and force-stops the package
between runs and on exit.

The script plays mono 44.1 kHz, stereo 48 kHz and mono 48 kHz buffers at the
same time, logs A6-STATUS/A6-POS/A6-PAUSE/A6-PAUSED-POS/A6-RESUME-POS/A6-END/
A6-SEEK/A6-SEEK-POS/A6-PARAM/A6-STOP markers, stops and releases every buffer
before exiting. Checks expect three "AAudio open" lines, three "AAudio close"
summaries with submitted>0 and played>0, bounded underruns, increasing reset
generations, one "KRKRWGPU3 quit successfully!" and no fatal/script errors.
"""
import argparse
import io
import math
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys
import time
import wave

ROOT = Path(__file__).resolve().parent
ANIMATION = (ROOT.parent / "render/startup.tjs").read_text(encoding="utf-8")
PACKAGE = "org.tvp.sessiontest"
ACTIVITY = PACKAGE + "/.Probe"
NATIVE_PACKAGE = "org.tvp.nativehost"
NATIVE_ACTIVITY = NATIVE_PACKAGE + "/.NativeEngineActivity"
FATAL = ("FATAL EXCEPTION", "Fatal signal", "ShowException:", "TJS script error",
         "Unhandled exception")

AUDIO_SCRIPT = ANIMATION + """
var a6Stage = 0;
var a6SB1 = new WaveSoundBuffer(probeWindow);
var a6SB2 = new WaveSoundBuffer(probeWindow);
var a6SB3 = new WaveSoundBuffer(probeWindow);
a6SB1.onStatusChanged = function(status) { Debug.message("A6-STATUS tone1 " + status); };
a6SB2.onStatusChanged = function(status) { Debug.message("A6-STATUS tone2 " + status); };
a6SB3.onStatusChanged = function(status) { Debug.message("A6-STATUS tone3 " + status); };
a6SB1.open("tone1.wav");
a6SB2.open("tone2.wav");
a6SB3.open("tone3.wav");
Debug.message("A6-OPEN tone1 status=" + a6SB1.status + " freq=" + a6SB1.frequency
    + " ch=" + a6SB1.channels + " bits=" + a6SB1.bits + " total=" + a6SB1.totalTime);
Debug.message("A6-OPEN tone2 status=" + a6SB2.status + " freq=" + a6SB2.frequency
    + " ch=" + a6SB2.channels + " bits=" + a6SB2.bits + " total=" + a6SB2.totalTime);
Debug.message("A6-OPEN tone3 status=" + a6SB3.status + " freq=" + a6SB3.frequency
    + " ch=" + a6SB3.channels + " bits=" + a6SB3.bits + " total=" + a6SB3.totalTime);
a6SB1.volume = 80000;
a6SB1.pan = 0;
a6SB2.volume = 70000;
a6SB2.pan = -50000;
a6SB3.volume = 100000;
a6SB3.pan = 50000;
Debug.message("A6-PARAM tone1.volume=" + a6SB1.volume + " tone1.pan=" + a6SB1.pan
    + " tone2.volume=" + a6SB2.volume + " tone2.pan=" + a6SB2.pan
    + " tone3.volume=" + a6SB3.volume + " tone3.pan=" + a6SB3.pan);
a6SB1.play();
a6SB2.play();
a6SB3.play();
var a6Start = System.getTickCount();
Debug.message("A6-PLAY");

function a6Pos(name, sb) {
    Debug.message("A6-POS " + name + " pos=" + sb.position + " sample=" + sb.samplePosition
        + " status=" + sb.status);
}
function a6Tick() {
    var elapsed = System.getTickCount() - a6Start;
    if (a6Stage == 0 && elapsed >= 300) {
        a6Stage = 1;
        a6Pos("tone1", a6SB1);
        a6Pos("tone2", a6SB2);
        a6Pos("tone3", a6SB3);
    }
    if (a6Stage == 1 && elapsed >= 700) {
        a6Stage = 2;
        a6SB1.paused = true;
        Debug.message("A6-PAUSE tone1 paused=" + (a6SB1.paused ? "true" : "false"));
    }
    if (a6Stage == 2 && elapsed >= 1000) {
        a6Stage = 3;
        Debug.message("A6-PAUSED-POS1 tone1 pos=" + a6SB1.position
            + " sample=" + a6SB1.samplePosition);
    }
    if (a6Stage == 3 && elapsed >= 1300) {
        a6Stage = 4;
        Debug.message("A6-PAUSED-POS2 tone1 pos=" + a6SB1.position
            + " sample=" + a6SB1.samplePosition);
        a6SB1.paused = false;
        Debug.message("A6-UNPAUSE tone1 paused=" + (a6SB1.paused ? "true" : "false"));
    }
    if (a6Stage == 4 && elapsed >= 1800) {
        a6Stage = 5;
        Debug.message("A6-RESUME-POS tone1 pos=" + a6SB1.position
            + " sample=" + a6SB1.samplePosition);
        Debug.message("A6-END tone2 status=" + a6SB2.status + " pos=" + a6SB2.position
            + " sample=" + a6SB2.samplePosition);
        Debug.message("A6-END tone3 status=" + a6SB3.status + " pos=" + a6SB3.position
            + " sample=" + a6SB3.samplePosition);
    }
    if (a6Stage == 5 && elapsed >= 2050) {
        a6Stage = 6;
        Debug.message("A6-SEEK tone1 beforePos=" + a6SB1.position
            + " beforeSample=" + a6SB1.samplePosition
            + " targetPos=400 targetSample=17640");
        a6SB1.samplePosition = 17640;
    }
    if (a6Stage == 6 && elapsed >= 2450) {
        a6Stage = 7;
        Debug.message("A6-SEEK-POS tone1 pos=" + a6SB1.position
            + " sample=" + a6SB1.samplePosition);
    }
    if (a6Stage == 7 && elapsed >= 2650) {
        a6Stage = 8;
        a6SB1.stop();
        Debug.message("A6-STOP tone1 status=" + a6SB1.status);
    }
    if (a6Stage == 8 && elapsed >= 2800) {
        a6Stage = 9;
        WaveSoundBuffer.freeDirectSound();
        Debug.message("A6-FREED");
        Debug.message("A6-DONE");
        a6Timer.enabled = false;
    }
}
var a6Timer = new Timer(a6Tick, "");
a6Timer.interval = 30;
a6Timer.enabled = true;
"""

OPEN_RE = re.compile(
    r"AAudio open rate=(\d+) channels=(\d+) bursts=(\d+) bufferFrames=(\d+) mode=(\S+)")
CLOSE_RE = re.compile(
    r"AAudio close submitted=(\d+) played=(\d+) underruns=(\d+) "
    r"underrunFrames=(\d+) latencyMs=([0-9.]+)")
RESET_RE = re.compile(r"AAudio reset gen=(\d+)")
OPEN_REQ_RE = re.compile(r"A6-OPEN (\S+) status=(\S+) freq=(\d+) ch=(\d+) bits=(\d+) total=(\d+)")
STATUS_RE = re.compile(r"A6-STATUS (\S+) (\S+)")
POS_RE = re.compile(r"A6-POS (\S+) pos=(-?\d+) sample=(-?\d+) status=(\S+)")
PAUSED_RE = re.compile(r"A6-PAUSED-POS(\d) tone1 pos=(-?\d+) sample=(-?\d+)")
RESUME_RE = re.compile(r"A6-RESUME-POS tone1 pos=(-?\d+) sample=(-?\d+)")
END_RE = re.compile(r"A6-END (\S+) status=(\S+) pos=(-?\d+) sample=(-?\d+)")
SEEK_RE = re.compile(
    r"A6-SEEK tone1 beforePos=(-?\d+) beforeSample=(-?\d+) targetPos=(\d+) targetSample=(\d+)")
SEEK_POS_RE = re.compile(r"A6-SEEK-POS tone1 pos=(-?\d+) sample=(-?\d+)")
PARAM_RE = re.compile(
    r"A6-PARAM tone1\.volume=(\d+) tone1\.pan=(-?\d+) tone2\.volume=(\d+) "
    r"tone2\.pan=(-?\d+) tone3\.volume=(\d+) tone3\.pan=(-?\d+)")
STOP_RE = re.compile(r"A6-STOP tone1 status=(\S+)")
UNPAUSE_RE = re.compile(r"A6-UNPAUSE tone1 paused=(true|false)")
PAUSE_RE = re.compile(r"A6-PAUSE tone1 paused=(true|false)")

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


def make_tone(rate, channels, freq, seconds):
    frames = int(round(rate * seconds))
    buffer = io.BytesIO()
    with wave.open(buffer, "wb") as wav:
        wav.setnchannels(channels)
        wav.setsampwidth(2)
        wav.setframerate(rate)
        chunk = bytearray()
        for i in range(frames):
            sample = int(round(12000 * math.sin(2.0 * math.pi * freq * i / rate)))
            for _ in range(channels):
                chunk += struct.pack("<h", sample)
        wav.writeframes(bytes(chunk))
    return buffer.getvalue()


def write_fixture_bytes(name, data):
    remote = f"files/fixture/{name}"
    command = ["adb", "-s", SERIAL, "shell", "-T",
               shlex.join(["run-as", package(), "sh", "-c", f"cat > {remote}"])]
    try:
        result = subprocess.run(
            command, input=data, capture_output=True, timeout=30
        )
    except FileNotFoundError:
        raise SystemExit("adb not found in PATH") from None
    except subprocess.TimeoutExpired:
        raise SystemExit(f"timed out writing {name}") from None
    if result.returncode != 0:
        raise SystemExit(f"failed to write {name} (exit {result.returncode})")
    size_text = shell("run-as", package(), "wc", "-c", remote, timeout=15)
    parts = size_text.split()
    if not parts or not parts[0].isdigit() or int(parts[0]) != len(data):
        raise SystemExit(f"{name}: size mismatch after upload ({size_text})")


def prepare_fixture():
    shell("run-as", package(), "mkdir", "-p", "files/fixture/savedata", timeout=15)
    write_fixture_bytes("tone1.wav", make_tone(44100, 1, 440.0, 3.0))
    write_fixture_bytes("tone2.wav", make_tone(48000, 2, 880.0, 1.4))
    write_fixture_bytes("tone3.wav", make_tone(48000, 1, 220.0, 1.2))
    shell("run-as", package(), "tee", "files/fixture/startup.tjs", data=AUDIO_SCRIPT,
          timeout=15)


def launch():
    if NATIVE_HOST:
        args = ["am", "start", "-W", "-n", NATIVE_ACTIVITY,
                "--ez", "destroy", "true", "--ei", "destroyDelayMs", "6500"]
    else:
        # Probe extends its destroy timer to 5.5 s only for the dialogs name;
        # the auto-click helper finds no matching UI views in this script.
        args = ["am", "start", "-W", "-n", ACTIVITY,
                "--es", "renderer", RENDERER, "--ez", "array", "false",
                "--es", "test", "dialogs", "--ez", "touch", "false",
                "--ez", "destroy", "true", "--ez", "traceResume", "false"]
    shell(*args, timeout=30)


def wait_pid(timeout=5.0):
    deadline = time.monotonic() + timeout
    while True:
        pid = read_pid()
        if pid:
            return pid
        if time.monotonic() >= deadline:
            return None
        time.sleep(0.05)


def aaudio_lines(logs):
    return [line.strip() for line in logs.splitlines() if "AAudio " in line][:20]


def fail_run(message, logs):
    detail = aaudio_lines(logs)
    if detail:
        print("AAudio log excerpt:", file=sys.stderr)
        for line in detail:
            print("  " + line, file=sys.stderr)
    raise SystemExit(message)


def validate_logs(all_logs, krlogs):
    for marker in FATAL:
        if marker in all_logs:
            fail_run(f"test process reported {marker}", krlogs)
    if all_logs.count("KRKRWGPU3 quit successfully!") != 1:
        raise SystemExit("expected exactly one quit log")
    if all_logs.count("Startup script ended.") != 1:
        raise SystemExit("startup script did not end exactly once")
    for marker in ("AAudio open failed", "AAudio unavailable:", "AAudio error="):
        if marker in krlogs:
            fail_run(f"unexpected {marker}", krlogs)

    opens = OPEN_RE.findall(krlogs)
    if len(opens) != 3:
        fail_run(f"expected 3 AAudio open lines, got {len(opens)}", krlogs)
    parsed_opens = []
    for rate, channels, bursts, buffer_frames, mode in opens:
        values = (int(rate), int(channels), int(bursts), int(buffer_frames))
        if values[0] <= 0 or values[1] not in (1, 2) or values[2] <= 0 or values[3] <= 0:
            fail_run(f"invalid AAudio open line: {rate} {channels} {bursts} {buffer_frames}", krlogs)
        if mode not in ("low_latency", "none", "power_saving", "unknown"):
            fail_run(f"unexpected AAudio performance mode: {mode}", krlogs)
        parsed_opens.append((*values, mode))

    closes = CLOSE_RE.findall(krlogs)
    if len(closes) != 3:
        fail_run(f"expected 3 AAudio close lines, got {len(closes)}", krlogs)
    parsed_closes = []
    total_submitted = total_played = total_underruns = total_underrun_frames = 0
    latencies = []
    for sub_text, played_text, underruns_text, underrun_frames_text, latency_text in closes:
        submitted = int(sub_text)
        played = int(played_text)
        underruns = int(underruns_text)
        underrun_frames = int(underrun_frames_text)
        latency = float(latency_text)
        if submitted <= 0 or played <= 0:
            fail_run(f"close summary has no submitted/played frames: {sub_text} {played_text}",
                     krlogs)
        if played > submitted + 1:
            fail_run(f"played frames exceed submitted: {played} > {submitted}", krlogs)
        allowed = max(4800, submitted // 5)
        if underrun_frames > allowed:
            fail_run(f"underrun frames {underrun_frames} exceed limit {allowed} "
                     f"(submitted {submitted})", krlogs)
        if latency < 0:
            fail_run(f"negative latencyMs {latency}", krlogs)
        parsed_closes.append((submitted, played, underruns, underrun_frames, latency))
        total_submitted += submitted
        total_played += played
        total_underruns += underruns
        total_underrun_frames += underrun_frames
        latencies.append(latency)
    if total_underrun_frames > max(9600, total_submitted // 5):
        fail_run(f"total underrun frames {total_underrun_frames} exceed limit "
                 f"(submitted {total_submitted})", krlogs)

    resets = [int(value) for value in RESET_RE.findall(krlogs)]
    if len(resets) < 2 or max(resets) < 2:
        fail_run(f"expected increasing AAudio reset generations, got {resets}", krlogs)

    open_requests = {name: (status, int(freq), int(ch), int(bits), int(total))
                     for name, status, freq, ch, bits, total in OPEN_REQ_RE.findall(krlogs)}
    if set(open_requests) != {"tone1", "tone2", "tone3"}:
        fail_run(f"missing A6-OPEN entries: {sorted(open_requests)}", krlogs)
    expected_formats = {
        "tone1": (44100, 1, 16, 3000),
        "tone2": (48000, 2, 16, 1400),
        "tone3": (48000, 1, 16, 1200),
    }
    for name, expected in expected_formats.items():
        status, freq, ch, bits, total = open_requests[name]
        if status != "stop" or (freq, ch, bits, total) != expected:
            fail_run(f"{name}: unexpected open properties {open_requests[name]}", krlogs)

    params = PARAM_RE.findall(krlogs)
    if len(params) != 1:
        fail_run(f"expected one A6-PARAM line, got {len(params)}", krlogs)
    volume1, pan1, volume2, pan2, volume3, pan3 = (int(v) for v in params[0])
    if (volume1, pan1, volume2, pan2, volume3, pan3) != (80000, 0, 70000, -50000,
                                                         100000, 50000):
        fail_run(f"unexpected A6-PARAM values: {params[0]}", krlogs)

    statuses = STATUS_RE.findall(krlogs)
    status_counts = {}
    for name, status in statuses:
        status_counts[(name, status)] = status_counts.get((name, status), 0) + 1
    for name in ("tone1", "tone2", "tone3"):
        if status_counts.get((name, "play"), 0) != 1:
            fail_run(f"{name}: expected one play status, got {status_counts}", krlogs)
        if status_counts.get((name, "stop"), 0) < 2:
            fail_run(f"{name}: expected open/natural stop statuses, got {status_counts}", krlogs)

    positions = {}
    for name, pos_text, sample_text, status in POS_RE.findall(krlogs):
        pos = int(pos_text)
        sample = int(sample_text)
        if pos <= 0 or sample <= 0:
            fail_run(f"{name}: non-positive initial position {pos_text}/{sample_text}", krlogs)
        if status != "play":
            fail_run(f"{name}: expected playing status at 250 ms, got {status}", krlogs)
        positions[name] = (pos, sample)
    if set(positions) != {"tone1", "tone2", "tone3"}:
        fail_run(f"missing concurrent A6-POS entries: {sorted(positions)}", krlogs)

    if PAUSE_RE.findall(krlogs) != ["true"] or UNPAUSE_RE.findall(krlogs) != ["false"]:
        fail_run("missing pause/unpause true/false state", krlogs)

    paused = {int(index): (int(pos), int(sample))
              for index, pos, sample in PAUSED_RE.findall(krlogs)}
    if set(paused) != {1, 2}:
        fail_run(f"expected two paused position samples, got {sorted(paused)}", krlogs)
    resume = RESUME_RE.findall(krlogs)
    if len(resume) != 1:
        fail_run(f"expected one resume position sample, got {len(resume)}", krlogs)
    resume_pos, resume_sample = int(resume[0][0]), int(resume[0][1])
    paused_diff = abs(paused[2][1] - paused[1][1])
    if paused_diff > 44100 * 12 // 100:
        fail_run(f"position advanced while paused: {paused[1][1]} -> {paused[2][1]}", krlogs)
    resume_delta = resume_sample - paused[2][1]
    if not (44100 * 15 // 100 <= resume_delta <= 44100 * 9 // 10):
        fail_run(f"unexpected resume advance {paused[2][1]} -> {resume_sample}", krlogs)

    ended = {name: (status, int(pos), int(sample))
             for name, status, pos, sample in END_RE.findall(krlogs)}
    for name in ("tone2", "tone3"):
        if name not in ended or ended[name][0] != "stop":
            fail_run(f"{name}: expected natural end status stop, got {ended.get(name)}", krlogs)

    seek = SEEK_RE.findall(krlogs)
    if len(seek) != 1:
        fail_run(f"expected one seek marker, got {len(seek)}", krlogs)
    before_pos, before_sample, target_pos, target_sample = (int(v) for v in seek[0])
    if (target_pos, target_sample) != (400, 17640):
        fail_run(f"unexpected seek target {target_pos}/{target_sample}", krlogs)
    if before_sample <= target_sample:
        fail_run(f"seek precondition failed: before {before_sample} <= target {target_sample}",
                 krlogs)
    seek_pos = SEEK_POS_RE.findall(krlogs)
    if len(seek_pos) != 1:
        fail_run(f"expected one seek position marker, got {len(seek_pos)}", krlogs)
    after_pos, after_sample = int(seek_pos[0][0]), int(seek_pos[0][1])
    if after_sample < target_sample:
        fail_run(f"seek position {after_sample} below target {target_sample}", krlogs)
    if after_sample >= before_sample:
        fail_run(f"seek did not jump back: before {before_sample} after {after_sample}", krlogs)
    if after_sample - target_sample < 44100 * 15 // 100:
        fail_run(f"seek did not advance from target: {target_sample} -> {after_sample}", krlogs)
    if after_pos < 400:
        fail_run(f"seek position ms below target: {after_pos}", krlogs)

    stop_values = STOP_RE.findall(krlogs)
    if len(stop_values) != 1 or stop_values[0] != "stop":
        fail_run(f"unexpected stop status: {stop_values}", krlogs)
    if krlogs.count("A6-FREED") != 1 or krlogs.count("A6-DONE") != 1:
        fail_run("missing A6-FREED/A6-DONE markers", krlogs)

    return {
        "opens": parsed_opens,
        "closes": parsed_closes,
        "resets": resets,
        "positions": positions,
        "paused": paused,
        "resume": (resume_pos, resume_sample),
        "ended": ended,
        "seek": (before_pos, before_sample, after_pos, after_sample),
        "totals": (total_submitted, total_played, total_underruns, total_underrun_frames),
        "latencies": latencies,
    }


def run_once(index):
    stop_package()
    prepare_fixture()
    adb("logcat", "-c", timeout=15)
    launch()
    pid = wait_pid()
    if not pid:
        raise SystemExit(f"run {index}: {package()} process did not start")
    deadline = time.monotonic() + 25.0
    all_logs = ""
    while True:
        all_logs = shell("logcat", "-d", "--pid=" + pid, timeout=20)
        for marker in FATAL:
            if marker in all_logs:
                fail_run(f"run {index}: test process reported {marker}", all_logs)
        if "KRKRWGPU3 quit successfully!" in all_logs:
            break
        if time.monotonic() >= deadline:
            fail_run(f"run {index}: timeout waiting for quit log", all_logs)
        time.sleep(0.15)
    time.sleep(0.2)
    all_logs = shell("logcat", "-d", "--pid=" + pid, timeout=20)
    krlogs = shell("logcat", "-d", "--pid=" + pid, "-s", "KRKRWGPU3", timeout=20)
    for marker in FATAL:
        if marker in all_logs:
            fail_run(f"run {index}: test process reported {marker}", krlogs)
    result = validate_logs(all_logs, krlogs)

    opens = result["opens"]
    closes = result["closes"]
    latencies = result["latencies"]
    totals = result["totals"]
    print(f"run {index}: opens={len(opens)} channels={[o[1] for o in opens]} "
          f"rates={[o[0] for o in opens]} modes={[o[4] for o in opens]} "
          f"bursts={[o[2] for o in opens]} bufferFrames={[o[3] for o in opens]}",
          flush=True)
    for pos, close in enumerate(closes, 1):
        submitted, played, underruns, underrun_frames, latency = close
        print(f"  stream{pos}: submitted={submitted} played={played} "
              f"underruns={underruns} underrunFrames={underrun_frames} "
              f"latencyMs={latency:.2f}", flush=True)
    print(f"  totals: submitted={totals[0]} played={totals[1]} underruns={totals[2]} "
          f"underrunFrames={totals[3]} latencyMs min={min(latencies):.2f} "
          f"avg={sum(latencies) / len(latencies):.2f} max={max(latencies):.2f} "
          f"resets={result['resets']}", flush=True)
    print(f"  markers: positions={result['positions']} paused={result['paused']} "
          f"resume={result['resume']} seek={result['seek']}", flush=True)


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
    args = parser.parse_args()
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
        run_once(1)
        print("S6 audio checks passed", flush=True)
    finally:
        try:
            stop_package()
        except BaseException as cleanup:
            print(f"cleanup warning: {cleanup}", file=sys.stderr)


if __name__ == "__main__":
    main()
