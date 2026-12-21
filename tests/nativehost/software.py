"""S7 native software output checks for the standalone Android native host.

Runs the same self-made scene on the group D software-only build (explicit
-render=software) and on the group C injected-startup-failure build (wgpu
surface open fails before startup, engine closes swapchain and falls back to
native software output). Only the disposable org.tvp.nativehost package is
touched; TJS scripts live in its private files/fixture directory and no
commercial assets or saves are read.

Checks colors, orientation, transparency (alpha-blended child layer), black
letterbox bars, touch coordinate snapshot, Home/resume in the same process and
clean exit.
"""
import re
import sys
import time

from check import (
    ACTIVITY,
    ANIMATION,
    PACKAGE,
    adb_cmd,
    assert_clean,
    assert_once,
    capture,
    count_of,
    foreground,
    logs_for,
    prepare_script,
    shell,
    start,
    stop,
    wait_log,
    wait_pid,
    wait_quit,
)

SOFTWARE_SCENE = ANIMATION + """
probeTimer.enabled = false;
probeLayer.fillRect(0, 0, 640, 360, 0x163344);
probeLayer.fillRect(0, 0, 160, 90, 0xe73b40);
probeLayer.fillRect(480, 270, 160, 90, 0x2876db);
var probeAlpha = new Layer(probeWindow, probeLayer);
probeAlpha.setSize(640, 360);
probeAlpha.setImageSize(640, 360);
probeAlpha.fillRect(240, 120, 160, 120, 0x80ffffff);
probeAlpha.visible = true;
probeWindow.onMouseDown = function(x, y, button, shift) {
    Debug.message("S7-HIT " + x + "," + y + "," + button);
};
Debug.message("S7-BOOT");
"""

HIT_RE = re.compile(r"S7-HIT (-?\d+),(-?\d+),(-?\d+)")
OUTPUT_RE = re.compile(
    r"Software output window=(\d+)x(\d+) buffer=(\d+)x(\d+) stride=(\d+) format=(\d+)")


def pixel(frame, w, h, offset, x, y):
    pos = offset + 4 * (y * w + x)
    return tuple(frame[pos:pos + 3])


def sample_game(frame, w, h, offset, gx, gy, expected, tolerance=6):
    scale = min(w / 640.0, h / 360.0)
    px = int(round(w / 2 + (gx - 320) * scale))
    py = int(round(h / 2 + (gy - 180) * scale))
    got = pixel(frame, w, h, offset, px, py)
    if any(abs(a - b) > tolerance for a, b in zip(got, expected)):
        raise SystemExit(f"game pixel {gx},{gy}: got {got}, expected {expected}")


def assert_no_sdl_maps(pid):
    maps = shell("run-as", PACKAGE, "cat", f"/proc/{pid}/maps")
    if "libSDL" in maps:
        raise SystemExit("process maps contain an SDL library")
    if "libkrkrwgpu3.so" not in maps:
        raise SystemExit("process maps do not contain libkrkrwgpu3.so")


def check_frame(logs, alpha_expected):
    if not foreground():
        raise SystemExit("test activity is not foreground")
    frame, w, h, offset = capture()
    sample_game(frame, w, h, offset, 80, 45, (231, 59, 64))
    sample_game(frame, w, h, offset, 560, 315, (40, 118, 219))
    sample_game(frame, w, h, offset, 320, 45, (22, 51, 68))
    sample_game(frame, w, h, offset, 320, 180, alpha_expected, tolerance=12)
    # Black letterbox bars wherever the 16:9 game area does not fill the buffer.
    scale = min(w / 640.0, h / 360.0)
    game_w = int(round(640 * scale))
    game_h = int(round(360 * scale))
    left = (w - game_w) // 2
    top = (h - game_h) // 2
    black = (0, 0, 0)
    if top > 4:
        for y in (1, max(2, top // 2)):
            got = pixel(frame, w, h, offset, w // 2, y)
            if any(abs(a - b) > 5 for a, b in zip(got, black)):
                raise SystemExit(f"top bar not black at y={y}: {got}")
            got = pixel(frame, w, h, offset, w // 2, h - 1 - y)
            if any(abs(a - b) > 5 for a, b in zip(got, black)):
                raise SystemExit(f"bottom bar not black at y={h - 1 - y}: {got}")
    if left > 4:
        for x in (1, max(2, left // 2)):
            got = pixel(frame, w, h, offset, x, h // 2)
            if any(abs(a - b) > 5 for a, b in zip(got, black)):
                raise SystemExit(f"left bar not black at x={x}: {got}")
            got = pixel(frame, w, h, offset, w - 1 - x, h // 2)
            if any(abs(a - b) > 5 for a, b in zip(got, black)):
                raise SystemExit(f"right bar not black at x={w - 1 - x}: {got}")
    return frame, w, h, offset, scale


def tap_game(w, h, gx, gy):
    scale = min(w / 640.0, h / 360.0)
    px = int(round(w / 2 + (gx - 320) * scale))
    py = int(round(h / 2 + (gy - 180) * scale))
    shell("input", "tap", str(px), str(py))


def main():
    if len(sys.argv) != 3 or sys.argv[1] != "--isolated" or sys.argv[2] not in (
            "--explicit-software", "--fallback-inject"):
        raise SystemExit(
            "usage: software.py --isolated (--explicit-software|--fallback-inject)")
    explicit = sys.argv[2] == "--explicit-software"
    stop()
    try:
        adb_cmd(["logcat", "-c"], timeout=10)
    except Exception:
        pass
    prepare_script(SOFTWARE_SCENE)
    if explicit:
        start("--esa", "rawargs", "@fixture,-render=software,-savedir=@savedata")
    else:
        start()
    pid = wait_pid(15)
    for marker in ("KR software ready: native", "Render backend initialized: software",
                   "Startup script ended.", "KR software submitted generation 1",
                   "S7-BOOT"):
        wait_log(pid, marker, 20)
    time.sleep(0.4)
    logs = logs_for(pid)
    if explicit:
        assert_once(logs, "Render selection: requested=software effective=software", "explicit")
        if "wgpu unavailable before startup" in logs or "KR wgpu ready:" in logs:
            raise SystemExit("explicit software unexpectedly used wgpu")
    else:
        if "wgpu unavailable before startup, falling back to software: surface open failed" not in logs:
            raise SystemExit("missing injected wgpu startup fallback log")
        if "KR wgpu ready:" in logs:
            raise SystemExit("fallback unexpectedly reported wgpu ready")
        if logs.find("falling back to software") > logs.find("SoftwareOutput attach"):
            raise SystemExit("software surface was not delivered after swapchain close")
    if "SoftwareOutput attach" not in logs:
        raise SystemExit("missing SoftwareOutput attach log")
    outputs = [tuple(int(v) for v in item) for item in OUTPUT_RE.findall(logs)]
    if not outputs:
        raise SystemExit("missing Software output window log")
    for req_w, req_h, buf_w, buf_h, stride, fmt in outputs:
        if req_w <= 0 or req_h <= 0 or buf_w <= 0 or buf_h <= 0 or stride < buf_w:
            raise SystemExit(f"invalid Software output window line: "
                             f"{req_w}x{req_h} buffer {buf_w}x{buf_h} stride {stride} fmt {fmt}")
        if fmt not in (1, 2, 4):
            raise SystemExit(f"unexpected software output format {fmt}")
    alpha_expected = (139, 153, 162)
    frame, w, h, offset, _scale = check_frame(logs, alpha_expected)
    assert_no_sdl_maps(pid)
    # Two game corners through the software coordinate snapshot.
    for gx, gy in ((40, 30), (600, 330)):
        tap_game(w, h, gx, gy)
        time.sleep(0.35)
    deadline = time.monotonic() + 10
    hits = []
    while time.monotonic() < deadline:
        hits = [(int(x), int(y), int(b)) for x, y, b in HIT_RE.findall(logs_for(pid))]
        if len(hits) >= 2:
            break
        time.sleep(0.2)
    if len(hits) != 2:
        raise SystemExit(f"expected two touch hits, got {hits}")
    for (x, y, button), (gx, gy) in zip(hits, ((40, 30), (600, 330))):
        if abs(x - gx) > 3 or abs(y - gy) > 3 or button != 0:
            raise SystemExit(f"unexpected touch hit {(x, y, button)} for {(gx, gy)}")
    # Home + resume: same process, same startup script, surface re-delivered.
    shell("input", "keyevent", "KEYCODE_HOME")
    time.sleep(1.2)
    shell("am", "start", "-W", "--activity-single-top", "-n", ACTIVITY)
    deadline = time.monotonic() + 12
    resumed = False
    while time.monotonic() < deadline:
        logs = logs_for(pid)
        if re.search(r"KR software submitted generation [2-9]\b", logs):
            resumed = True
            break
        time.sleep(0.2)
    if not resumed:
        raise SystemExit("software output did not present a new generation after resume")
    time.sleep(0.5)
    if shell("pidof", PACKAGE).split()[:1] != [pid]:
        raise SystemExit("process changed across resume")
    logs = logs_for(pid)
    assert_once(logs, "Startup script ended.", "resume")
    assert_once(logs, "S7-BOOT", "resume")
    frame, w, h, offset, _scale = check_frame(logs, alpha_expected)
    assert_no_sdl_maps(pid)
    # The coordinate snapshot survives the new software surface generation.
    tap_game(w, h, 80, 60)
    deadline = time.monotonic() + 8
    hits = []
    while time.monotonic() < deadline:
        hits = [(int(x), int(y), int(b)) for x, y, b in HIT_RE.findall(logs_for(pid))]
        if len(hits) >= 3:
            break
        time.sleep(0.2)
    if len(hits) != 3 or abs(hits[2][0] - 80) > 3 or abs(hits[2][1] - 60) > 3 \
            or hits[2][2] != 0:
        raise SystemExit(f"touch after resume did not preserve coordinates: {hits}")
    # BACK finishes the Activity and the engine exits once.
    shell("input", "keyevent", "KEYCODE_BACK")
    logs = wait_quit(pid, 20)
    assert_once(logs, "KRKRWGPU3 quit successfully!", "software")
    assert_once(logs, "Startup script ended.", "software")
    if "KR wgpu ready:" in logs and explicit:
        raise SystemExit("explicit software logged wgpu ready")
    assert_clean(logs, "software")
    print("software-output", "explicit" if explicit else "fallback", "ok", flush=True)


if __name__ == "__main__":
    try:
        main()
    finally:
        try:
            stop()
        except Exception:
            pass
