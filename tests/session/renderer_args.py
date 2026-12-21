"""End-to-end renderer argument and Java output binding matrix.

Purpose
-------
Exercise the section 4.2 startup contract on the standalone session test
package (org.tvp.sessiontest) with a wgpu kernel build. Each case force-stops
the test package, writes a self-built startup.tjs into its private fixture
directory, launches Probe with raw gameargs in an ArrayList or String[]
container, waits for "Render backend initialized:", and checks the native
renderer decision logs, the Java host binding decision, EngineOutput attach
evidence ("KR wgpu ready: Vulkan") and startup fallback logs. Raw logs stay in
memory; only per-case summaries with @fixture/@savedata placeholders are
printed.

Preconditions
-------------
- The tests/session/host debug package is installed with SESSION_LIBS holding
  the wgpu kernel (libSDL3.so and libkrkrwgpu3.so), on an API 29+ arm64 device.
- ANDROID_SERIAL selects that device; invoke with --isolated.
- The script only operates on the isolated session test package, uses its own
  startup script, never reads or writes commercial game assets or user saves,
  force-stops the package between cases and on exit, and does not depend on TYN.

S1 contract
-----------
S0 recorded a 9-case split between KRKRActivity's old last-match parsing and
TVPSettings' first-match folding; S1 unifies both sides through RendererArgs
and adds binding/fallback logs, so all 30 cases are expected to PASS from S1
onward. Per case the script asserts:
- native "Render selection: requested=<value> effective=<backend>" and
  "Selected Render: <backend>" exactly once, with <value> matching the case
  (the raw first normalized "-render" value, "(none)" when absent);
- Java "renderer requested=<value> effective=<backend> bind=<bool>" exactly
  once, matching the native request and expected backend, with
  bind == (backend == "wgpu");
- "Render backend initialized: <backend>" exactly once;
- expected wgpu: one "EngineOutput attach ... accepted=true", one
  "KR wgpu ready: Vulkan", no accepted=false, no startup fallback;
- expected software: no EngineOutput attach/revoke lines, no "KR wgpu ready:",
  no startup fallback;
- "Unsupported renderer" warning presence matches each case expectation.

Expected values assume the repository wgpu build and an API 29+ device:
- no -render / -render=wgpu / legacy or unknown -render values -> wgpu
  (legacy, unknown, empty and case-mismatched values log an Unsupported
  renderer warning);
- -render=software / sw -> software;
- duplicate options, separated forms, "--render=" normalization and "--"
  termination follow TVPSettings folding with first-match semantics.

Note that "am start --esa rawargs" splits on commas and cannot carry an empty
element, so the empty renderer value uses a single "-render=" token; a bare
"-render" followed by "--" passes through the comma list normally.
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

Case = namedtuple("Case", "name args array expected warn requested")


def gameargs(*options):
    return ("@fixture", *options, "-savedir=@savedata")


# Every case keeps @fixture as the entry (argv[1]) and expands @savedata into
# the private fixture/savedata directory inside Probe. The requested field is
# the first normalized "-render" value seen by the native parser ("(none)"
# when absent, "" when the value after '=' is empty).
CASES = [
    # Base cases repeated with both argument containers.
    Case("default-arraylist", gameargs(), False, "wgpu", False, "(none)"),
    Case("default-stringarray", gameargs(), True, "wgpu", False, "(none)"),
    Case("wgpu-arraylist", gameargs("-render=wgpu"), False, "wgpu", False, "wgpu"),
    Case("wgpu-stringarray", gameargs("-render=wgpu"), True, "wgpu", False, "wgpu"),
    Case("software-arraylist", gameargs("-render=software"), False, "software", False,
         "software"),
    Case("software-stringarray", gameargs("-render=software"), True, "software", False,
         "software"),
    Case("sw", gameargs("-render=sw"), False, "software", False, "sw"),
    # Legacy aliases and unknown values: warning and default wgpu.
    Case("opengl", gameargs("-render=opengl"), False, "wgpu", True, "opengl"),
    Case("gl", gameargs("-render=gl"), False, "wgpu", True, "gl"),
    Case("gpu", gameargs("-render=gpu"), False, "wgpu", True, "gpu"),
    Case("vulkan", gameargs("-render=vulkan"), False, "wgpu", True, "vulkan"),
    Case("unknown", gameargs("-render=unknown"), False, "wgpu", True, "unknown"),
    # Repeated options: native first match.
    Case("dup-wgpu-opengl", gameargs("-render=wgpu", "-render=opengl"), False, "wgpu", False,
         "wgpu"),
    Case("dup-opengl-wgpu", gameargs("-render=opengl", "-render=wgpu"), False, "wgpu", True,
         "opengl"),
    Case("dup-software-wgpu", gameargs("-render=software", "-render=wgpu"), False, "software",
         False, "software"),
    Case("dup-wgpu-software", gameargs("-render=wgpu", "-render=software"), False, "wgpu", False,
         "wgpu"),
    # Separated option/value forms.
    Case("sep-wgpu", gameargs("-render", "wgpu"), False, "wgpu", False, "wgpu"),
    Case("sep-software", gameargs("-render", "software"), False, "software", False, "software"),
    Case("sep-bare", gameargs("-render"), False, "wgpu", True, "yes"),
    # Double-dash option name normalization.
    Case("double-wgpu", gameargs("--render=wgpu"), False, "wgpu", False, "wgpu"),
    Case("double-software", gameargs("--render=software"), False, "software", False, "software"),
    Case("double-sep-software", gameargs("--render", "software"), False, "software", False,
         "software"),
    # "--" stops option parsing; later -render options become file arguments.
    Case("stop-software", ("@fixture", "-savedir=@savedata", "--", "-render=software"),
         False, "wgpu", False, "(none)"),
    Case("stop-wgpu", ("@fixture", "-savedir=@savedata", "--", "-render=wgpu"),
         False, "wgpu", False, "(none)"),
    Case("stop-after-software",
         ("@fixture", "-render=software", "-savedir=@savedata", "--", "-render=wgpu"),
         False, "software", False, "software"),
    # S1 additions from the Java dependency inventory section 6.2.
    Case("empty-value", gameargs("-render="), False, "wgpu", True, ""),
    Case("upper-wgpu", gameargs("-render=WGPU"), False, "wgpu", True, "WGPU"),
    Case("bare-then-option", gameargs("-render", "-render=wgpu"), False, "wgpu", True, "yes"),
    Case("bare-then-stop", gameargs("-render", "--"), False, "wgpu", True, "yes"),
    Case("software-then-bare", gameargs("-render=software", "-render"), False, "software", False,
         "software"),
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
    return adb_shell(serial, "logcat", "-d", "--pid=" + pid,
                     "-s", "KRKRWGPU3", "SDL/APP", "KRKRActivity", "KRWgpu", timeout=8)


def first_text(matches, empty_text, formatter):
    if not matches:
        return empty_text
    if len(matches) != 1:
        return "duplicated"
    return formatter(matches[0])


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
                if "Render backend initialized:" in logs:
                    # Host binding/attach Java logs can trail the native backend log;
                    # poll briefly until the expected attach evidence settles.
                    if case.expected == "wgpu":
                        settle = time.monotonic() + 1.5
                        while "EngineOutput attach" not in logs and time.monotonic() < settle:
                            time.sleep(0.1)
                            try:
                                logs = read_logs(serial, pid)
                            except (subprocess.CalledProcessError, subprocess.TimeoutExpired):
                                pass
                    else:
                        time.sleep(0.3)
                        try:
                            logs = read_logs(serial, pid)
                        except (subprocess.CalledProcessError, subprocess.TimeoutExpired):
                            pass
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
    selections = re.findall(r"Render selection: requested=(.*?) effective=(\w+)", logs)
    java_lines = re.findall(
        r"renderer requested=(.*?) effective=(\w+) bind=(true|false)", logs)
    attach_true = len(re.findall(
        r"EngineOutput attach generation=\d+ \d+x\d+ accepted=true", logs))
    attach_false = len(re.findall(
        r"EngineOutput attach generation=\d+ \d+x\d+ accepted=false", logs))
    attach_any = logs.count("EngineOutput attach ")
    revoke_any = logs.count("EngineOutput revoke ")
    ready = logs.count("KR wgpu ready: Vulkan")
    fallback = logs.count("wgpu unavailable before startup")
    warning = "Unsupported renderer" in logs
    selected_text = first_text(selected, "missing", lambda value: value)
    initialized_text = first_text(initialized, "missing", lambda value: value)
    selection_text = first_text(
        selections, "missing", lambda pair: f"requested={pair[0]} effective={pair[1]}")
    java_text = first_text(
        java_lines, "missing",
        lambda triple: f"requested={triple[0]} effective={triple[1]} bind={triple[2]}")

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
        if len(selections) != 1:
            reasons.append("Render selection missing" if not selections
                           else f"Render selection count {len(selections)} != 1")
        else:
            req, eff = selections[0]
            if req != case.requested:
                reasons.append(f"Render selection requested {req!r} != {case.requested!r}")
            if eff != case.expected:
                reasons.append(f"Render selection effective {eff} != {case.expected}")
        if len(java_lines) != 1:
            reasons.append("KRKRActivity renderer missing" if not java_lines
                           else f"KRKRActivity renderer count {len(java_lines)} != 1")
        else:
            req, eff, bind = java_lines[0]
            bind_expected = "true" if case.expected == "wgpu" else "false"
            if req != case.requested:
                reasons.append(f"Java requested {req!r} != {case.requested!r}")
            if len(selections) == 1 and req != selections[0][0]:
                reasons.append("Java requested != native requested")
            if eff != case.expected:
                reasons.append(f"Java effective {eff} != {case.expected}")
            if bind != bind_expected:
                reasons.append(f"Java bind {bind} != {bind_expected}")
        if fallback:
            reasons.append("unexpected wgpu startup fallback")
        if case.warn and not warning:
            reasons.append("missing Unsupported renderer warning")
        if not case.warn and warning:
            reasons.append("unexpected Unsupported renderer warning")
        if case.expected == "wgpu":
            if ready != 1:
                reasons.append(f"KR wgpu ready: Vulkan count {ready} != 1")
            if attach_true != 1:
                reasons.append(f"EngineOutput attach accepted=true count {attach_true} != 1")
            if attach_false:
                reasons.append(f"EngineOutput attach accepted=false count {attach_false} != 0")
            if attach_any != 1:
                reasons.append(f"EngineOutput attach count {attach_any} != 1")
        else:
            if "KR wgpu ready:" in logs:
                reasons.append("unexpected KR wgpu ready")
            if attach_any or attach_false:
                reasons.append(
                    f"unexpected EngineOutput attach count {attach_any} (false {attach_false})")
            if revoke_any:
                reasons.append(f"unexpected EngineOutput revoke count {revoke_any}")
        for marker in ("FATAL EXCEPTION", "Fatal signal"):
            if marker in logs:
                reasons.append(marker)

    summary = {
        "selected": selected_text,
        "initialized": initialized_text,
        "selection": selection_text,
        "java": java_text,
        "ready": ready,
        "attach": attach_any,
        "attach_false": attach_false,
        "revoke": revoke_any,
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
                f"Render selection: {summary['selection']} | "
                f"KRKRActivity: {summary['java']} | "
                f"Render backend initialized: {summary['initialized']} | "
                f"EngineOutput attach={summary['attach']} "
                f"accepted=false={summary['attach_false']} revoke={summary['revoke']} | "
                f"KR wgpu ready: Vulkan={'yes' if summary['ready'] else 'no'} "
                f"({summary['ready']}) | "
                "wgpu unavailable before startup, falling back to software="
                f"{'yes' if summary['fallback'] else 'no'} | "
                f"Unsupported renderer={'yes' if summary['warning'] else 'no'} | "
                f"expected={case.expected} requested={case.requested!r}"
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
        print("S1 expects all renderer argument cases to pass:", flush=True)
        for case, summary, reasons in failures:
            print(
                f"  {case.name}: expected Selected Render: {case.expected}, "
                f"Render backend initialized: {case.expected}, "
                f"requested: {case.requested!r}, bind={case.expected == 'wgpu'}, "
                f"KR wgpu ready: Vulkan="
                f"{'once' if case.expected == 'wgpu' else 'absent'}, "
                f"fallback=absent; actual Selected Render: {summary['selected']}, "
                f"Render selection: {summary['selection']}, "
                f"KRKRActivity: {summary['java']}, "
                f"Render backend initialized: {summary['initialized']}, "
                f"KR wgpu ready: Vulkan={summary['ready']}, "
                f"EngineOutput attach={summary['attach']} "
                f"(accepted=false {summary['attach_false']}), revoke={summary['revoke']}, "
                f"fallback={'yes' if summary['fallback'] else 'no'}, "
                f"Unsupported renderer={'yes' if summary['warning'] else 'no'}; "
                f"reason: {'; '.join(reasons)}",
                flush=True,
            )
        sys.exit(1)


if __name__ == "__main__":
    main()
