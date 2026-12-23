"""No-window termination and host finish while the startup script is nested."""
import sys
from check import ANIMATION, PACKAGE, run, shell

if sys.argv[1:] != ["--isolated"]:
    raise SystemExit("requires --isolated")
try:
    # Give adb enough time to identify this short-lived process.
    run("no-window", """
var deadline = System.getTickCount() + 800;
while (System.getTickCount() < deadline) {}
Debug.message("R2-NO-WINDOW");
""", expected=("R2-NO-WINDOW", "Startup script ended."))
    if PACKAGE in shell("ps", "-A", "-o", "NAME").splitlines():
        raise SystemExit("no-window: expected automatic termination")
    run("modal-stop", ANIMATION + """
var modal = new Window();
modal.setInnerSize(640,360);
Debug.message("R2-MODAL-START");
modal.showModal();
Debug.message("R2-MODAL-STOP");
""", destroy=True, expected=("R2-MODAL-START", "R2-MODAL-STOP", "onDestroy()",
                            "KRKRWGPU3 quit successfully!"))
finally:
    shell("am", "force-stop", PACKAGE)
