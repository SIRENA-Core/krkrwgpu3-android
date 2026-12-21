#!/usr/bin/env bash
# Run from the repository root after building the Release target.
set -euo pipefail
build=${1:?build directory}
dist=${2:?output directory}
bin="${ANDROID_NDK_HOME:?}/toolchains/llvm/prebuilt/$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64/bin"
mkdir -p "$dist"
cp "$build/libkrkrwgpu3.so" "$dist/"
"$bin/llvm-strip" --strip-unneeded -o "$dist/libSDL3.so" "$build/vcpkg_installed/arm64-android/lib/libSDL3.so"
"$bin/aarch64-linux-android28-clang" -std=c11 -Wall -Wextra -Werror tests/render/stage_contract.c \
  -L"$dist" -lkrkrwgpu3 -o "$build/stage_contract"
{
  echo 'Android arm64-v8a · API 28 · NDK 28.0.13004108 · GLES stage ABI V1'
  echo
  if grep -q '^KR_ENABLE_VULKAN:BOOL=ON$' "$build/CMakeCache.txt"; then
    echo 'Internal SDL_GPU Vulkan comparison build (-render=vulkan; legacy opengl/software kept).'
  fi
  if grep -q '^KR_ENABLE_WGPU:BOOL=ON$' "$build/CMakeCache.txt"; then
    echo 'Host-facing renderers: wgpu (default) and software (-render=software, fallback). Output binding requires EngineOutput (API 29+).'
  fi
  if grep -q '^KR_ENABLE_RUST:BOOL=ON$' "$build/CMakeCache.txt"; then
    echo 'Experimental Rust ABI probe enabled. Test only.'
    "$bin/llvm-nm" --defined-only "$build/libkrkrwgpu3.so.sym" > "$build/kernel.symbols"
    grep -q ' kr_rust_version$' "$build/kernel.symbols"
    grep -q ' kr_rust_probe$' "$build/kernel.symbols"
  fi
  echo "Source: $(git rev-parse HEAD)"
  echo
  for lib in libkrkrwgpu3.so libSDL3.so; do
    "$bin/llvm-readelf" -h -l -d -n -W "$dist/$lib" > "$build/$lib.elf"
    grep -q 'Machine:.*AArch64' "$build/$lib.elf"
    awk '$1=="LOAD" {n++; if ($NF!="0x4000" && $NF!="0x10000") exit 1} END {if (!n) exit 1}' "$build/$lib.elf"
    id=$(awk '/Build ID:/ {print $3}' "$build/$lib.elf")
    [[ "$id" =~ ^[0-9a-f]{40}$ ]]
    echo "- $lib · Build ID $id"
    "$bin/llvm-nm" -D --defined-only "$dist/$lib" > "$build/$lib.symbols"
  done
  grep -q 'NEEDED.*\[libSDL3.so\]' "$build/libkrkrwgpu3.so.elf"
  grep -q ' krkrwgpu3_register_stage$' "$build/libkrkrwgpu3.so.symbols"
  if grep -q '^KR_ENABLE_WGPU:BOOL=ON$' "$build/CMakeCache.txt"; then
    for method in offer withdraw; do
      grep -q " Java_org_tvp_wgpu_EngineOutput_${method}$" "$build/libkrkrwgpu3.so.symbols"
    done
  fi
  if grep -Eq ' (krwg_|kr_rust_)' "$build/libkrkrwgpu3.so.symbols"; then
    echo 'Internal Rust symbols leaked into the public ABI' >&2
    exit 1
  fi
  grep -q ' SDL_main$' "$build/libkrkrwgpu3.so.symbols"
  if grep -q '^KR_ENABLE_VULKAN:BOOL=ON$' "$build/CMakeCache.txt"; then
    grep -Eq ' SDL_GetGPURendererDevice(@@.*)?$' "$build/libSDL3.so.symbols"
    grep -q '^Feature: vulkan$' "$build/vcpkg_installed/vcpkg/status"
  fi
  grep -q ' SDL_GL_SwapWindow' "$build/libSDL3.so.symbols"
  echo
  echo "Licenses: [AGPL-3.0](https://github.com/SIRENA-Core/krkrwgpu3-android/blob/$(git rev-parse HEAD)/LICENSE), [third-party notices](https://github.com/SIRENA-Core/krkrwgpu3-android/tree/$(git rev-parse HEAD)), [SDL3](https://github.com/libsdl-org/SDL/blob/release-3.4.12/LICENSE.txt), [Cubism Core](https://github.com/SIRENA-Core/krkrwgpu3-android/blob/$(git rev-parse HEAD)/third_party/CubismCore/LICENSE.md)"
} > "$dist/runtime.md"
(cd "$dist" && shasum -a 256 libkrkrwgpu3.so libSDL3.so > SHA256SUMS)
