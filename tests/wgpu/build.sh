#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")"
: "${ANDROID_NDK_HOME:?}" "${SDL_PREFIX:?}" "${PROBE_BUILD:?}"
export PROBE_LIBS="$PROBE_BUILD/libs"
jni="$PROBE_LIBS/arm64-v8a"
mkdir -p "$jni"
cp "$SDL_PREFIX/lib/libSDL3.so" "$jni/"
cargo build --locked --target-dir "$PROBE_BUILD/cargo" --target aarch64-linux-android --release
compiler=("$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin/aarch64-linux-android28-clang++)
"${compiler[0]}" -std=c++17 -O2 -fPIC -shared -static-libstdc++ -I../../cpp/environ \
    -I"$SDL_PREFIX/include" probe.cpp -L"$jni" -lSDL3 -lm \
    "$PROBE_BUILD/cargo/aarch64-linux-android/release/libkr_surface_probe.a" \
    -Wl,--build-id=sha1 -lGLESv3 -lmediandk -landroid -llog -ldl -Wl,--exclude-libs,ALL -Wl,-z,max-page-size=16384 -Wl,--no-undefined \
    -o "$jni/libsurfaceprobe.so"
../../android/gradlew -p host assembleDebug --no-daemon
