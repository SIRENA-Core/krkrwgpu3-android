"""S6 audio failure checks for WaveSoundBuffer (bad WAV rejected by AAudio).

Runs on the disposable org.tvp.sessiontest host by default (or the group C
org.tvp.nativehost host with --native-host) on an API 29+ arm64 device selected
by ANDROID_SERIAL. Uses only a self-made invalid WAV fixture and a startup
script written to the package's private files/fixture directory, never touches
game assets or saves, reads logcat in memory, and force-stops the package
between runs and on exit. The test package must already be installed (no
install step, same convention as audio.py).

The bad WAV is mono PCM16 at 200000 Hz for 0.3 s: the engine RIFF decoder
accepts the header (it has no upper sample-rate limit), while the AAudio
backend's ValidateWaveFormat rejects SamplesPerSec > 192000, so
TVPCreateSoundBuffer returns nullptr and logs "AAudio open failed: invalid
format ... (unsupported sample rate)". If that fixture ever stopped opening in
the decoder, a 3-channel PCM16 WAV is the fallback (ValidateWaveFormat only
accepts 1/2 channels).

The startup script draws a minimal window, opens the bad WAV, calls play(),
and logs AF-OPEN/AF-PLAY markers; a Timer after about 500 ms logs AF-ALIVE
(proving the script keeps running), calls stop() twice, retries play(),
queries position/samplePosition, exercises setters and freeDirectSound(), and
marks AF-DONE before disabling itself. WaveSoundBuffer.status exposes the
tTVPSoundStatus string ("stop" is ssStop), so checks expect status "stop"
after open/play/replay/stop and position/samplePosition 0. Logs must contain
"AAudio open failed" at least once, exactly one "KRKRWGPU3 quit successfully!"
and "Startup script ended.", and no fatal or TJS script errors.
"""
import argparse
import io
import math
import os
import re
import shlex
import struct
import subprocess
import sys
import time
import wave

PACKAGE = "org.tvp.sessiontest"
ACTIVITY = PACKAGE + "/.Probe"
NATIVE_PACKAGE = "org.tvp.nativehost"
NATIVE_ACTIVITY = NATIVE_PACKAGE + "/.NativeEngineActivity"
FATAL = ("FATAL EXCEPTION", "Fatal signal", "ShowException:", "TJS script error",
         "Unhandled exception")

AUDIO_FAILURE_SCRIPT = """
var afWindow = new Window();
afWindow.setInnerSize(640, 360);
var afLayer = new Layer(afWindow, null);
afLayer.setSize(640, 360);
afLayer.setImageSize(640, 360);
afLayer.fillRect(0, 0, 640, 360, 0x163344);
afLayer.visible = true;
afWindow.visible = true;

var afSB = new WaveSoundBuffer(afWindow);
afSB.onStatusChanged = function(status) { Debug.message("AF-STATUS " + status); };
afSB.open("bad.wav");
Debug.message("AF-OPEN status=" + afSB.status + " freq=" + afSB.frequency
    + " ch=" + afSB.channels + " bits=" + afSB.bits + " total=" + afSB.totalTime);
afSB.play();
Debug.message("AF-PLAY status=" + afSB.status + " pos=" + afSB.position
    + " sample=" + afSB.samplePosition);
var afStart = System.getTickCount();
var afDone = false;
function afTick() {
    if (afDone)
        return;
    var elapsed = System.getTickCount() - afStart;
    if (elapsed < 500)
        return;
    afDone = true;
    Debug.message("AF-ALIVE elapsed=" + elapsed + " status=" + afSB.status
        + " pos=" + afSB.position + " sample=" + afSB.samplePosition);
    afSB.stop();
    Debug.message("AF-STOP1 status=" + afSB.status);
    afSB.stop();
    Debug.message("AF-STOP2 status=" + afSB.status + " pos=" + afSB.position
        + " sample=" + afSB.samplePosition);
    afSB.play();
    Debug.message("AF-REPLAY status=" + afSB.status + " pos=" + afSB.position
        + " sample=" + afSB.samplePosition);
    afSB.volume = 50000;
    afSB.pan = 50000;
    afSB.samplePosition = 44100;
    afSB.position = 100;
    Debug.message("AF-SET status=" + afSB.status + " pos=" + afSB.position
        + " sample=" + afSB.samplePosition);
    WaveSoundBuffer.freeDirectSound();
    Debug.message("AF-DONE status=" + afSB.status + " pos=" + afSB.position
        + " sample=" + afSB.samplePosition);
    afTimer.enabled = false;
}
var afTimer = new Timer(afTick, "");
afTimer.interval = 30;
afTimer.enabled = true;
"""

OPEN_RE = re.compile(
    r"AF-OPEN status=(\S+) freq=(\d+) ch=(\d+) bits=(\d+) total=(\d+)")
PLAY_RE = re.compile(r"AF-PLAY status=(\S+) pos=(-?\d+) sample=(-?\d+)")
STATUS_RE = re.compile(r"AF-STATUS (\S+)")
ALIVE_RE = re.compile(r"AF-ALIVE elapsed=(\d+) status=(\S+) pos=(-?\d+) sample=(-?\d+)")
STOP1_RE = re.compile(r"AF-STOP1 status=(\S+)")
STOP2_RE = re.compile(r"AF-STOP2 status=(\S+) pos=(-?\d+) sample=(-?\d+)")
REPLAY_RE = re.compile(r"AF-REPLAY status=(\S+) pos=(-?\d+) sample=(-?\d+)")
SET_RE = re.compile(r"AF-SET status=(\S+) pos=(-?\d+) sample=(-?\d+)")
DONE_RE = re.compile(r"AF-DONE status=(\S+) pos=(-?\d+) sample=(-?\d+)")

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


def make_bad_wave():
    # 200000 Hz mono PCM16 for 0.3 s: accepted by the engine RIFF decoder,
    # rejected by AAudio ValidateWaveFormat (SamplesPerSec > 192000). The
    # decoder header still yields 60000 total samples, so totalTime is 300 ms.
    rate = 200000
    frames = int(round(rate * 0.3))
    buffer = io.BytesIO()
    with wave.open(buffer, "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(rate)
        chunk = bytearray()
        for i in range(frames):
            sample = int(round(12000 * math.sin(2.0 * math.pi * 440.0 * i / rate)))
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
    write_fixture_bytes("bad.wav", make_bad_wave())
    shell("run-as", package(), "tee", "files/fixture/startup.tjs", data=AUDIO_FAILURE_SCRIPT,
          timeout=15)


def launch():
    if NATIVE_HOST:
        args = ["am", "start", "-W", "-n", NATIVE_ACTIVITY,
                "--ez", "destroy", "true", "--ei", "destroyDelayMs", "4000"]
    else:
        # Unknown test name keeps Probe's default 2.5 s destroy timer; the
        # script finishes its delayed timer at about 0.5 s.
        args = ["am", "start", "-W", "-n", ACTIVITY,
                "--es", "renderer", RENDERER, "--ez", "array", "false",
                "--es", "test", "audiofailure", "--ez", "touch", "false",
                "--ez", "destroy", "true", "--ez", "traceResume", "false",
                "--ei", "destroyDelayMs", "4000"]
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


def expect_marker(pattern, logs, name):
    matches = pattern.findall(logs)
    if len(matches) != 1:
        fail_run(f"expected one {name} marker, got {len(matches)}", logs)
    return matches[0]


def expect_stopped_zero(match, logs, name):
    status, pos_text, sample_text = match
    if status != "stop" or int(pos_text) != 0 or int(sample_text) != 0:
        fail_run(f"{name}: expected stopped zero position, got status={status} "
                 f"pos={pos_text} sample={sample_text}", logs)


def validate_logs(all_logs, krlogs):
    for marker in FATAL:
        if marker in all_logs or marker in krlogs:
            fail_run(f"test process reported {marker}", krlogs)
    if all_logs.count("KRKRWGPU3 quit successfully!") != 1:
        fail_run("expected exactly one quit log", krlogs)
    if all_logs.count("Startup script ended.") != 1:
        fail_run("startup script did not end exactly once", krlogs)
    failures = krlogs.count("AAudio open failed")
    if failures < 1:
        fail_run("missing AAudio open failed log", krlogs)
    if "AAudio open rate=" in krlogs:
        fail_run("unexpected successful AAudio open for bad WAV", krlogs)

    open_status, freq, channels, bits, total = expect_marker(OPEN_RE, krlogs, "AF-OPEN")
    if (open_status, int(freq), int(channels), int(bits), int(total)) != (
            "stop", 200000, 1, 16, 300):
        fail_run(f"unexpected AF-OPEN values: {open_status} {freq} {channels} "
                 f"{bits} {total}", krlogs)
    play_match = expect_marker(PLAY_RE, krlogs, "AF-PLAY")
    expect_stopped_zero(play_match, krlogs, "AF-PLAY")

    statuses = STATUS_RE.findall(krlogs)
    if not statuses or any(value != "stop" for value in statuses):
        fail_run(f"unexpected AF-STATUS events: {statuses}", krlogs)

    alive_match = expect_marker(ALIVE_RE, krlogs, "AF-ALIVE")
    expect_stopped_zero(alive_match[1:], krlogs, "AF-ALIVE")
    if int(alive_match[0]) < 400:
        fail_run(f"unexpected AF-ALIVE timing: {alive_match[0]}", krlogs)
    stop1 = expect_marker(STOP1_RE, krlogs, "AF-STOP1")
    if stop1 != "stop":
        fail_run(f"AF-STOP1: unexpected status {stop1}", krlogs)
    expect_stopped_zero(expect_marker(STOP2_RE, krlogs, "AF-STOP2"), krlogs, "AF-STOP2")
    expect_stopped_zero(expect_marker(REPLAY_RE, krlogs, "AF-REPLAY"), krlogs, "AF-REPLAY")
    expect_stopped_zero(expect_marker(SET_RE, krlogs, "AF-SET"), krlogs, "AF-SET")
    expect_stopped_zero(expect_marker(DONE_RE, krlogs, "AF-DONE"), krlogs, "AF-DONE")

    return {
        "open_status": open_status,
        "play_status": play_match[0],
        "alive_elapsed": int(alive_match[0]),
        "aaudio_failures": failures,
        "statuses": statuses,
    }


def run_once(index):
    stop_package()
    prepare_fixture()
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
        if marker in all_logs or marker in krlogs:
            fail_run(f"run {index}: test process reported {marker}", krlogs)
    result = validate_logs(all_logs, krlogs)

    print(f"run {index}: statuses={result['statuses']} "
          f"aliveElapsedMs={result['alive_elapsed']} "
          f"aaudioFailures={result['aaudio_failures']} "
          f"openStatus={result['open_status']} playStatus={result['play_status']}",
          flush=True)
    return result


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
        print("S6 failure checks passed", flush=True)
    finally:
        try:
            stop_package()
        except BaseException as cleanup:
            print(f"cleanup warning: {cleanup}", file=sys.stderr)


if __name__ == "__main__":
    main()
