#!/usr/bin/env python3
"""S8 checks for the Android native host single-library package (no SDL).

Usage: check-native.py --build BUILD --dist DIST [--apk APK] [--map MAP] [--bin NDK_BIN]
The names krsdl3-android / krkrsdl3 / KRKRSDL3 legitimately contain "sdl3", so they
are masked before searching for SDL references.
"""
import argparse, hashlib, json, os, re, shlex, subprocess, sys, tempfile, zipfile
from pathlib import Path

KRSDL3_RE = re.compile(r"krsdl3", re.IGNORECASE)
FORBIDDEN_SOURCES = {
    "sdl3_entry.cpp", "sdl3_platform.cpp", "sdl3_pump.cpp", "sdl3_input.cpp",
    "EngineSession.cpp", "android_core.cpp", "android_host_ui.cpp",
}
FORBIDDEN_DEX = (b"Lorg/libsdl3/", b"SDLActivity", b"SDLThread", b"SDLSurface",
                 b"org.libsdl3")
SYMBOLS_REQUIRED = (
    "krkrsdl3_register_stage",
    "Java_org_tvp_wgpu_SoftwareOutput_offer",
    "Java_org_tvp_wgpu_SoftwareOutput_withdraw",
)
SYMBOLS_WGPU = (
    "Java_org_tvp_wgpu_EngineOutput_offer",
    "Java_org_tvp_wgpu_EngineOutput_withdraw",
)


class CheckFailure(Exception):
    pass


def fail(message):
    raise CheckFailure(message)


def mask_krsdl3(text):
    return KRSDL3_RE.sub("", text)


def mentions_sdl(text):
    masked = mask_krsdl3(text)
    return "SDL" in masked or "sdl3" in masked.lower()


def has_sdl_name(name):
    return "sdl" in mask_krsdl3(name).lower()


def run_tool(cmd):
    try:
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    except OSError as exc:
        fail(f"cannot execute {cmd[0]}: {exc}")
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip().splitlines()
        fail(f"{Path(cmd[0]).name} failed: {detail[0] if detail else proc.returncode}")
    return proc.stdout


def resolve_llvm_bin(explicit):
    if explicit:
        bin_dir = Path(explicit)
    else:
        ndk = os.environ.get("ANDROID_NDK_HOME", "").strip()
        if not ndk:
            fail("ANDROID_NDK_HOME is not set; export it or pass --bin NDK_LLVM_BIN")
        prebuilt = Path(ndk) / "toolchains" / "llvm" / "prebuilt"
        candidates = [prebuilt / "darwin-x86_64" / "bin", prebuilt / "linux-x86_64" / "bin"]
        bin_dir = next((p for p in candidates
                        if (p / "llvm-readelf").is_file() and (p / "llvm-nm").is_file()),
                       None)
        if bin_dir is None:
            fail(f"no NDK LLVM toolchain under {prebuilt} (darwin-x86_64/linux-x86_64)")
    for tool in ("llvm-readelf", "llvm-nm"):
        if not (bin_dir / tool).is_file():
            fail(f"missing NDK tool {tool} in {bin_dir}")
    return bin_dir


def check_config(build):
    path = build / "CMakeCache.txt"
    if not path.is_file():
        fail(f"missing {path}")
    text = path.read_text(encoding="utf-8", errors="replace")
    lines = {line.strip() for line in text.splitlines()}
    for expected in ("KR_NATIVE_HOST:BOOL=ON", "USE_SDL3:BOOL=OFF",
                     "KR_ENABLE_VULKAN:BOOL=OFF"):
        if expected not in lines:
            fail(f"CMakeCache.txt must contain {expected} (not a native-host build)")
    cache = {}
    for line in text.splitlines():
        if "=" in line and not line.lstrip().startswith(("#", "//")):
            key, value = line.split("=", 1)
            cache[key.split(":", 1)[0].strip()] = value.strip()
    wgpu = cache.get("KR_ENABLE_WGPU", "OFF") == "ON"
    rust = cache.get("KR_ENABLE_RUST", "OFF") == "ON"
    return text, wgpu, rust


def check_vcpkg(build):
    root = build / "vcpkg_installed"
    if not root.is_dir():
        fail(f"missing vcpkg install tree for native build: {root}")
    bad = []
    for dirpath, dirnames, filenames in os.walk(root):
        rel_dir = os.path.relpath(dirpath, root)
        for name in dirnames + filenames:
            if "sdl" in name.lower():
                bad.append(name if rel_dir == "." else os.path.join(rel_dir, name))
    if bad:
        fail("vcpkg_installed contains SDL paths: " + ", ".join(sorted(bad)[:6]))
    info = root / "vcpkg" / "info"
    if info.is_dir():
        sdl_info = sorted(p.name for p in info.iterdir() if "sdl" in p.name.lower())
        if sdl_info:
            fail("vcpkg/info still lists SDL ports: " + ", ".join(sdl_info))
    status = root / "vcpkg" / "status"
    if not status.is_file():
        fail(f"missing vcpkg status file: {status}")
    packages = set()
    for block in re.split(r"\r?\n\s*\r?\n", status.read_text(encoding="utf-8", errors="replace")):
        for line in block.splitlines():
            if line.startswith("Package:"):
                pkg = line.split(":", 1)[1].strip()
                if pkg:
                    packages.add(pkg)
                    if pkg.lower().startswith("sdl"):
                        fail(f"vcpkg status contains SDL package: {pkg}")
            elif line.startswith("Depends:"):
                for dep in line.split(":", 1)[1].split(","):
                    token = dep.strip().split()[0] if dep.strip() else ""
                    if token.split(":", 1)[0].split("[", 1)[0].lower().startswith("sdl"):
                        fail(f"vcpkg status has SDL dependency: {dep.strip()}")
    if not packages:
        fail("vcpkg status lists no packages")
    if not packages & {"ffmpeg", "freetype"}:
        fail("vcpkg status missing expected packages (ffmpeg/freetype)")
    return len(packages)


def compile_argv(entry):
    args = entry.get("arguments")
    if isinstance(args, list):
        argv = [str(a) for a in args]
        return " ".join(argv), argv
    cmd = entry.get("command")
    if not isinstance(cmd, str):
        fail("compile_commands.json entry lacks command/arguments")
    try:
        return cmd, shlex.split(cmd)
    except ValueError:
        return cmd, cmd.split()


def compile_definitions(argv):
    defs = []
    i = 0
    while i < len(argv):
        if argv[i] == "-D" and i + 1 < len(argv):
            defs.append(argv[i + 1])
            i += 2
            continue
        if argv[i].startswith("-D") and len(argv[i]) > 2:
            defs.append(argv[i][2:])
        i += 1
    return defs


def check_compile_commands(build):
    path = build / "compile_commands.json"
    if not path.is_file():
        fail(f"missing {path}; configure with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON")
    try:
        entries = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        fail(f"cannot parse {path}: {exc}")
    if not isinstance(entries, list) or not entries:
        fail("compile_commands.json is empty")
    sources = []
    for entry in entries:
        if not isinstance(entry, dict):
            fail("compile_commands.json entry is not an object")
        source = str(entry.get("file", ""))
        norm = source.replace("\\", "/")
        base = norm.rsplit("/", 1)[-1]
        if "/sdl3/" in norm or base == "sdl3_input.cpp":
            fail(f"compile_commands includes SDL source: {source}")
        if base in FORBIDDEN_SOURCES:
            fail(f"compile_commands includes legacy host source: {source}")
        cmd, argv = compile_argv(entry)
        for definition in compile_definitions(argv):
            if "_KRKRSDL3_USE_SDL3" in definition:
                fail(f"compile definition _KRKRSDL3_USE_SDL3 present for {source}")
            if "KR_ENABLE_VULKAN=1" in definition:
                fail(f"compile definition KR_ENABLE_VULKAN=1 present for {source}")
        if mentions_sdl(cmd):
            fail(f"compile command references SDL: {source}")
        sources.append(norm)
    missing = []
    if not any(s.rsplit("/", 1)[-1] == "native_entry.cpp" for s in sources):
        missing.append("native_entry.cpp")
    for suffix in ("android/audio_aaudio.cpp", "android/software_output.cpp"):
        if not any(s == suffix or s.endswith("/" + suffix) for s in sources):
            missing.append(suffix)
    if missing:
        fail("compile_commands missing native host sources: " + ", ".join(missing))
    return len(entries)


def check_link_inputs(build, cache_text):
    path = build / "build.ninja"
    if not path.is_file():
        fail(f"missing {path}")
    for key in ("SDL3_DIR", "SDL3_ttf_DIR"):
        if key in cache_text:
            fail(f"CMakeCache.txt still contains {key}")
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    blocks = []
    i = 0
    while i < len(lines):
        match = re.match(r"^build\s+(\S+?)\s*:", lines[i])
        if match and match.group(1).replace("\\", "/").rsplit("/", 1)[-1] == "libkrkrsdl3.so":
            block = [lines[i]]
            j = i + 1
            while j < len(lines) and lines[j] and lines[j][0] in " \t":
                block.append(lines[j])
                j += 1
            blocks.append("\n".join(block))
            i = j
            continue
        i += 1
    if not blocks:
        fail("build.ninja has no link rule targeting libkrkrsdl3.so")
    for block in blocks:
        if mentions_sdl(block):
            fail("build.ninja link inputs for libkrkrsdl3.so reference SDL")
        for token in block.replace("\\", "/").split():
            if token.endswith(".o") and "/sdl3/" in token:
                fail(f"build.ninja links SDL object file: {token}")
    return len(blocks)


def check_link_map(map_path):
    path = Path(map_path)
    if not path.is_file():
        fail(f"link map not found: {path}")
    size = path.stat().st_size
    if size == 0:
        fail(f"link map is empty: {path}")
    if mentions_sdl(path.read_text(encoding="utf-8", errors="replace")):
        fail(f"link map references SDL: {path}")
    return size


def symbol_names(output):
    return [line.split()[-1].split("@", 1)[0]
            for line in output.splitlines() if len(line.split()) >= 2]


def needed_libraries(info):
    return re.findall(r"\(NEEDED\)\s+Shared library:\s+\[([^\]]+)\]", info)


def forbidden_needed(needed):
    return [n for n in needed if n.lower().startswith(("libsdl", "libaaudio"))]


def check_build_lib_needed(build, llvm_bin):
    lib = build / "libkrkrsdl3.so"
    if not lib.is_file():
        return
    info = run_tool([str(llvm_bin / "llvm-readelf"), "-d", "-W", str(lib)])
    bad = forbidden_needed(needed_libraries(info))
    if bad:
        fail(f"build libkrkrsdl3.so has forbidden NEEDED entries: {', '.join(bad)}")


def check_elf_and_symbols(llvm_bin, elf_path, wgpu, label=None):
    label = label or str(elf_path)
    info = run_tool([str(llvm_bin / "llvm-readelf"), "-h", "-l", "-d", "-n", "-W",
                     str(elf_path)])
    if not re.search(r"Machine:\s+AArch64\b", info):
        fail(f"{label}: ELF machine is not AArch64")
    loads = [line.split()[-1] for line in info.splitlines()
             if line.split() and line.split()[0] == "LOAD"]
    if not loads:
        fail(f"{label}: no LOAD segments")
    bad_align = [a for a in loads if a not in ("0x4000", "0x10000")]
    if bad_align:
        fail(f"{label}: LOAD alignment must be 0x4000 or 0x10000, got {', '.join(bad_align)}")
    ids = re.findall(r"Build ID:\s*(\S+)", info)
    if not ids:
        fail(f"{label}: missing Build ID note")
    for build_id in ids:
        if not re.fullmatch(r"[0-9a-f]{40}", build_id):
            fail(f"{label}: Build ID is not 40 lowercase hex chars: {build_id}")
    needed = needed_libraries(info)
    bad_needed = forbidden_needed(needed)
    if bad_needed:
        fail(f"{label}: forbidden NEEDED entries: {', '.join(bad_needed)}")
    nm = str(llvm_bin / "llvm-nm")
    defined = symbol_names(run_tool([nm, "-D", "--defined-only", str(elf_path)]))
    undefined = symbol_names(run_tool([nm, "-D", "-u", str(elf_path)]))
    bad_sdl = [n for n in defined + undefined if n.startswith("SDL_")]
    if bad_sdl:
        fail(f"{label}: SDL dynamic symbols present: {', '.join(sorted(set(bad_sdl))[:6])}")
    leaked = [n for n in defined if n.startswith(("krwg_", "kr_rust_"))]
    if leaked:
        fail(f"{label}: internal symbols exported: {', '.join(sorted(set(leaked))[:6])}")
    required = list(SYMBOLS_REQUIRED) + (list(SYMBOLS_WGPU) if wgpu else [])
    missing = [n for n in required if n not in set(defined)]
    if missing:
        fail(f"{label}: missing dynamic symbols: {', '.join(missing)}")
    return ids[0], needed


def check_sym_file(llvm_bin, sym_path, rust_enabled):
    names = symbol_names(run_tool([str(llvm_bin / "llvm-nm"), "--defined-only",
                                   str(sym_path)]))
    bad = [n for n in names if n.startswith("SDL_") or n == "SDL_main"
           or n.startswith("SDL_App")]
    if bad:
        fail(f"{sym_path.name}: SDL symbols present: {', '.join(sorted(set(bad))[:6])}")
    if rust_enabled:
        missing = [s for s in ("kr_rust_version", "kr_rust_probe") if s not in set(names)]
        if missing:
            fail(f"{sym_path.name}: missing Rust symbols: {', '.join(missing)}")


def check_dist_files(build, dist):
    lib = dist / "libkrkrsdl3.so"
    sums = dist / "SHA256SUMS"
    runtime = dist / "runtime.md"
    for path in (lib, sums, runtime):
        if not path.is_file():
            fail(f"missing dist file: {path}")
    for entry in dist.iterdir():
        if has_sdl_name(entry.name):
            fail(f"dist contains SDL-named entry: {entry.name}")
    entries = []
    for line in sums.read_text(encoding="utf-8", errors="replace").splitlines():
        line = line.strip()
        if not line:
            continue
        match = re.match(r"^([0-9a-fA-F]{64})\s+\*?(.+)$", line)
        if not match:
            fail(f"malformed SHA256SUMS line: {line}")
        entries.append((match.group(1).lower(), match.group(2)))
    if not entries:
        fail("SHA256SUMS is empty")
    names = [name for _, name in entries]
    if names != ["libkrkrsdl3.so"]:
        fail(f"SHA256SUMS must reference only libkrkrsdl3.so, got {names}")
    if hashlib.sha256(lib.read_bytes()).hexdigest() != entries[0][0]:
        fail("SHA256SUMS hash does not match libkrkrsdl3.so")
    runtime_text = runtime.read_text(encoding="utf-8", errors="replace")
    for marker in ("single library", "Build ID", "Source:", "Licenses:"):
        if marker not in runtime_text:
            fail(f"runtime.md does not mention {marker!r}")
    for path in (build, dist):
        absolute = os.path.abspath(str(path))
        if absolute not in ("/", "") and absolute in runtime_text:
            fail(f"runtime.md leaks local path: {absolute}")
    return lib


def check_dist_elf(build, lib, wgpu, rust, llvm_bin):
    build_id, needed = check_elf_and_symbols(llvm_bin, lib, wgpu)
    sym = build / "libkrkrsdl3.so.sym"
    if sym.is_file():
        check_sym_file(llvm_bin, sym, rust)
    return build_id, needed


def check_apk(apk_path, wgpu, llvm_bin):
    path = Path(apk_path)
    if not path.is_file():
        fail(f"APK not found: {path}")
    try:
        with zipfile.ZipFile(path) as archive:
            names = archive.namelist()
            lib_entries = sorted(n for n in names
                                 if n.startswith("lib/") and not n.endswith("/"))
            if lib_entries != ["lib/arm64-v8a/libkrkrsdl3.so"]:
                fail("APK lib entries must be only lib/arm64-v8a/libkrkrsdl3.so, "
                     f"got {lib_entries}")
            for name in names:
                if has_sdl_name(name):
                    fail(f"APK entry name references SDL: {name}")
            dex_names = [n for n in names
                         if n.rsplit("/", 1)[-1].startswith("classes")
                         and n.endswith(".dex")]
            if not dex_names:
                fail("APK contains no classes*.dex")
            for name in dex_names:
                data = archive.read(name)
                for needle in FORBIDDEN_DEX:
                    if needle in data:
                        fail(f"APK {name} contains {needle.decode('ascii')}")
            assets = [n for n in names if n.startswith("assets/") and not n.endswith("/")]
            if not assets:
                fail("APK contains no assets entries")
            for name in assets:
                if has_sdl_name(name):
                    fail(f"APK asset name references SDL: {name}")
            lib_bytes = archive.read("lib/arm64-v8a/libkrkrsdl3.so")
    except zipfile.BadZipFile as exc:
        fail(f"cannot read APK {path}: {exc}")
    temp_name = None
    try:
        fd, temp_name = tempfile.mkstemp(prefix="krkrsdl3-apk-", suffix=".so")
        with os.fdopen(fd, "wb") as handle:
            handle.write(lib_bytes)
        check_elf_and_symbols(llvm_bin, Path(temp_name), wgpu,
                              label="APK lib/arm64-v8a/libkrkrsdl3.so")
    finally:
        if temp_name:
            try:
                os.unlink(temp_name)
            except FileNotFoundError:
                pass
    return len(dex_names), len(assets)


def main():
    parser = argparse.ArgumentParser(
        description="Check that an S8 native single-library package has no SDL dependency")
    parser.add_argument("--build", required=True, help="native host CMake build directory")
    parser.add_argument("--dist", required=True, help="packaged dist directory")
    parser.add_argument("--apk", help="optional native host APK to inspect")
    parser.add_argument("--map", help="optional linker map file to inspect")
    parser.add_argument("--bin", dest="llvm_bin", help="NDK LLVM bin directory")
    args = parser.parse_args()
    build, dist = Path(args.build), Path(args.dist)
    try:
        if not build.is_dir():
            fail(f"build directory not found: {build}")
        if not dist.is_dir():
            fail(f"dist directory not found: {dist}")
        cache_text, wgpu, rust = check_config(build)
        print(f"PASS cmake/config (native host, USE_SDL3=OFF, "
              f"wgpu={'ON' if wgpu else 'OFF'}, rust={'ON' if rust else 'OFF'})")
        packages = check_vcpkg(build)
        print(f"PASS vcpkg ({packages} packages, no SDL)")
        entries = check_compile_commands(build)
        print(f"PASS compile_commands ({entries} entries, native sources only)")
        blocks = check_link_inputs(build, cache_text)
        print(f"PASS build/link inputs ({blocks} link blocks, no SDL)")
        if args.map:
            size = check_link_map(args.map)
            print(f"PASS link map ({size} bytes, no SDL)")
        dist_lib = check_dist_files(build, dist)
        llvm_bin = resolve_llvm_bin(args.llvm_bin)
        check_build_lib_needed(build, llvm_bin)
        build_id, needed = check_dist_elf(build, dist_lib, wgpu, rust, llvm_bin)
        print(f"PASS dist ({build_id}, {len(needed)} NEEDED, SHA256SUMS/runtime.md ok, no SDL)")
        if args.apk:
            dex_count, asset_count = check_apk(args.apk, wgpu, llvm_bin)
            print(f"PASS apk ({dex_count} dex, {asset_count} assets entries, no SDL)")
        print("native no-SDL checks passed")
        return 0
    except CheckFailure as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
