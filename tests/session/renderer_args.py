"""End-to-end renderer argument and Java output binding matrix.

Purpose
-------
Exercise the section 4.2 startup contract on the standalone session test
package (org.tvp.sessiontest) with a wgpu kernel build. Each case force-stops
the test package, writes a self-built startup.tjs into its private fixture
directory, launches Probe with raw gameargs in an ArrayList or String[]
container, waits for "Render backend initialized:", and checks the native
Selected Render value, the effective backend, EngineOutput binding evidence
("KR wgpu ready: Vulkan") and startup fallback logs. Raw logs stay in memory;
only per-case summaries with @fixture/@savedata placeholders are printed.

Preconditions
-------------
- The tests/session/host debug package is installed with SESSION_LIBS holding
  the wgpu kernel (libSDL3.so and libkrkrsdl3.so), on an API 29+ arm64 device.
- ANDROID_SERIAL selects that device; invoke with --isolated.
- The script only operates on the isolated session test package, uses its own
  startup script, never reads or writes commercial game assets or user saves,
  force-stops the package between cases and on exit, and does not depend on TYN.

S0 known divergences
--------------------
S0 records the current Java/C++ selection split. KRKRActivity tracks the last
"-render" option and ignores "--render=" normalization, "--" termination,
separated bare "-render" folding and aliases, while TVPSettings takes the first
normalized match. Cases expected to FAIL in S0 include legacy/unknown values
(opengl/gl/gpu/vulkan/unknown), duplicate options where Java's last value
differs from the native first match, bare "-render" followed by another option,
and "-render=software" after a "--" terminator. S1 unifies the decision and
logging; all cases are expected to PASS once S1 lands.

Expected values assume the repository wgpu build and an API 29+ device:
- no -render / -render=wgpu / legacy or unknown -render values -> wgpu
  (legacy and unknown values log an Unsupported renderer warning);
- -render=software / sw -> software;
- duplicate options, separated forms, "--render=" normalization and "--"
  termination follow TVPSettings folding with first-match semantics.
"""

from collections import namedtuple
import os
from pathlib import Path
import re
import subprocess
import sys
import time

PACKAGE = "org.tvp.sessiontest"
ROOT = Path(__file__).resolve().parent
SCENE = (ROOT.parent / "render/startup.tjs").read_text()
STARTUP_DELAY = 1.8
POLL_WINDOW = 9.0
POLL_INTERVAL = 0.25

Case = namedtuple("Case", "name args array expected warn")


def gameargs(*options):
    return ("@fixture", *options, "-savedir=@savedata")


# Every case keeps @fixture as the entry (argv[1]) and expands @savedata into
# the private fixture/savedata directory inside Probe.
CASES = [
    # Base cases repeated with both argument containers.
    Case("default-arraylist", gameargs(), False, "wgpu", False),
    Case("default-stringarray", gameargs(), True, "wgpu", False),
    Case("wgpu-arraylist", gameargs("-render=wgpu"), False, "wgpu", False),
    Case("wgpu-stringarray", gameargs("-render=wgpu"), True, "wgpu", False),
    Case("software-arraylist", gameargs("-render=software"), False, "software", False),
    Case("software-stringarray", gameargs("-render=software"), True, "software", False),
    Case("sw", gameargs("-render=sw"), False, "software", False),
    # Legacy aliases and unknown values: warning and default wgpu.
    Case("opengl", gameargs("-render=opengl"), False, "wgpu", True),
    Case("gl", gameargs("-render=gl"), False, "wgpu", True),
    Case("gpu", gameargs("-render=gpu"), False, "wgpu", True),
    Case("vulkan", gameargs("-render=vulkan"), False, "wgpu", True),
    Case("unknown", gameargs("-render=unknown"), False, "wgpu", True),
    # Repeated options: native first match, Java last match.
    Case("dup-wgpu-opengl", gameargs("-render=wgpu", "-render=opengl"), False, "wgpu", False),
    Case("dup-opengl-wgpu", gameargs("-render=opengl", "-render=wgpu"), False, "wgpu", True),
    Case("dup-software-wgpu", gameargs("-render=software", "-render=wgpu"), False, "software",
         False),
    Case("dup-wgpu-software", gameargs("-render=wgpu", "-render=software"), False, "wgpu", False),
    # Separated option/value forms.
    Case("sep-wgpu", gameargs("-render", "wgpu"), False, "wgpu", False),
    Case("sep-software", gameargs("-render", "software"), False, "software", False),
    Case("sep-bare", gameargs("-render"), False, "wgpu", True),
    # Double-dash option name normalization.
    Case("double-wgpu", gameargs("--render=wgpu"), False, "wgpu", False),
    Case("double-software", gameargs("--render=software"), False, "software", False),
    Case("double-sep-software", gameargs("--render", "software"), False, "software", False),
    # "--" stops option parsing; later -render options become file arguments.
    Case("stop-software", ("@fixture", "-savedir=@savedata", "--", "-render=software"),
         False, "wgpu", False),
    Case("stop-wgpu", ("@fixture", "-savedir=@savedata", "--", "-render=wgpu"),
         False, "wgpu", False),
    Case("stop-after-software",
         ("@fixture", "-render=software", "-savedir=@savedata", "--", "-render=wgpu"),
         False, "software", False),
]


def quote(value):
    return "'" + str(value).replace("'", "'\"'\"'") + "'"


def adb_shell(serial, *args, data=None, timeout=15):
    command = " ".join(quote(arg) for arg in args)
    return subprocess.check_output(
        ["adb", "-s", serial, "shell", "-T", command],
        input=data,
        text=True,
        timeout=timeout,
    ).strip()


def stop_package(serial):
    adb_shell(serial, "am", "force-stop", PACKAGE, timeout=10)


def wait_stopped(serial, seconds=3.0):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            pid = adb_shell(serial, "pidof", PACKAGE, timeout=5)
        except subprocess.CalledProcessError:
            return True
        except subprocess.TimeoutExpired:
            return False
        if not pid.isdigit():
            return True
        time.sleep(0.1)
    return False


def wait_for_pid(serial, seconds=3.0):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            pid = adb_shell(serial, "pidof", PACKAGE, timeout=5)
        except (subprocess.CalledProcessError, subprocess.TimeoutExpired):
            pid = ""
        if pid.isdigit():
            return pid
        time.sleep(0.15)
    return ""


def read_logs(serial, pid):
    return adb_shell(serial, "logcat", "-d", "--pid=" + pid, "-s", "SDL/APP", timeout=8)


def run_case(serial, case):
    logs = ""
    error = ""
    try:
        stop_package(serial)
        if not wait_stopped(serial):
            raise RuntimeError("test package did not stop")
        adb_shell(serial, "run-as", PACKAGE, "mkdir", "-p", "files/fixture/savedata", timeout=10)
        adb_shell(serial, "run-as", PACKAGE, "tee", "files/fixture/startup.tjs",
                  data=SCENE, timeout=10)
        adb_shell(serial, "am", "start", "-W", "-n", PACKAGE + "/.Probe",
                  "--es", "test", "renderer-parity",
                  "--esa", "rawargs", ",".join(case.args),
                  "--ez", "array", "true" if case.array else "false", timeout=25)
        pid = wait_for_pid(serial)
        if not pid:
            raise RuntimeError("missing test process")
        time.sleep(STARTUP_DELAY)
        deadline = time.monotonic() + POLL_WINDOW
        while True:
            try:
                logs = read_logs(serial, pid)
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired):
                pass
            if "Render backend initialized:" in logs or time.monotonic() >= deadline:
                break
            time.sleep(POLL_INTERVAL)
    except subprocess.TimeoutExpired:
        error = "adb timeout"
    except subprocess.CalledProcessError as exc:
        error = f"adb exit {exc.returncode}"
    except (OSError, RuntimeError) as exc:
        error = str(exc)
    finally:
        try:
            stop_package(serial)
        except Exception:
            pass

    selected = re.findall(r"Selected Render: (\w+)", logs)
    initialized = re.findall(r"Render backend initialized: (\w+)", logs)
    ready = logs.count("KR wgpu ready: Vulkan")
    fallback = logs.count("wgpu unavailable before startup, falling back to software")
    warning = "Unsupported renderer" in logs
    selected_text = selected[0] if len(selected) == 1 else (
        "missing" if not selected else "duplicated")
    initialized_text = initialized[0] if len(initialized) == 1 else (
        "missing" if not initialized else "duplicated")

    reasons = []
    if error:
        reasons.append(error)
    if logs or not error:
        if len(selected) != 1:
            reasons.append("Selected Render missing" if not selected
                           else "Selected Render duplicated")
        elif selected[0] != case.expected:
            reasons.append(f"Selected Render {selected[0]} != {case.expected}")
        if len(initialized) != 1:
            reasons.append("Render backend missing" if not initialized
                           else "Render backend duplicated")
        elif initialized[0] != case.expected:
            reasons.append(f"Render backend initialized {initialized[0]} != {case.expected}")
        if case.expected == "wgpu":
            if ready != 1:
                reasons.append(f"KR wgpu ready: Vulkan count {ready} != 1")
            if fallback:
                reasons.append("unexpected wgpu startup fallback")
        elif "KR wgpu ready:" in logs:
            reasons.append("unexpected KR wgpu ready")
        if case.warn and not warning:
            reasons.append("missing Unsupported renderer warning")
        for marker in ("FATAL EXCEPTION", "Fatal signal"):
            if marker in logs:
                reasons.append(marker)

    summary = {
        "selected": selected_text,
        "initialized": initialized_text,
        "ready": ready,
        "fallback": fallback,
        "warning": warning,
    }
    return summary, reasons


def main():
    if sys.argv[1:] != ["--isolated"]:
        raise SystemExit("requires a disposable session test package and --isolated")
    serial = os.environ.get("ANDROID_SERIAL", "").strip()
    if not serial:
        raise SystemExit("set ANDROID_SERIAL to the isolated test device")
    try:
        sdk = adb_shell(serial, "getprop", "ro.build.version.sdk", timeout=10)
        installed = adb_shell(serial, "pm", "path", PACKAGE, timeout=10)
    except (subprocess.SubprocessError, OSError):
        raise SystemExit("failed to query the test device")
    if not sdk.isdigit() or int(sdk) < 29:
        raise SystemExit("requires an API 29+ device")
    if not installed.startswith("package:"):
        raise SystemExit("session test package is not installed")

    failures = []
    try:
        for case in CASES:
            summary, reasons = run_case(serial, case)
            verdict = "PASS" if not reasons else "FAIL"
            args_text = ", ".join(case.args)
            container = "String[]" if case.array else "ArrayList"
            print(
                f"{verdict} {case.name} container={container} args=[{args_text}] | "
                f"Selected Render: {summary['selected']} | "
                f"Render backend initialized: {summary['initialized']} | "
                f"KR wgpu ready: Vulkan={'yes' if summary['ready'] else 'no'} "
                f"({summary['ready']}) | "
                "wgpu unavailable before startup, falling back to software="
                f"{'yes' if summary['fallback'] else 'no'} | "
                f"Unsupported renderer={'yes' if summary['warning'] else 'no'} | "
                f"expected={case.expected}"
                + (f" | FAIL: {'; '.join(reasons)}" if reasons else ""),
                flush=True,
            )
            if reasons:
                failures.append((case, summary, reasons))
    finally:
        try:
            stop_package(serial)
        except Exception:
            pass

    print(f"\nSummary: {len(CASES) - len(failures)} passed, {len(failures)} failed "
          f"({len(CASES)} cases)", flush=True)
    if failures:
        print("S0 records the Java/native selection split; S1 should make these pass:",
              flush=True)
        for case, summary, reasons in failures:
            print(
                f"  {case.name}: expected Selected Render: {case.expected}, "
                f"Render backend initialized: {case.expected}, "
                f"KR wgpu ready: Vulkan="
                f"{'once' if case.expected == 'wgpu' else 'absent'}, "
                f"fallback={'absent' if case.expected == 'wgpu' else 'n/a'}; "
                f"actual Selected Render: {summary['selected']}, "
                f"Render backend initialized: {summary['initialized']}, "
                f"KR wgpu ready: Vulkan={summary['ready']}, "
                f"fallback={'yes' if summary['fallback'] else 'no'}, "
                f"Unsupported renderer={'yes' if summary['warning'] else 'no'}; "
                f"reason: {'; '.join(reasons)}",
                flush=True,
            )
        sys.exit(1)


if __name__ == "__main__":
    main()
