"""Test-only UI driving requires Android 10 or newer."""
import sys
from check import ANIMATION, PACKAGE, run, shell

if sys.argv[1:] != ["--isolated"]:
    raise SystemExit("requires --isolated")
try:
    run("dialogs", ANIMATION + """
var first = System.inputString("Test", "First", "text");
if (first === "text") Debug.message("R2-CONFIRMED");
var second = System.inputString("Test", "Second", "other");
if (second === void) Debug.message("R2-CANCELLED");
var index = System.inform("Third", "Test", ["Left", "Right"]);
if (index == 1) Debug.message("R2-BUTTON");
""", destroy=True, expected=("R2-CONFIRMED", "R2-CANCELLED", "R2-BUTTON",
                            "Startup script ended.", "KRKRWGPU3 quit successfully!"))
    run("submenu", ANIMATION + """
var parentItem = new MenuItem(global, "Parent");
var leafItem = new MenuItem(global, "Leaf");
function clicked() { Debug.message("R2-CLICK"); }
leafItem.onClick = clicked;
parentItem.add(leafItem);
probeWindow.menu.add(parentItem);
""", destroy=True, expected=("Startup script ended.", "R2-CLICK", "KRKRWGPU3 quit successfully!"))
finally:
    shell("am", "force-stop", PACKAGE)
