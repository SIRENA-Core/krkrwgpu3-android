#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")"
: "${ANDROID_NDK_HOME:?}" "${NATIVE_LIBS:?}"
jni="$NATIVE_LIBS/arm64-v8a"
mkdir -p "$jni"
target=aarch64-linux-android
(cd ../../rust/presenter && cargo build --locked --release --target "$target" --target-dir target)
compiler=("$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin/aarch64-linux-android28-clang++)
"${compiler[0]}" -std=c++17 -O2 -fPIC -shared -static-libstdc++ -I../../rust/presenter \
    probe.cpp "../../rust/presenter/target/$target/release/libkr_presenter.a" \
    -landroid -llog -ldl -lm -Wl,--build-id=sha1 -Wl,--exclude-libs,ALL \
    -Wl,-z,max-page-size=16384 -Wl,--no-undefined -o "$jni/libnativeprobe.so"
../../android/gradlew -p host assembleDebug --no-daemon
