"""Measure SurfaceFlinger presentation intervals for the isolated TYN test scene."""

import argparse
import math
import shlex
import subprocess
import time

PACKAGE = "com.tyranor.next.krprobe"
SURFACE = f"SurfaceView[{PACKAGE}/com.core.krkrwgpu3.KrkrWgpu3Activity]"


def shell(serial, *args):
    return subprocess.check_output(
        ["adb", "-s", serial, "shell", shlex.join(args)], text=True, timeout=10
    ).strip()


def find_layer(serial, surface=SURFACE):
    layers = shell(serial, "dumpsys", "SurfaceFlinger", "--list").splitlines()
    matches = []
    for line in layers:
        if surface not in line or (surface != "[BBQ] TVP wgpu" and "(BLAST)" not in line):
            continue
        name = line.removeprefix("RequestedLayerState{").split(" parentId=")[0]
        matches.append(name)
    if len(matches) != 1:
        raise SystemExit("Expected one active test SurfaceView. Wait for startup and retry.")
    return matches[0]


def sample(serial, layer):
    lines = shell(serial, "dumpsys", "SurfaceFlinger", "--latency", layer).splitlines()
    times = set()
    for line in lines:
        fields = line.split()
        if len(fields) == 3 and fields[1].isdigit():
            timestamp = int(fields[1])
            if 0 < timestamp < 2**62:
                times.add(timestamp)
    if not times:
        raise SystemExit("No valid presentation timestamps. Check the surface and device support.")
    return times


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--seconds", type=int, default=60)
    parser.add_argument("--wgpu", action="store_true", help="measure the wgpu child layer")
    args = parser.parse_args()
    if args.seconds < 2:
        parser.error("Use at least two seconds")
    measure(args.serial, args.seconds, "[BBQ] TVP wgpu" if args.wgpu else SURFACE)


def measure(serial, seconds, surface=SURFACE):
    layer = find_layer(serial, surface)
    previous = sample(serial, layer)
    start = max(previous)
    frames = set()
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        time.sleep(min(1, max(0, deadline - time.monotonic())))
        current = sample(serial, layer)
        if not previous.intersection(current):
            raise SystemExit("Frame history lost or replaced. Discard this run.")
        frames.update(t for t in current if t > start)
        previous = current
    if find_layer(serial, surface) != layer or len(frames) < 2:
        raise SystemExit("Surface changed or insufficient frames. Discard this run.")
    times = sorted(frames)
    gaps = sorted((b - a) / 1e6 for a, b in zip(times, times[1:]))
    print(f"frames={len(times)}  >100ms={sum(g > 100 for g in gaps)}")
    for percentile in (50, 95, 99, 100):
        index = math.ceil(percentile * len(gaps) / 100) - 1
        print(f"P{percentile}={gaps[index]:.2f}ms")


if __name__ == "__main__":
    main()
