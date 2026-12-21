"""S3 Rust scheduler checks on the disposable session host.

Only writes the test package's private startup.tjs and force-stops the package
at the end. Output is a short summary; failures exit non-zero.
"""
import re
import subprocess
import sys
import time

from check import ANIMATION, PACKAGE, shell

READY = ("KR wgpu ready: Vulkan", "Render backend initialized: wgpu",
         "Startup script ended.", "KR wgpu submitted generation 1")
FATAL = ("FATAL EXCEPTION", "Fatal signal", "ShowException:")
KRSCHED = re.compile(
    r"KRSched rounds=(\d+) presents=(\d+) retries=(\d+) advance_us=(\d+) "
    r"queue_us=(\d+) reason=([A-Za-z]+) wait_ms=(\d+) next_deadline_ms=(\d+)")

MODAL = ANIMATION + """
var modal = new Window();
modal.setInnerSize(640,360);
Debug.message("S3-MODAL-START");
modal.showModal();
Debug.message("S3-MODAL-STOP");
"""


def check_fatal(logs):
    for marker in FATAL:
        if marker in logs:
            raise SystemExit("test process reported " + marker)


def prepare(scene):
    shell("am", "force-stop", PACKAGE)
    shell("run-as", PACKAGE, "mkdir", "-p", "files/fixture/savedata")
    shell("run-as", PACKAGE, "tee", "files/fixture/startup.tjs", data=scene)


def start(name, renderer="wgpu", destroy=False, wait_start=True):
    args = ["am", "start"]
    if wait_start:
        args.append("-W")
    args += ["-n", PACKAGE + "/.Probe", "--es", "renderer", renderer,
             "--es", "test", name, "--ez", "array", "false", "--ez", "touch", "false",
             "--ez", "destroy", "true" if destroy else "false",
             "--ez", "traceResume", "false"]
    shell(*args)
    deadline = time.monotonic() + 3.0
    while True:
        try:
            pid = shell("pidof", PACKAGE)
        except subprocess.CalledProcessError:
            pid = ""
        if pid.isdigit():
            return pid
        if time.monotonic() >= deadline:
            raise SystemExit(f"{name}: missing test process")
        time.sleep(0.05)


def logs_for(pid):
    return shell("logcat", "-d", "--pid=" + pid)


def wait_markers(pid, markers, timeout=15.0):
    deadline = time.monotonic() + timeout
    while True:
        logs = logs_for(pid)
        check_fatal(logs)
        counts = {marker: logs.count(marker) for marker in markers}
        if all(count == 1 for count in counts.values()):
            return logs
        if any(count > 1 for count in counts.values()):
            raise SystemExit("duplicate log markers: " + str(counts))
        if time.monotonic() >= deadline:
            raise SystemExit("timeout waiting for markers: " + str(counts))
        time.sleep(0.1)


def parse_krsched(logs):
    entries = []
    for line in logs.splitlines():
        if "KRSched " not in line:
            continue
        match = KRSCHED.search(line)
        if not match:
            raise SystemExit("unexpected KRSched line: " + line.strip())
        entries.append((
            int(match.group(1)),
            int(match.group(2)),
            int(match.group(3)),
            int(match.group(4)),
            int(match.group(5)),
            match.group(6),
            int(match.group(7)),
            int(match.group(8)),
        ))
    return entries


def check_scheduler_loop():
    prepare(ANIMATION)
    pid = start("sched-animation")
    wait_markers(pid, READY)
    deadline = time.monotonic() + 8.0
    while True:
        logs = logs_for(pid)
        check_fatal(logs)
        entries = parse_krsched(logs)
        if len(entries) >= 2:
            break
        if time.monotonic() >= deadline:
            raise SystemExit(f"scheduler: expected >=2 KRSched lines, got {len(entries)}")
        time.sleep(0.1)
    first, last = entries[0], entries[-1]
    if last[0] <= first[0] or last[1] <= first[1] or last[1] <= 0:
        raise SystemExit("scheduler: rounds/presents did not grow")
    if max(entry[3] for entry in entries) <= 0:
        raise SystemExit("scheduler: advance_us never observed")
    if max(entry[7] for entry in entries) <= 0:
        raise SystemExit("scheduler: next_deadline_ms never observed")
    print("scheduler-loop ok", flush=True)

    before_count = len(entries)
    before_rounds = max(entry[0] for entry in entries)
    shell("input", "keyevent", "KEYCODE_HOME")
    time.sleep(1.2)
    shell("am", "start", "-W", "--activity-single-top", "-n", PACKAGE + "/.Probe")
    time.sleep(1.0)
    if shell("pidof", PACKAGE) != pid:
        raise SystemExit("resume: process changed")
    deadline = time.monotonic() + 6.0
    while True:
        logs = logs_for(pid)
        check_fatal(logs)
        if logs.count("Startup script ended.") != 1:
            raise SystemExit("resume: startup script did not run exactly once")
        generation = len(re.findall(r"KR wgpu submitted generation 2(?!\d)", logs))
        if generation > 1:
            raise SystemExit("resume: duplicate generation 2 log")
        if generation == 1:
            entries = parse_krsched(logs)
            if len(entries) > before_count and max(entry[0] for entry in entries) > before_rounds:
                break
        if time.monotonic() >= deadline:
            raise SystemExit("resume: missing generation 2 or continued KRSched lines")
        time.sleep(0.1)
    print("scheduler-resume ok", flush=True)


def check_background_stop():
    prepare(ANIMATION)
    pid = start("sched-background", destroy=True, wait_start=False)
    wait_markers(pid, READY)
    shell("input", "keyevent", "KEYCODE_HOME")
    time.sleep(4.0)
    logs = logs_for(pid)
    check_fatal(logs)
    for marker in ("onPause()", "onDestroy()", "KRKRWGPU3 quit successfully!"):
        count = logs.count(marker)
        if count != 1:
            raise SystemExit(f"background-stop: expected one {marker}, got {count}")
    print("scheduler-background-stop ok", flush=True)


def check_modal_stop():
    prepare(MODAL)
    pid = start("sched-modal", destroy=True)
    markers = ("S3-MODAL-START", "S3-MODAL-STOP", "onDestroy()", "KRKRWGPU3 quit successfully!")
    deadline = time.monotonic() + 12.0
    while True:
        logs = logs_for(pid)
        check_fatal(logs)
        counts = {marker: logs.count(marker) for marker in markers}
        if all(count == 1 for count in counts.values()):
            break
        if any(count > 1 for count in counts.values()):
            raise SystemExit("modal-stop: duplicate markers " + str(counts))
        if time.monotonic() >= deadline:
            raise SystemExit("modal-stop: missing markers " + str(counts))
        time.sleep(0.1)
    print("scheduler-modal-stop ok", flush=True)


def main():
    if sys.argv[1:] != ["--isolated"]:
        raise SystemExit("requires --isolated")
    try:
        check_scheduler_loop()
        check_background_stop()
        check_modal_stop()
    finally:
        shell("am", "force-stop", PACKAGE)


if __name__ == "__main__":
    main()
