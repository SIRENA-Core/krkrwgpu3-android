"""Aggregate opt-in CPU stage timings and SurfaceFlinger intervals for a steady scene."""
import argparse
import os
from pathlib import Path
import re
import sys

from check import PACKAGE, shell
from resume import foreground

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "render"))
from frame_intervals import measure


def temperature():
    status = shell("dumpsys", "thermalservice").partition("Current temperatures from HAL:")[2]
    cpu = re.search(r"mValue=([\d.]+), mType=0, mName=CPU, mStatus=(\d+)", status)
    return cpu.groups() if cpu else None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=int, default=10)
    args = parser.parse_args()
    pid = shell("pidof", PACKAGE)
    if not pid.isdigit() or not foreground() or args.seconds < 4:
        raise SystemExit("need foreground probe and at least four seconds")
    print("HAL CPU start", temperature())
    start = int(shell("date", "+%s%3N"))
    measure(os.environ["ANDROID_SERIAL"], args.seconds, f"SurfaceView[{PACKAGE}/{PACKAGE}.Probe]")
    end = int(shell("date", "+%s%3N"))
    print("HAL CPU end", temperature())
    if shell("pidof", PACKAGE) != pid or not foreground():
        raise SystemExit("test session changed")
    lines = shell("logcat", "-d", "-v", "epoch", "--pid=" + pid, "-s", "KRScene:I").splitlines()
    rows = []
    for line in lines:
        if "KRScene" not in line or "us=" not in line:
            continue
        t = float(line.split()[0]) * 1000
        row = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", line)}
        if t <= end and t - row["us"] / 1000 >= start:
            rows.append(row)
    if not rows:
        raise SystemExit("no complete KRScene period")
    sums = {k: sum(r[k] for r in rows) for k in rows[0]}
    print("totals", sums)
    print("ms/present", {k: round(sums[k] / 1000 / sums["frames"], 3) for k in
                         ("run", "compose", "cpu", "upload", "mirror", "begin", "draw", "present", "mesh")})


if __name__ == "__main__":
    main()
