#!/usr/bin/env bash
# Package an S8 native-host single-library build (KR_NATIVE_HOST=ON).
# Unlike package-tyn.sh this never copies or references libSDL3.so; use
# package-tyn.sh for the legacy A/B two-library packages.
set -euo pipefail

die() {
  echo "error: $*" >&2
  exit 1
}

if [[ $# -ne 2 ]]; then
  die "usage: $0 <build-dir> <dist-dir>"
fi
build=$1
dist=$2
[[ -n "${ANDROID_NDK_HOME:-}" ]] || die "ANDROID_NDK_HOME must point to the Android NDK"

cache="$build/CMakeCache.txt"
[[ -f "$cache" ]] || die "$build is not a native-host build (missing $cache)"
grep -q '^KR_NATIVE_HOST:BOOL=ON$' "$cache" \
  && grep -q '^USE_SDL3:BOOL=OFF$' "$cache" \
  || die "$build is not a native-host single-library build (requires KR_NATIVE_HOST:BOOL=ON and USE_SDL3:BOOL=OFF); use script/package-tyn.sh for legacy A/B packages"

wgpu=OFF
rust=OFF
grep -q '^KR_ENABLE_WGPU:BOOL=ON$' "$cache" && wgpu=ON
grep -q '^KR_ENABLE_RUST:BOOL=ON$' "$cache" && rust=ON

[[ -f "$build/libkrkrwgpu3.so" ]] || die "missing $build/libkrkrwgpu3.so"
mkdir -p "$dist"

whitelist=(libkrkrwgpu3.so SHA256SUMS runtime.md)
is_whitelisted() {
  local name=$1 allowed
  for allowed in "${whitelist[@]}"; do
    [[ "$name" == "$allowed" ]] && return 0
  done
  return 1
}

# Refuse to mix the single library with stale/extra files (old SDL packages,
# old libraries, checksums for other names, etc.).
check_dist_entries() {
  local stage=$1 entry name extra='' extra_count=0
  while IFS= read -r entry; do
    [[ -n "$entry" ]] || continue
    name=${entry##*/}
    if ! is_whitelisted "$name"; then
      extra="${extra:+$extra }$name"
      extra_count=$((extra_count + 1))
      continue
    fi
    if [[ -L "$entry" || ! -f "$entry" ]]; then
      die "dist entry must be a regular file (not a symlink or directory): $entry"
    fi
  done < <(find "$dist" -mindepth 1 -maxdepth 1 -print)
  if (( extra_count > 0 )); then
    die "dist contains unexpected entries ($stage): $extra (allowed: ${whitelist[*]})"
  fi
}

check_dist_exact() {
  local entry name seen='' count=0
  while IFS= read -r entry; do
    [[ -n "$entry" ]] || continue
    name=${entry##*/}
    if ! is_whitelisted "$name"; then
      die "dist contains unexpected entry: $name (allowed: ${whitelist[*]})"
    fi
    if [[ -L "$entry" || ! -f "$entry" ]]; then
      die "dist entry must be a regular file (not a symlink or directory): $entry"
    fi
    seen="${seen:+$seen }$name"
    count=$((count + 1))
  done < <(find "$dist" -mindepth 1 -maxdepth 1 -print)
  if (( count != 3 )); then
    die "dist must contain exactly: ${whitelist[*]} (found: ${seen:-none})"
  fi
}

stale=$(find "$dist" -maxdepth 1 -iname 'libSDL*' -print)
[[ -z "$stale" ]] || die "dist contains forbidden SDL library: $stale"
check_dist_entries before-packaging

host_tag="$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64"
bin="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$host_tag/bin"
if [[ ! -x "$bin/llvm-readelf" || ! -x "$bin/llvm-nm" ]]; then
  for candidate in \
    "$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/darwin-x86_64/bin" \
    "$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin"; do
    if [[ -x "$candidate/llvm-readelf" && -x "$candidate/llvm-nm" ]]; then
      bin=$candidate
      break
    fi
  done
fi
[[ -x "$bin/llvm-readelf" && -x "$bin/llvm-nm" ]] \
  || die "NDK LLVM tools (llvm-readelf, llvm-nm) not found under $ANDROID_NDK_HOME/toolchains/llvm/prebuilt"

cp "$build/libkrkrwgpu3.so" "$dist/"

elf="$build/libkrkrwgpu3.so.elf"
"$bin/llvm-readelf" -h -l -d -n -W "$dist/libkrkrwgpu3.so" > "$elf"
grep -q 'Machine:.*AArch64' "$elf" || die "libkrkrwgpu3.so is not AArch64"
awk '$1 == "LOAD" { n++; if ($NF != "0x4000" && $NF != "0x10000") bad = 1 }
     END { if (!n || bad) exit 1 }' "$elf" \
  || die "every LOAD segment must be aligned to 0x4000 or 0x10000"
id=$(awk '/Build ID:/ { print $3; exit }' "$elf")
[[ "$id" =~ ^[0-9a-f]{40}$ ]] || die "invalid or missing Build ID: '$id'"
if grep -Eq 'NEEDED.*\[(libSDL|libaaudio)' "$elf"; then
  die "forbidden DT_NEEDED entry (SDL or libaaudio) in libkrkrwgpu3.so"
fi

symbols="$build/libkrkrwgpu3.so.symbols"
undefined="$build/libkrkrwgpu3.so.undefined"
"$bin/llvm-nm" -D --defined-only "$dist/libkrkrwgpu3.so" > "$symbols"
"$bin/llvm-nm" -D -u "$dist/libkrkrwgpu3.so" > "$undefined"

if grep -q ' SDL_' "$symbols" || grep -q ' SDL_' "$undefined"; then
  die "libkrkrwgpu3.so still defines or imports SDL_ symbols"
fi
if grep -Eq ' (krwg_|kr_rust_)' "$symbols"; then
  die "internal krwg_/kr_rust_ symbols leaked into the public dynamic exports"
fi

require_symbol() {
  local sym=$1 file=$2
  grep -Eq "(^| )${sym}\$" "$file" || die "missing required dynamic symbol: $sym"
}
require_symbol krkrwgpu3_register_stage "$symbols"
for method in offer withdraw; do
  require_symbol "Java_org_tvp_wgpu_SoftwareOutput_${method}" "$symbols"
done
if [[ "$wgpu" == ON ]]; then
  for method in offer withdraw; do
    require_symbol "Java_org_tvp_wgpu_EngineOutput_${method}" "$symbols"
  done
fi
if [[ "$rust" == ON && -f "$build/libkrkrwgpu3.so.sym" ]]; then
  "$bin/llvm-nm" --defined-only "$build/libkrkrwgpu3.so.sym" > "$build/kernel.symbols"
  grep -Eq '(^| )kr_rust_version$' "$build/kernel.symbols" \
    || die "missing kr_rust_version in libkrkrwgpu3.so.sym"
  grep -Eq '(^| )kr_rust_probe$' "$build/kernel.symbols" \
    || die "missing kr_rust_probe in libkrkrwgpu3.so.sym"
fi

script_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd "$script_dir/.." && pwd)
if ! commit=$(git -C "$repo_root" rev-parse HEAD 2>/dev/null); then
  commit=$(git rev-parse HEAD 2>/dev/null) || die "cannot resolve git HEAD"
fi

file_size() {
  wc -c < "$1" | tr -d '[:space:]'
}

{
  echo 'Android arm64-v8a · native host · single library · no SDL runtime dependency'
  echo
  echo 'Platform: Android arm64-v8a (AArch64), native single-library host, no SDL runtime dependency.'
  if [[ "$wgpu" == ON ]]; then
    echo 'Host-facing renderers: wgpu (default) and software (-render=software, startup fallback).'
    echo 'Minimum: Android API 29+ for the native wgpu host (group C); software-only validation host (group D) API 26+; AAudio audio requires Android 8.0 / API 26+ at runtime (library remains loadable on older APIs without audio).'
    echo 'Fallback: wgpu is default; startup/init failure falls back to native software output (-render=software); no GLES/OpenGL/Vulkan/SDL fallback is compiled.'
  else
    echo 'Host-facing renderers: software only (-render=software; default). Native wgpu output is not compiled.'
    echo 'Minimum: Software-only validation host (group D, no wgpu) API 26+; native wgpu host (group C) API 29+; AAudio audio requires Android 8.0 / API 26+ at runtime (library remains loadable on older APIs without audio).'
    echo 'Fallback: software-only (-render=software); native wgpu output is not compiled in this validation build.'
  fi
  if [[ "$rust" == ON ]]; then
    echo 'Rust session/scheduler enabled.'
  fi
  echo "Source: $commit"
  echo 'Host constraints: Java host must load only libkrkrwgpu3.so via System.loadLibrary("krkrwgpu3") and must not require libSDL3.so; it must provide org.tvp.wgpu.EngineOutput/SoftwareOutput JNI targets and the current org.tvp.nativehost.NativeEngineActivity JNI bridge (production TYN host bridge not included yet; see docs/原生宿主交接清单.md).'
  echo
  echo "- libkrkrwgpu3.so · Build ID $id · $(file_size "$dist/libkrkrwgpu3.so") bytes"
  if [[ -f "$build/libkrkrwgpu3.so.sym" ]]; then
    echo "- libkrkrwgpu3.so.sym · $(file_size "$build/libkrkrwgpu3.so.sym") bytes (build tree only, not packaged)"
  fi
  echo '- vcpkg manifest features: (none)'
  echo
  echo "Licenses: [AGPL-3.0](https://github.com/SIRENA-Core/krkrwgpu3-android/blob/$commit/LICENSE), [third-party notices](https://github.com/SIRENA-Core/krkrwgpu3-android/tree/$commit), [Cubism Core](https://github.com/SIRENA-Core/krkrwgpu3-android/blob/$commit/third_party/CubismCore/LICENSE.md). SDL3 is not installed or packaged."
} > "$dist/runtime.md"

if command -v shasum >/dev/null 2>&1; then
  (cd "$dist" && shasum -a 256 libkrkrwgpu3.so > SHA256SUMS)
else
  (cd "$dist" && sha256sum libkrkrwgpu3.so > SHA256SUMS)
fi

stale=$(find "$dist" -maxdepth 1 -iname 'libSDL*' -print)
[[ -z "$stale" ]] || die "dist contains forbidden SDL library: $stale"
check_dist_exact

echo "Packaged $dist/libkrkrwgpu3.so (Build ID $id)"
