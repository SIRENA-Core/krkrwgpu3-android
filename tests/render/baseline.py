"""Run the R0 animation on an idle test device with the isolated probe installed."""

import argparse
import hashlib
from pathlib import Path
import re
import statistics
import subprocess
import sys
import time

from frame_intervals import PACKAGE, shell

HERE = Path(__file__).resolve().parent
KERNEL = "files/engine_runtime/krkrwgpu3/libkrkrwgpu3.so"
SCENE = "files/fixture/startup.tjs"
GROUPS = {
    "A": ("opengl", []),
    "B": ("vulkan", ["--ez", "vk", "true"]),
    "G": ("software", ["--ez", "sw", "true"]),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--kernel-sha256", required=True)
    args = parser.parse_args()

    def device(*command):
        return shell(args.serial, *command)

    def verify(path, expected):
        result = device("run-as", PACKAGE, "sha256sum", path)
        if not result.startswith(expected + " "):
            raise SystemExit(f"Wrong identity for {path}")

    if not re.fullmatch("[0-9a-f]{64}", args.kernel_sha256):
        parser.error("Expected a lowercase SHA-256")
    verify(SCENE, hashlib.sha256((HERE / "startup.tjs").read_bytes()).hexdigest())
    samples = {group: [] for group in GROUPS}
    for run in range(3):
        for group, (backend, extras) in GROUPS.items():
            device("am", "force-stop", PACKAGE)
            try:
                device("am", "start", "-W", "-n", PACKAGE + "/probe.RenderTest", *extras)
                # Initial runtime extraction can outlast a fixed warm-up delay.
                deadline = time.monotonic() + 30
                while time.monotonic() < deadline:
                    try:
                        pid = device("pidof", PACKAGE + ":krkrwgpu3")
                    except subprocess.CalledProcessError as error:
                        if error.returncode != 1:
                            raise
                        time.sleep(0.5)
                        continue
                    if not pid.isdigit():
                        raise SystemExit("Ambiguous isolated engine process")
                    logs = device("logcat", "-d", "--pid=" + pid, "-s", "KRKRWGPU3", "SDL/APP")
                    if "Render backend initialized: " + backend in logs:
                        break
                    time.sleep(0.5)
                else:
                    raise SystemExit(f"Unverified backend for {group}, discard run")
                verify(KERNEL, args.kernel_sha256)
                time.sleep(6)
                if group == "B" and "KR Vulkan ready: driver=vulkan filter=direct" not in logs:
                    raise SystemExit("Vulkan direct output not confirmed")
                if group == "G":
                    driver = re.search(r"SWRender Backend: (\S+)", logs)
                    if not driver:
                        raise SystemExit("Missing SDL presenter")
                    print("SDL presenter", driver[1])
                print(group, run + 1, backend, flush=True)
                result = subprocess.check_output(
                    [sys.executable, str(HERE / "frame_intervals.py"),
                     "--serial", args.serial, "--seconds", "60"], text=True)
                if device("pidof", PACKAGE + ":krkrwgpu3") != pid:
                    raise SystemExit("Process changed, discard run")
                print(result.strip(), flush=True)
                samples[group].append(float(re.search(r"P95=([0-9.]+)ms", result)[1]))
            finally:
                device("am", "force-stop", PACKAGE)
    for group, values in samples.items():
        print(group, "median P95", statistics.median(values), "ms")


if __name__ == "__main__":
    main()
