"""Run R2 checks on a freshly installed, disposable SDK probe. No commercial assets."""

from pathlib import Path
import re
import shlex
import subprocess
import sys
import time

PACKAGE = "org.tvp.sessiontest"
ROOT = Path(__file__).resolve().parent
ANIMATION = (ROOT.parent / "render/startup.tjs").read_text()


def shell(*args, data=None):
    return subprocess.check_output(
        ["adb", "shell", "-T", shlex.join(args)], input=data, text=True, timeout=15
    ).strip()


def run(name, script, renderer="opengl", destroy=False, expected=(), touch=False,
        trace_resume=False):
    shell("am", "force-stop", PACKAGE)
    shell("run-as", PACKAGE, "mkdir", "-p", "files/fixture/savedata")
    shell("run-as", PACKAGE, "tee", "files/fixture/startup.tjs", data=script)
    shell("am", "start", "-W", "-n", PACKAGE + "/.Probe", "--es", "renderer", renderer,
          "--ez", "array", str(renderer == "software").lower(),
          "--es", "test", name, "--ez", "touch", str(touch).lower(),
          "--ez", "destroy", str(destroy).lower(), "--ez", "traceResume", str(trace_resume).lower())
    pid = shell("pidof", PACKAGE)
    if not pid.isdigit():
        raise SystemExit(f"{name}: missing test process")
    timeout = 8 if name in ("timeout", "dialogs", "submenu") else 4
    time.sleep(7 if touch else timeout if destroy or name == "wgpu-no-output" else 2)
    logs = shell("logcat", "-d", "--pid=" + pid)
    for marker in expected:
        if logs.count(marker) != 1:
            raise SystemExit(f"{name}: expected one {marker}, got {logs.count(marker)}")
    for marker in ("R2-UNREACHABLE", "FATAL EXCEPTION", "Fatal signal", "ShowException:"):
        if marker in logs:
            raise SystemExit(f"{name}: {marker}")
    if touch:
        hits = re.findall(r"R4-hit (-?\d+),(-?\d+)", logs)
        points = [(40, 30), (600, 30), (40, 330), (600, 330)]
        if len(hits) != 4 or any(abs(int(x)-u) > 2 or abs(int(y)-v) > 2
                                 for (x, y), (u, v) in zip(hits, points)):
            raise SystemExit(f"{name}: unexpected hits {hits}")
    print(name, "ok", flush=True)


def main():
    if sys.argv[1:] != ["--isolated"]:
        raise SystemExit("Requires a freshly installed session test package and --isolated")
    try:
        for backend in ("opengl", "software", "vulkan"):
            run(backend, ANIMATION, backend, True, ("Render backend initialized: " + backend,
                                                    "Startup script ended.", "onDestroy()",
                                                    "KRKRWGPU3 quit successfully!"))
        run("timeout", ANIMATION + """
var deadline = System.getTickCount() + 5500;
while (System.getTickCount() < deadline) {}
Debug.message("R2-AFTER-TIMEOUT");
""", renderer="vulkan", destroy=True, expected=("Deferring nativeQuit", "R2-AFTER-TIMEOUT",
                            "KRKRWGPU3 quit successfully!"))
        run("modal", ANIMATION + """
var modal = new Window();
modal.setInnerSize(640, 360);
function closeProbe() {
    closeTimer.enabled = false;
    Debug.message("R2-NESTED");
    modal.close();
}
var closeTimer = new Timer(closeProbe, "");
closeTimer.interval = 500;
closeTimer.enabled = true;
modal.showModal();
Debug.message("R2-UNWOUND");
""", destroy=True, expected=("R2-NESTED", "R2-UNWOUND", "Startup script ended.",
                            "KRKRWGPU3 quit successfully!"))
        for method in ("exit", "terminate"):
            script = ANIMATION + '''
System.exit(12);
System.terminate(13);
Debug.message("R2-STARTUP");
function stopProbe() {
    stopTimer.enabled = false;
    Debug.message("R2-STOP");
    System.%s(7);
    Debug.message("%s");
}
var stopTimer = new Timer(stopProbe, "");
stopTimer.interval = 900;
stopTimer.enabled = true;
''' % (method, "R2-UNREACHABLE" if method == "exit" else "R2-ASYNC")
            required = ["R2-STARTUP", "R2-STOP"]
            if method == "terminate":
                required.append("R2-ASYNC")
            run(method, script, expected=required)
            if shell("ps", "-A", "-o", "NAME").splitlines().count(PACKAGE):
                raise SystemExit(method + ": engine did not exit")
        for name, call in (("input", 'System.inputString("R2", "Input", "text")'),
                           ("message", 'System.inform("R2")')):
            run(name, ANIMATION + '\nDebug.message("R2-WAIT");\n' + call + ';\n'
                'Debug.message("R2-RETURN");', destroy=True,
                expected=("R2-WAIT", "R2-RETURN", "onDestroy()", "KRKRWGPU3 quit successfully!"))
    finally:
        shell("am", "force-stop", PACKAGE)


if __name__ == "__main__":
    main()
