"""S4 checks for the standalone Android native host (group C, API 29+ arm64).

Installs our own disposable debug APK when needed, writes only self-made TJS
scripts into the test package private directory and never touches game assets.
"""
from pathlib import Path
import os
import re
import shlex
import struct
import subprocess
import sys
import time
import zipfile

PACKAGE = "org.tvp.nativehost"
ACTIVITY = PACKAGE + "/.NativeEngineActivity"
ROOT = Path(__file__).resolve().parent
REPO = ROOT.parent.parent
APK = ROOT / "host/build/outputs/apk/debug/NativeHost-debug.apk"
ANIMATION = (REPO / "tests/render/startup.tjs").read_text()
SERIAL = os.environ.get("ANDROID_SERIAL")


def adb_cmd(args, timeout=60):
    cmd = ["adb"]
    if SERIAL:
        cmd += ["-s", SERIAL]
    return subprocess.check_output(cmd + list(args), timeout=timeout)


def adb(*args, timeout=60):
    return adb_cmd(args, timeout=timeout).decode().strip()


def shell(*args, data=None):
    cmd = ["adb"]
    if SERIAL:
        cmd += ["-s", SERIAL]
    cmd += ["shell", "-T", shlex.join(args)]
    return subprocess.check_output(cmd, input=data, text=True, timeout=25).strip()


def stop():
    shell("am", "force-stop", PACKAGE)


def prepare_script(script):
    shell("run-as", PACKAGE, "mkdir", "-p", "files/fixture/savedata")
    shell("run-as", PACKAGE, "tee", "files/fixture/startup.tjs", data=script)


def start(*extra):
    shell("am", "start", "-W", "-n", ACTIVITY, *extra)


def wait_pid(timeout=12):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        out = shell("pidof", PACKAGE).split()
        if out and out[0].isdigit():
            return out[0]
        time.sleep(0.1)
    raise SystemExit(f"{PACKAGE}: process did not start")


def logs_for(pid):
    return shell("logcat", "-d", "--pid=" + pid)


def wait_log(pid, marker, timeout=15):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        logs = logs_for(pid)
        if marker in logs:
            return logs
        time.sleep(0.15)
    raise SystemExit(f"timeout waiting for log: {marker}")


def count_of(logs, marker):
    return logs.count(marker)


def assert_once(logs, marker, name):
    count = logs.count(marker)
    if count != 1:
        raise SystemExit(f"{name}: expected one {marker}, got {count}")


def assert_clean(logs, name):
    for marker in ("FATAL EXCEPTION", "Fatal signal", "ShowException:", "R2-UNREACHABLE",
                   "SDLActivity", "SDLThread"):
        if marker in logs:
            raise SystemExit(f"{name}: unexpected {marker}")


def foreground():
    top = shell("dumpsys", "activity", "activities")
    return any(PACKAGE in line and "ResumedActivity" in line for line in top.splitlines())


def capture():
    frame = adb_cmd(["exec-out", "screencap"], timeout=8)
    w, h, fmt = struct.unpack_from("<III", frame)
    offset = len(frame) - w * h * 4
    if fmt not in (1, 2) or offset not in (12, 16) or w <= h:
        raise SystemExit("requires landscape raw RGBA/RGBX screencap")
    return frame, w, h, offset


def sample(name):
    if not foreground():
        raise SystemExit(f"{name}: test activity is not in foreground")
    frame, w, h, offset = capture()
    scale = min(w / 640, h / 360)
    for x, y, color in ((80, 45, (231, 59, 64)), (560, 315, (40, 118, 219)),
                        (320, 100, (22, 51, 68))):
        px = int(w / 2 + (x - 320) * scale)
        py = int(h / 2 + (y - 180) * scale)
        pos = offset + 4 * (py * w + px)
        got = tuple(frame[pos:pos + 3])
        if any(abs(a - b) > 5 for a, b in zip(got, color)):
            raise SystemExit(f"{name}: unexpected RGB at {x},{y}: {got}")


def wait_quit(pid, timeout=15):
    return wait_log(pid, "KRKRWGPU3 quit successfully!", timeout)


def check_apk_dex():
    if not APK.is_file():
        raise SystemExit(f"missing APK: {APK} (build tests/nativehost/host first)")
    with zipfile.ZipFile(APK) as archive:
        dex_names = [name for name in archive.namelist()
                     if name.startswith("classes") and name.endswith(".dex")]
        if not dex_names:
            raise SystemExit("APK has no classes*.dex")
        for name in dex_names:
            data = archive.read(name)
            for needle in (b"Lorg/libsdl3/", b"SDLActivity", b"SDLThread"):
                if needle in data:
                    raise SystemExit(f"APK {name} unexpectedly contains {needle!r}")

    # The host Java source must only refer to org.tvp.wgpu, never SDL Java.
    java = (ROOT / "host/src/main/java/org/tvp/nativehost/NativeEngineActivity.java").read_text()
    for needle in ("SDLActivity", "SDLThread", "org.libsdl3", "SDLLib",
                   'loadLibrary("SDL3")'):
        if needle in java:
            raise SystemExit(f"Java host source unexpectedly references {needle}")


def parse_elf_dynamic(data):
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        raise SystemExit("libkrkrwgpu3.so is not a 64-bit little-endian ELF")
    e_shoff = struct.unpack_from("<Q", data, 40)[0]
    e_shentsize, e_shnum = struct.unpack_from("<HH", data, 58)
    sections = []
    for index in range(e_shnum):
        off = e_shoff + index * e_shentsize
        sh_type = struct.unpack_from("<I", data, off + 4)[0]
        sh_offset, sh_size = struct.unpack_from("<QQ", data, off + 24)
        sh_link = struct.unpack_from("<I", data, off + 40)[0]
        sections.append((sh_type, sh_offset, sh_size, sh_link))

    def read_name(base, offset):
        end = data.find(b"\0", base + offset)
        if end < 0:
            end = len(data)
        return data[base + offset:end].decode("utf-8", "replace")

    needed = []
    symbols = []
    for sh_type, sh_offset, sh_size, sh_link in sections:
        if sh_type == 6 and sh_link < len(sections):  # SHT_DYNAMIC
            str_base = sections[sh_link][1]
            for pos in range(sh_offset, sh_offset + sh_size, 16):
                tag, value = struct.unpack_from("<qQ", data, pos)
                if tag == 0:
                    break
                if tag == 1:  # DT_NEEDED
                    needed.append(read_name(str_base, value))
        elif sh_type == 11 and sh_link < len(sections):  # SHT_DYNSYM
            str_base = sections[sh_link][1]
            for pos in range(sh_offset, sh_offset + sh_size, 24):
                name_offset = struct.unpack_from("<I", data, pos)[0]
                if name_offset:
                    symbols.append(read_name(str_base, name_offset))
    return needed, symbols


def check_apk_libs():
    if not APK.is_file():
        raise SystemExit(f"missing APK: {APK} (build tests/nativehost/host first)")
    with zipfile.ZipFile(APK) as archive:
        libs = sorted(name for name in archive.namelist() if name.startswith("lib/"))
        if libs != ["lib/arm64-v8a/libkrkrwgpu3.so"]:
            raise SystemExit(f"APK libraries unexpected: {libs}")
        data = archive.read("lib/arm64-v8a/libkrkrwgpu3.so")
    needed, symbols = parse_elf_dynamic(data)
    sdl_needed = [name for name in needed if "SDL" in name]
    if sdl_needed:
        raise SystemExit(f"libkrkrwgpu3.so has SDL NEEDED entries: {sdl_needed}")
    sdl_symbols = sorted({name for name in symbols if name.startswith("SDL_")})
    if sdl_symbols:
        raise SystemExit(f"libkrkrwgpu3.so imports SDL symbols: {sdl_symbols[:8]}")


READY = ("Selected Render: wgpu", "Render backend initialized: wgpu",
         "KR wgpu ready: Vulkan", "Startup script ended.",
         "KR wgpu submitted generation 1")
HIT_RE = re.compile(r"S4-HIT (-?\d+),(-?\d+),(-?\d+)")
FINISH_RE = re.compile(r"finish request=(\d+) kind=(\d+) code=(-?\d+)")


def wait_foreground(name, timeout=8):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if foreground():
            return
        time.sleep(0.15)
    raise SystemExit(f"{name}: activity is not foreground")


def case_cold_start():
    name = "cold-start"
    stop()
    prepare_script(ANIMATION + '\nDebug.message("S4-BOOT");\n')
    start("--ez", "destroy", "true", "--ei", "destroyDelayMs", "7000")
    pid = wait_pid()
    for marker in READY + ("S4-BOOT",):
        wait_log(pid, marker, 20)
    wait_foreground(name)
    time.sleep(0.5)
    sample(name)
    maps = shell("run-as", PACKAGE, "cat", f"/proc/{pid}/maps")
    if "libkrkrwgpu3.so" not in maps:
        raise SystemExit("cold-start: libkrkrwgpu3.so not mapped")
    if "libSDL" in maps:
        raise SystemExit("cold-start: residual libSDL library mapped")
    # BACK is translated into a Close event and consumed by the Activity.
    shell("input", "keyevent", "KEYCODE_BACK")
    time.sleep(0.4)
    logs = wait_quit(pid)
    assert_once(logs, "KRKRWGPU3 quit successfully!", name)
    assert_once(logs, "Startup script ended.", name)
    assert_clean(logs, name)
    print(name, "ok", flush=True)


TOUCH_SCRIPT = ANIMATION + """
probeWindow.onMouseDown = function(x, y, button, shift) {
    Debug.message("S4-HIT " + x + "," + y + "," + button);
};
"""


def case_touch():
    name = "touch-corners"
    stop()
    prepare_script(TOUCH_SCRIPT)
    start("--ez", "destroy", "true", "--ei", "destroyDelayMs", "11000")
    pid = wait_pid()
    for marker in READY:
        wait_log(pid, marker, 20)
    wait_foreground(name)
    time.sleep(0.5)
    frame, w, h, _offset = capture()
    del frame
    scale = min(w / 640, h / 360)
    points = [(40, 30), (600, 30), (40, 330), (600, 330)]
    for gx, gy in points:
        px = int(round(w / 2 + (gx - 320) * scale))
        py = int(round(h / 2 + (gy - 180) * scale))
        shell("input", "tap", str(px), str(py))
        time.sleep(0.3)
    deadline = time.monotonic() + 8
    logs = ""
    while time.monotonic() < deadline:
        logs = logs_for(pid)
        if len(HIT_RE.findall(logs)) >= len(points):
            break
        time.sleep(0.2)
    hits = [(int(x), int(y), int(b)) for x, y, b in HIT_RE.findall(logs)]
    if len(hits) != len(points):
        raise SystemExit(f"{name}: unexpected hits {hits}")
    for (x, y, button), (gx, gy) in zip(hits, points):
        if abs(x - gx) > 2 or abs(y - gy) > 2 or button != 0:
            raise SystemExit(f"{name}: unexpected hit {(x, y, button)} for {(gx, gy)}")
    logs = wait_quit(pid, 20)
    assert_once(logs, "KRKRWGPU3 quit successfully!", name)
    assert_clean(logs, name)
    print(name, "ok", flush=True)

    name = "touch-multi-cancel"
    stop()
    prepare_script(TOUCH_SCRIPT)
    start("--es", "autoDrive", "touch2", "--ez", "destroy", "true",
          "--ei", "destroyDelayMs", "6500")
    pid = wait_pid()
    wait_log(pid, "touch2 sequence sent", 15)
    deadline = time.monotonic() + 8
    logs = ""
    while time.monotonic() < deadline:
        logs = logs_for(pid)
        if HIT_RE.findall(logs):
            break
        time.sleep(0.15)
    time.sleep(0.5)
    logs = logs_for(pid)
    hits = [(int(x), int(y), int(b)) for x, y, b in HIT_RE.findall(logs)]
    if len(hits) != 1 or hits[0][2] != 1:
        raise SystemExit(f"{name}: expected one right-button hit, got {hits}")
    if abs(hits[0][0] - 320) > 3 or abs(hits[0][1] - 180) > 3:
        raise SystemExit(f"{name}: unexpected right-button position {hits[0]}")
    logs = wait_quit(pid)
    assert_once(logs, "KRKRWGPU3 quit successfully!", name)
    assert_clean(logs, name)
    print(name, "ok", flush=True)


DIALOGS_SCRIPT = ANIMATION + """
var first = System.inputString("Test", "First", "text");
if (first === "text") Debug.message("R2-CONFIRMED");
var second = System.inputString("Test", "Second", "other");
if (second === void) Debug.message("R2-CANCELLED");
var index = System.inform("Third", "Test", ["Left", "Right"]);
if (index == 1) Debug.message("R2-BUTTON");
"""

MENU_SCRIPT = ANIMATION + """
var parentItem = new MenuItem(global, "Parent");
var leafItem = new MenuItem(global, "Leaf");
function clicked() { Debug.message("R2-CLICK"); }
leafItem.onClick = clicked;
parentItem.add(leafItem);
probeWindow.menu.add(parentItem);
"""


def case_dialogs():
    name = "dialogs"
    stop()
    prepare_script(DIALOGS_SCRIPT)
    start("--es", "autoDrive", "dialogs", "--ez", "destroy", "true",
          "--ei", "destroyDelayMs", "6000")
    pid = wait_pid()
    logs = wait_quit(pid, 20)
    for marker in ("R2-CONFIRMED", "R2-CANCELLED", "R2-BUTTON",
                   "Startup script ended.", "KRKRWGPU3 quit successfully!"):
        assert_once(logs, marker, name)
    finishes = [(int(req), int(kind), int(code))
                for req, kind, code in FINISH_RE.findall(logs)]
    if finishes != [(1, 0, 0), (2, 0, -1), (3, 1, 1)]:
        raise SystemExit(f"{name}: unexpected request finishes {finishes}")
    assert_clean(logs, name)
    print(name, "ok", flush=True)

    name = "submenu"
    stop()
    prepare_script(MENU_SCRIPT)
    start("--es", "autoDrive", "submenu", "--ez", "destroy", "true",
          "--ei", "destroyDelayMs", "6000")
    pid = wait_pid()
    logs = wait_quit(pid, 20)
    assert_once(logs, "R2-CLICK", name)
    assert_once(logs, "Startup script ended.", name)
    assert_once(logs, "KRKRWGPU3 quit successfully!", name)
    menu_finishes = [entry for entry in FINISH_RE.findall(logs) if entry[1] == "2"]
    if len(menu_finishes) != 2:
        raise SystemExit(f"{name}: expected two menu requests, got {menu_finishes}")
    assert_clean(logs, name)
    print(name, "ok", flush=True)


IME_SCRIPT = ANIMATION + """
probeWindow.onKeyPress = function(k) { Debug.message("S4-PRESS " + k); };
probeWindow.onKeyDown = function(k) { Debug.message("S4-KEY " + k); };
probeWindow.onKeyUp = function(k) { Debug.message("S4-KU " + k); };
"""


def case_ime_keys():
    name = "ime"
    stop()
    prepare_script(IME_SCRIPT)
    start("--ez", "imeTest", "true", "--ez", "destroy", "true",
          "--ei", "destroyDelayMs", "6500")
    pid = wait_pid()
    wait_log(pid, "imeTest sequence sent", 15)
    wait_log(pid, "S4-KEY 8", 10)
    time.sleep(0.4)
    logs = logs_for(pid)
    # Debug.message renders onKeyPress character codes as the characters themselves.
    for ch in ("中", "文", "テ", "ス", "ト", "変", "換"):
        if logs.count("S4-PRESS " + ch) != 1:
            raise SystemExit(f"{name}: missing or duplicated S4-PRESS {ch}")
    if len(re.findall(r"S4-KEY 8\b", logs)) != 1:
        raise SystemExit(f"{name}: missing backspace key down")
    if len(re.findall(r"S4-KU 8\b", logs)) != 1:
        raise SystemExit(f"{name}: missing backspace key up")
    logs = wait_quit(pid)
    assert_once(logs, "Startup script ended.", name)
    assert_once(logs, "KRKRWGPU3 quit successfully!", name)
    assert_clean(logs, name)
    print(name, "ok", flush=True)

    name = "hardware-f1"
    stop()
    prepare_script(MENU_SCRIPT)
    start("--es", "autoDrive", "menu", "--ez", "destroy", "true",
          "--ei", "destroyDelayMs", "6500")
    pid = wait_pid()
    wait_log(pid, "Startup script ended.", 20)
    time.sleep(0.4)
    shell("input", "keyevent", "KEYCODE_F1")
    logs = wait_log(pid, "R2-CLICK", 10)
    logs = wait_quit(pid)
    assert_once(logs, "R2-CLICK", name)
    assert_once(logs, "Startup script ended.", name)
    assert_once(logs, "KRKRWGPU3 quit successfully!", name)
    assert_clean(logs, name)
    print(name, "ok", flush=True)


def case_home_resume():
    name = "home-resume"
    stop()
    prepare_script(ANIMATION + "\nprobeTimer.enabled = false;\n")
    start()
    pid = wait_pid()
    for marker in READY:
        wait_log(pid, marker, 20)
    wait_foreground(name)
    time.sleep(0.5)
    sample(name)
    shell("input", "keyevent", "KEYCODE_HOME")
    time.sleep(1.2)
    shell("am", "start", "-W", "--activity-single-top", "-n", ACTIVITY)
    logs = wait_log(pid, "KR wgpu submitted generation 2", 12)
    time.sleep(0.6)
    sample(name + "-resumed")
    logs = logs_for(pid)
    if shell("pidof", PACKAGE).split()[:1] != [pid]:
        raise SystemExit(f"{name}: process changed")
    assert_once(logs, "Startup script ended.", name)
    if len(re.findall(r"KR wgpu submitted generation 2\b", logs)) != 1:
        raise SystemExit(f"{name}: expected exactly one generation 2 present")
    assert_clean(logs, name)
    stop()
    print(name, "ok", flush=True)


def case_modal_and_destroy():
    name = "modal-destroy"
    stop()
    prepare_script(ANIMATION + """
var modal = new Window();
modal.setInnerSize(640, 360);
Debug.message("S4-MODAL-START");
modal.showModal();
Debug.message("S4-MODAL-STOP");
""")
    start("--ez", "destroy", "true", "--ei", "destroyDelayMs", "3500")
    pid = wait_pid()
    logs = wait_quit(pid, 15)
    assert_once(logs, "S4-MODAL-START", name)
    assert_once(logs, "S4-MODAL-STOP", name)
    assert_once(logs, "Startup script ended.", name)
    assert_once(logs, "KRKRWGPU3 quit successfully!", name)
    assert_clean(logs, name)
    print(name, "ok", flush=True)

    name = "dialog-destroy"
    stop()
    prepare_script(ANIMATION + """
var value = System.inputString("Test", "Destroy", "text");
if (value === void) Debug.message("S4-CANCELLED");
""")
    start("--ez", "destroy", "true", "--ei", "destroyDelayMs", "2500")
    pid = wait_pid()
    logs = wait_quit(pid, 15)
    assert_once(logs, "S4-CANCELLED", name)
    assert_once(logs, "Startup script ended.", name)
    assert_once(logs, "KRKRWGPU3 quit successfully!", name)
    finishes = [(int(req), int(kind), int(code))
                for req, kind, code in FINISH_RE.findall(logs)]
    if finishes != [(1, 0, -1)]:
        raise SystemExit(f"{name}: unexpected request finishes {finishes}")
    assert_clean(logs, name)
    print(name, "ok", flush=True)

    name = "delayed-surface"
    stop()
    prepare_script(ANIMATION + '\nDebug.message("S4-BOOT");\n')
    start("--es", "surfaceDelayMs", "1500", "--ez", "destroy", "true",
          "--ei", "destroyDelayMs", "7000")
    pid = wait_pid()
    for marker in READY + ("S4-BOOT",):
        wait_log(pid, marker, 20)
    wait_foreground(name)
    time.sleep(0.5)
    sample(name)
    logs = wait_quit(pid)
    assert_once(logs, "KRKRWGPU3 quit successfully!", name)
    assert_clean(logs, name)
    print(name, "ok", flush=True)


def main():
    if sys.argv[1:] != ["--isolated"]:
        raise SystemExit("requires --isolated")
    check_apk_dex()
    check_apk_libs()
    installed_here = False
    if not shell("pm", "list", "packages", PACKAGE):
        adb("install", str(APK), timeout=120)
        installed_here = True
    try:
        case_cold_start()
        case_touch()
        case_dialogs()
        case_ime_keys()
        case_home_resume()
        case_modal_and_destroy()
        print("all native host cases passed", flush=True)
    finally:
        stop()
        if installed_here:
            try:
                adb("uninstall", PACKAGE)
            except subprocess.CalledProcessError:
                pass


if __name__ == "__main__":
    main()
