cmake_minimum_required(VERSION 3.28)

# S9 second-platform macOS Metal host variant. Kept separate from the Android
# build path so either platform can be withdrawn independently.
if(APPLE AND NOT ANDROID)
    project(krkrwgpu3_macos VERSION "0.0.6" LANGUAGES C CXX)
    include(${CMAKE_CURRENT_SOURCE_DIR}/macos/CMakeLists.txt)
    return()
endif()

#
# 1. 准备阶段
#

# Android build. Other platform entry points are intentionally isolated in
# macos/ (S9) for now.
if(NOT ANDROID)
    message(FATAL_ERROR "This fork only supports Android builds (and the macOS host variant).")
endif()

if (ANDROID_ABI MATCHES "arm64-v8a")
    set(VCPKG_TARGET_TRIPLET "arm64-android" CACHE STRING "" FORCE)
elseif(ANDROID_ABI MATCHES "armeabi-v7a")
    set(VCPKG_TARGET_TRIPLET "arm-android" CACHE STRING "" FORCE)
elseif(ANDROID_ABI MATCHES "x86_64")
    set(VCPKG_TARGET_TRIPLET "x64-android" CACHE STRING "" FORCE)
else()
    message(FATAL_ERROR "安卓当前仅支持arm64-v8a、armeabi-v7a和x86_64架构")
endif()

if(NOT CMAKE_ANDROID_NDK)
    if(DEFINED ENV{ANDROID_NDK_HOME} AND NOT "$ENV{ANDROID_NDK_HOME}" STREQUAL "")
        set(CMAKE_ANDROID_NDK "$ENV{ANDROID_NDK_HOME}")
    elseif(DEFINED ENV{ANDROID_NDK_ROOT} AND NOT "$ENV{ANDROID_NDK_ROOT}" STREQUAL "")
        set(CMAKE_ANDROID_NDK "$ENV{ANDROID_NDK_ROOT}")
    elseif(VCPKG_CHAINLOAD_TOOLCHAIN_FILE)
        get_filename_component(_krkr_android_cmake_dir "${VCPKG_CHAINLOAD_TOOLCHAIN_FILE}" DIRECTORY)
        get_filename_component(_krkr_android_build_dir "${_krkr_android_cmake_dir}" DIRECTORY)
        get_filename_component(CMAKE_ANDROID_NDK "${_krkr_android_build_dir}" DIRECTORY)
    endif()
endif()
if(NOT CMAKE_ANDROID_NDK)
    message(FATAL_ERROR "Android NDK not found. Set CMAKE_ANDROID_NDK, ANDROID_NDK_HOME, or ANDROID_NDK_ROOT.")
endif()
set(ENV{ANDROID_NDK_HOME} "${CMAKE_ANDROID_NDK}")
if(NOT VCPKG_CHAINLOAD_TOOLCHAIN_FILE)
    set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "${CMAKE_ANDROID_NDK}/build/cmake/android.toolchain.cmake")
endif()
if(DEFINED ENV{VCPKG_ROOT} AND NOT "$ENV{VCPKG_ROOT}" STREQUAL "")
    set(_krkr_vcpkg_root "$ENV{VCPKG_ROOT}")
elseif(EXISTS "${CMAKE_SOURCE_DIR}/../vcpkg/scripts/buildsystems/vcpkg.cmake")
    get_filename_component(_krkr_vcpkg_root "${CMAKE_SOURCE_DIR}/../vcpkg" ABSOLUTE)
else()
    set(_krkr_vcpkg_root "")
endif()
if(NOT _krkr_vcpkg_root)
    message(FATAL_ERROR "vcpkg not found. Set VCPKG_ROOT or place vcpkg next to this repository.")
endif()
set(CMAKE_TOOLCHAIN_FILE "${_krkr_vcpkg_root}/scripts/buildsystems/vcpkg.cmake")

# 视频解码后端: ON=FFmpeg, OFF=系统API(MediaFoundation/MediaCodec)
# 感觉没必要禁用，OFF的实现基本没用༼ ༎ຶ ෴ ༎ຶ༽
option(USE_FFMPEG "Use FFmpeg for video/audio decoding (OFF fallback is legacy/unverified)" ON)

option(KR_ENABLE_RUST "Enable experimental arm64 Rust scheduler ABI probe" OFF)
set(KR_RUST_ACTIVE OFF)
if(KR_ENABLE_RUST AND ANDROID_ABI STREQUAL "arm64-v8a")
    set(KR_RUST_ACTIVE ON)
endif()
message(STATUS "krkrwgpu3 ${ANDROID_ABI}: Rust scheduler ABI probe = ${KR_RUST_ACTIVE}")

option(KR_RUST_SCHEDULER "Use Rust frame scheduler in Rust builds" ON)
set(KR_RUST_SCHEDULER_ACTIVE OFF)
if(KR_RUST_ACTIVE AND KR_RUST_SCHEDULER)
    set(KR_RUST_SCHEDULER_ACTIVE ON)
endif()
message(STATUS "krkrwgpu3 ${ANDROID_ABI}: Rust frame scheduler = ${KR_RUST_SCHEDULER_ACTIVE}")

option(KR_RUST_LOOP "Legacy A/B: Rust-driven SDL main loop variant (frozen/unverified)" OFF)
option(KR_NATIVE_HOST "Android native test host (no SDL window/input/Java glue)" OFF)
if(KR_RUST_LOOP AND NOT KR_RUST_SCHEDULER_ACTIVE)
    message(FATAL_ERROR
        "KR_RUST_LOOP requires arm64 KR_ENABLE_RUST=ON and KR_RUST_SCHEDULER=ON "
        "(effective combination: KR_RUST_ACTIVE=${KR_RUST_ACTIVE}, "
        "KR_RUST_SCHEDULER_ACTIVE=${KR_RUST_SCHEDULER_ACTIVE})")
endif()
if(KR_RUST_LOOP)
    message(STATUS "krkrwgpu3 ${ANDROID_ABI}: Rust-driven SDL main loop = ON")
endif()

option(KR_ENABLE_VULKAN "Legacy A/B: experimental SDL3 Vulkan compositor (frozen/unverified)" OFF)
option(KR_ENABLE_WGPU "Experimental arm64 wgpu compositor for the native output host (OFF builds software-only group D)" OFF)
option(KR_WGPU_GPU_MESH "wgpu GPU mesh/mask/target rendering in the legacy compositor (OFF keeps its CPU path)" ON)
set(KR_WGPU_ACTIVE OFF)
if(KR_ENABLE_WGPU AND ANDROID_ABI STREQUAL "arm64-v8a")
    if(KR_ENABLE_VULKAN)
        message(FATAL_ERROR "Build the wgpu experiment separately from SDL_GPU")
    endif()
    set(KR_WGPU_ACTIVE ON)
endif()
message(STATUS "krkrwgpu3 ${ANDROID_ABI}: wgpu = ${KR_WGPU_ACTIVE}")

# Group C/D: standalone Android native single-library host (no SDL).
# Group C (KR_ENABLE_WGPU=ON) renders through wgpu with native software fallback;
# group D (KR_ENABLE_WGPU=OFF) is the software-only validation host. Both use
# their own engine loop driven by the Rust session/scheduler, so the SDL
# main-loop macro and the SDL_GPU Vulkan path must stay disabled. KR_NATIVE_HOST=ON
# forces USE_SDL3=OFF and an empty vcpkg manifest feature set, so no SDL3 is
# installed or linked; legacy A/B compatibility builds keep SDL3.
set(KR_NATIVE_HOST_ACTIVE OFF)
if(KR_NATIVE_HOST)
    if(NOT ANDROID_ABI STREQUAL "arm64-v8a" OR NOT KR_RUST_ACTIVE
       OR NOT KR_RUST_SCHEDULER_ACTIVE OR KR_ENABLE_VULKAN OR KR_RUST_LOOP)
        message(FATAL_ERROR
            "KR_NATIVE_HOST requires arm64-v8a, KR_ENABLE_RUST=ON, "
            "KR_RUST_SCHEDULER=ON, KR_ENABLE_VULKAN=OFF and KR_RUST_LOOP=OFF "
            "(KR_ENABLE_WGPU=ON selects group C wgpu output, OFF selects "
            "software-only group D; effective combination: ANDROID_ABI=${ANDROID_ABI}, "
            "KR_RUST_ACTIVE=${KR_RUST_ACTIVE}, "
            "KR_RUST_SCHEDULER_ACTIVE=${KR_RUST_SCHEDULER_ACTIVE}, "
            "KR_WGPU_ACTIVE=${KR_WGPU_ACTIVE}, "
            "KR_ENABLE_VULKAN=${KR_ENABLE_VULKAN}, KR_RUST_LOOP=${KR_RUST_LOOP})")
    endif()
    set(KR_NATIVE_HOST_ACTIVE ON)
endif()
message(STATUS "krkrwgpu3 ${ANDROID_ABI}: native host = ${KR_NATIVE_HOST_ACTIVE} (wgpu output = ${KR_WGPU_ACTIVE})")

# Decide the platform and vcpkg manifest features before project() so the
# vcpkg toolchain resolves a dependency tree without SDL for the native host.
# A/B compatibility builds enable the "sdl" feature; only the legacy SDL_GPU
# comparison build enables SDL's "vulkan" feature.
if(KR_NATIVE_HOST_ACTIVE)
    set(USE_SDL3 OFF CACHE BOOL "Use SDL3" FORCE)
else()
    set(USE_SDL3 ON CACHE BOOL "Use SDL3" FORCE)
endif()
set(VCPKG_MANIFEST_FEATURES "")
if(NOT KR_NATIVE_HOST_ACTIVE)
    list(APPEND VCPKG_MANIFEST_FEATURES sdl)
    if(KR_ENABLE_VULKAN)
        list(APPEND VCPKG_MANIFEST_FEATURES vulkan)
    endif()
endif()
message(STATUS "krkrwgpu3 ${ANDROID_ABI}: USE_SDL3=${USE_SDL3} vcpkg features=[${VCPKG_MANIFEST_FEATURES}]")

# 建立项目
project(krkrwgpu3 VERSION "0.0.6" LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_definitions(
    -D_KRKRWGPU3_ANDROID=1
    -D_KRKRWGPU3_LIB=1
)
set(KR_ENABLE_GL_RENDERER OFF)
if(KR_NATIVE_HOST_ACTIVE)
    add_definitions(-DKR_NATIVE_HOST=1)
else()
    set(KR_ENABLE_GL_RENDERER ON)
    add_definitions(-DKR_ENABLE_GL_RENDERER=1)
endif()

# Android 16 KB page size 兼容：NDK 构建默认可能按 4 KB 对齐，
# 显式对齐到 16 KB，否则 libkrkrwgpu3.so 无法在 16 KB 页设备上加载。
add_link_options(-Wl,-z,max-page-size=16384)

#
# 2. 区分编译
#

include(${CMAKE_CURRENT_SOURCE_DIR}/cpp/cmake_main.txt)
