"""Exercise the experimental engine build on a disposable landscape device."""
import sys
import time

from check import ANIMATION, PACKAGE, run, shell
from resume import foreground, sample

READY = ("KR wgpu ready: Vulkan", "Render backend initialized: wgpu",
         "Startup script ended.", "KR wgpu submitted generation 1")
STATIC = ANIMATION + "\nprobeTimer.enabled = false;\n"


def check_restore(inject=False):
    run("wgpu-static", STATIC, "wgpu", expected=READY)
    pid = shell("pidof", PACKAGE)
    sample()
    for generation in range(2, 5):
        if not foreground():
            raise SystemExit("lost test activity")
        shell("input", "keyevent", "KEYCODE_HOME")
        time.sleep(1.2)
        shell("am", "start", "-W", "--activity-single-top", "-n", PACKAGE + "/.Probe")
        time.sleep(1)
        sample()
        logs = shell("logcat", "-d", "--pid=" + pid, "-s", "KRKRWGPU3", "SDL/APP")
        if (shell("pidof", PACKAGE) != pid or logs.count("Startup script ended.") != 1
                or logs.count(f"KR wgpu submitted generation {generation}") != 1):
            raise SystemExit("expected a new surface in the same game")
        if inject:
            faults = shell("logcat", "-d", "--pid=" + pid, "-s", "KRTest")
            if (faults.count("rejected first wgpu upload") != generation
                    or logs.count("Render present recovered after 1 failed attempts") != generation):
                raise SystemExit("expected one failed upload and one retry per surface")
        print("restored", generation, flush=True)


if __name__ == "__main__":
    if sys.argv[1:] not in (["--isolated"], ["--isolated", "--retry"]):
        raise SystemExit("requires a disposable session package and --isolated")
    try:
        if "--retry" in sys.argv:
            check_restore(inject=True)
            sys.exit(0)
        run("wgpu-touch", ANIMATION + """
function probeDown(x,y,button,shift) {
    Debug.message("R4-hit " + x + "," + y);
}
probeWindow.onMouseDown = probeDown;
""", "wgpu", True, READY + ("KRKRWGPU3 quit successfully!",), touch=True)
        check_restore()
        run("wgpu-black", STATIC + "probeLayer.fillRect(0,0,640,360,0);", "wgpu", expected=READY)
        sample(black=True)
        run("wgpu-default", STATIC, "default", expected=READY)
        sample()
        run("wgpu-no-output", STATIC, "wgpu", expected=(
            "wgpu unavailable before startup, falling back to software",
            "Render backend initialized: software", "Startup script ended."))
        sample()
    finally:
        shell("am", "force-stop", PACKAGE)
