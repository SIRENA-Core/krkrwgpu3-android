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

[[ -f "$build/libkrkrsdl3.so" ]] || die "missing $build/libkrkrsdl3.so"
mkdir -p "$dist"

stale=$(find "$dist" -maxdepth 1 -iname 'libSDL*' -print)
[[ -z "$stale" ]] || die "dist contains forbidden SDL library: $stale"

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

cp "$build/libkrkrsdl3.so" "$dist/"

elf="$build/libkrkrsdl3.so.elf"
"$bin/llvm-readelf" -h -l -d -n -W "$dist/libkrkrsdl3.so" > "$elf"
grep -q 'Machine:.*AArch64' "$elf" || die "libkrkrsdl3.so is not AArch64"
awk '$1 == "LOAD" { n++; if ($NF != "0x4000" && $NF != "0x10000") bad = 1 }
     END { if (!n || bad) exit 1 }' "$elf" \
  || die "every LOAD segment must be aligned to 0x4000 or 0x10000"
id=$(awk '/Build ID:/ { print $3; exit }' "$elf")
[[ "$id" =~ ^[0-9a-f]{40}$ ]] || die "invalid or missing Build ID: '$id'"
if grep -Eq 'NEEDED.*\[(libSDL|libaaudio)' "$elf"; then
  die "forbidden DT_NEEDED entry (SDL or libaaudio) in libkrkrsdl3.so"
fi

symbols="$build/libkrkrsdl3.so.symbols"
undefined="$build/libkrkrsdl3.so.undefined"
"$bin/llvm-nm" -D --defined-only "$dist/libkrkrsdl3.so" > "$symbols"
"$bin/llvm-nm" -D -u "$dist/libkrkrsdl3.so" > "$undefined"

if grep -q ' SDL_' "$symbols" || grep -q ' SDL_' "$undefined"; then
  die "libkrkrsdl3.so still defines or imports SDL_ symbols"
fi
if grep -Eq ' (krwg_|kr_rust_)' "$symbols"; then
  die "internal krwg_/kr_rust_ symbols leaked into the public dynamic exports"
fi

require_symbol() {
  local sym=$1 file=$2
  grep -Eq "(^| )${sym}\$" "$file" || die "missing required dynamic symbol: $sym"
}
require_symbol krkrsdl3_register_stage "$symbols"
for method in offer withdraw; do
  require_symbol "Java_org_tvp_wgpu_SoftwareOutput_${method}" "$symbols"
done
if [[ "$wgpu" == ON ]]; then
  for method in offer withdraw; do
    require_symbol "Java_org_tvp_wgpu_EngineOutput_${method}" "$symbols"
  done
fi
if [[ "$rust" == ON && -f "$build/libkrkrsdl3.so.sym" ]]; then
  "$bin/llvm-nm" --defined-only "$build/libkrkrsdl3.so.sym" > "$build/kernel.symbols"
  grep -Eq '(^| )kr_rust_version$' "$build/kernel.symbols" \
    || die "missing kr_rust_version in libkrkrsdl3.so.sym"
  grep -Eq '(^| )kr_rust_probe$' "$build/kernel.symbols" \
    || die "missing kr_rust_probe in libkrkrsdl3.so.sym"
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
  if [[ "$wgpu" == ON ]]; then
    echo 'Host-facing renderers: wgpu (default) and software (-render=software, startup fallback).'
  else
    echo 'Host-facing renderers: software only (-render=software; default). Native wgpu output is not compiled.'
  fi
  if [[ "$rust" == ON ]]; then
    echo 'Rust session/scheduler enabled.'
  fi
  echo "Source: $commit"
  echo
  echo "- libkrkrsdl3.so · Build ID $id · $(file_size "$dist/libkrkrsdl3.so") bytes"
  if [[ -f "$build/libkrkrsdl3.so.sym" ]]; then
    echo "- libkrkrsdl3.so.sym · $(file_size "$build/libkrkrsdl3.so.sym") bytes (build tree only, not packaged)"
  fi
  echo '- vcpkg manifest features: (none)'
  echo
  echo "Licenses: [engine and bundled dependencies](https://github.com/SIRENA-Core/krsdl3-android/tree/$commit), [Cubism Core](https://github.com/SIRENA-Core/krsdl3-android/blob/$commit/third_party/CubismCore/LICENSE.md). SDL3 is not installed or packaged."
} > "$dist/runtime.md"

if command -v shasum >/dev/null 2>&1; then
  (cd "$dist" && shasum -a 256 libkrkrsdl3.so > SHA256SUMS)
else
  (cd "$dist" && sha256sum libkrkrsdl3.so > SHA256SUMS)
fi

stale=$(find "$dist" -maxdepth 1 -iname 'libSDL*' -print)
[[ -z "$stale" ]] || die "dist contains forbidden SDL library: $stale"

echo "Packaged $dist/libkrkrsdl3.so (Build ID $id)"
