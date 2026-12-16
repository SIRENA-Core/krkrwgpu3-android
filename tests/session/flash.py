"""Inspect decoded display frames in memory during isolated game resume."""
import argparse
import subprocess
import time
from concurrent.futures import ThreadPoolExecutor

from check import PACKAGE, shell
from resume import foreground


def restore():
    time.sleep(1)
    shell("am", "start", "-W", "--activity-single-top", "-n", PACKAGE + "/.Probe")


def capture():
    # Raw H.264 does not preserve reliable per-frame presentation times.
    # Report counts, never infer a duration from nominal video FPS.
    with ThreadPoolExecutor(1) as executor, subprocess.Popen(
        ["adb", "exec-out", "screenrecord", "--size", "640x400", "--time-limit", "5",
         "--output-format=h264", "-"], stdout=subprocess.PIPE
    ) as recorder:
        resumed = executor.submit(restore)
        data = subprocess.check_output(
            ["ffmpeg", "-v", "error", "-f", "h264", "-i", "pipe:0", "-vf",
             "scale=64:40:flags=area,format=gray", "-f", "rawvideo", "pipe:1"],
            stdin=recorder.stdout, timeout=12)
        resumed.result()
        if recorder.wait(timeout=3) or len(data) % 2560 or len(data) < 2560 * 20:
            raise SystemExit("unusable screenrecord stream")
    means, black, center = [], [], []
    for offset in range(0, len(data), 2560):
        frame = data[offset:offset + 2560]
        roi = b"".join(frame[y*64+16:y*64+48] for y in range(10, 30))
        if sum(v <= 8 for v in frame) >= 0.98 * len(frame):
            black.append(len(means))
        if sum(v <= 8 for v in roi) >= 0.98 * len(roi):
            center.append(len(means))
        means.append(round(sum(frame) / len(frame), 1))
    print(f"frames={len(means)} minY={min(means)} endY={means[-1]} "
          f"black={len(black)} center={len(center)} centerSpan={center[:1]}..{center[-1:]}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--isolated", action="store_true", required=True)
    parser.add_argument("--cycles", type=int, default=10)
    args = parser.parse_args()
    if args.cycles < 1:
        parser.error("at least one cycle required")
    pid = shell("pidof", PACKAGE)
    if not pid.isdigit():
        raise SystemExit("expected a single test process")
    for _ in range(args.cycles):
        if foreground():
            shell("input", "keyevent", "KEYCODE_HOME")
            time.sleep(1.2)
        if foreground():
            raise SystemExit("expected the test activity to be paused")
        before = shell("logcat", "-d", "--pid=" + pid, "-s", "SDL")
        if before.count("surfaceDestroyed()") != before.count("surfaceCreated()") or not (
                "surfaceDestroyed()" in before):
            raise SystemExit("expected a destroyed test surface")
        capture()
        after = shell("logcat", "-d", "--pid=" + pid, "-s", "SDL")
        if (not foreground() or shell("pidof", PACKAGE) != pid or
                after.count("surfaceCreated()") != before.count("surfaceCreated()") + 1 or
                after.count("surfaceDestroyed()") != before.count("surfaceDestroyed()")):
            raise SystemExit("discard run: expected one recreation in the original process")


if __name__ == "__main__":
    main()
