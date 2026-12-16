"""Run with the same disposable package as check.py, in landscape."""
import sys
from check import ANIMATION, run, shell, PACKAGE

if sys.argv[1:] != ["--isolated"]:
    raise SystemExit("requires --isolated")

try:
    for backend in ("opengl", "software", "vulkan"):
        run("touch-" + backend, ANIMATION + """
function probeDown(x,y,button,shift) {
    Debug.message("R4-hit " + x + "," + y);
}
probeWindow.onMouseDown = probeDown;
""", backend, True, ("Render backend initialized: " + backend,), touch=True)
finally:
    shell("am", "force-stop", PACKAGE)
