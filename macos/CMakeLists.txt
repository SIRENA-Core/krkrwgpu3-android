# macOS desktop host variant (S9). Included from the root CMakeLists when
# APPLE and not ANDROID. Reuses the shared C++ core/plugins/tjs2 source lists,
# the Rust session/scheduler and the wgpu Metal presenter.
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
enable_language(OBJCXX)

option(KR_BUILD_PLUGIN_TESTS "Build host plugin tests" ON)

include(${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/CMakeLists.txt)
include(${CMAKE_CURRENT_SOURCE_DIR}/cpp/plugins/CMakeLists.txt)
include(${CMAKE_CURRENT_SOURCE_DIR}/cpp/tjs2/CMakeLists.txt)

set(MACOS_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/macos)
set(MACOS_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${MACOS_GEN_DIR})

# Exclude the proprietary Live2D/Cubism plugin on macOS (no licensed arm64
# Cubism Core static library is committed; see S9 record).
set(MACOS_PLUGINS_SRC ${KRKRWGPU3_PLUGINS_SRC})
list(FILTER MACOS_PLUGINS_SRC EXCLUDE REGEX "krkrlive2d\\.cpp$")
list(FILTER MACOS_PLUGINS_SRC EXCLUDE REGEX "krkrgles\\.cpp$")
list(FILTER MACOS_PLUGINS_SRC EXCLUDE REGEX "live2d/.*\\.cpp$")
# psdfile needs Boost.Spirit/Phoenix headers; the macOS host uses Homebrew deps
# only and has no Boost, so it is compiled in the Android C/D builds (vcpkg).
list(FILTER MACOS_PLUGINS_SRC EXCLUDE REGEX "psdfile/.*\\.cpp$")

set(MACOS_CORE_SRC ${KRKRWGPU3_CORE_SRC} ${KRKRWGPU3_CORE_FFMPEG_SRC})

# The application entry point is kept out of the shared object library so the
# host plugin tests can reuse every core/plugin/TJS2 object without colliding
# with the macOS `main`.
set(MACOS_MAIN_SRC ${MACOS_SOURCE_DIR}/macos_main.cpp)

set(MACOS_ENVIRON_SRC
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/common/FileStream.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/common/Threads.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/common/PlatformLog.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/common/PlatformInfo.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/common/PlatformTime.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/common/CpuInfo.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/common/HostUiRequests.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/common/HostUi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/common/EngineInput.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ/unix/unix_file.cpp
    ${MACOS_SOURCE_DIR}/macos_output.cpp
    ${MACOS_SOURCE_DIR}/macos_platform.mm
    ${MACOS_SOURCE_DIR}/macos_entry.cpp)

add_library(krkrwgpu3_macos_core OBJECT
    ${MACOS_CORE_SRC}
    ${MACOS_PLUGINS_SRC}
    ${KRKRWGPU3_TJS2_SRC}
    ${MACOS_ENVIRON_SRC})

# The native AppKit/CoreAudio platform layer owns Objective-C objects; compile
# it with ARC so window/delegate/view lifetimes are managed without manual
# retain/release.
set_source_files_properties(${MACOS_SOURCE_DIR}/macos_platform.mm PROPERTIES
    COMPILE_OPTIONS "-fobjc-arc")

set(MACOS_INCLUDE_DIRS
    ${MACOS_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/archive
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/main
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/media/font
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/media/image
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/media/movie
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/media/sound
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/msg
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/render
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/script
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/utils
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/core/utils/math
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/plugins
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/tjs2
    ${CMAKE_CURRENT_SOURCE_DIR}/rust/presenter
    /opt/homebrew/include
    /opt/homebrew/include/freetype2
    /opt/homebrew/include/opus
    /opt/homebrew/include/webp
    /opt/homebrew/include/plutovg)

set(MACOS_COMPILE_DEFINITIONS
    _KRKRWGPU3_LIB=1
    KR_ENABLE_WGPU=1
    KR_WGPU_GPU_MESH=1
    KR_ENABLE_RUST=1
    KR_RUST_SCHEDULER=1
    KR_CXDEC_RUST=1
    _KRKRWGPU3_USE_FFMPEG=1)

target_include_directories(krkrwgpu3_macos_core PRIVATE ${MACOS_INCLUDE_DIRS})
target_compile_definitions(krkrwgpu3_macos_core PRIVATE ${MACOS_COMPILE_DEFINITIONS})

add_executable(krkrwgpu3_macos
    $<TARGET_OBJECTS:krkrwgpu3_macos_core>
    ${MACOS_MAIN_SRC})

# macos_main.cpp is compiled directly by the executable; give it the same
# header search paths and feature definitions as the object library.
target_include_directories(krkrwgpu3_macos PRIVATE ${MACOS_INCLUDE_DIRS})
target_compile_definitions(krkrwgpu3_macos PRIVATE ${MACOS_COMPILE_DEFINITIONS})

# Build the Rust runtime+presenter staticlib for macOS arm64.
set(MAC_PRESENTER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/rust/presenter)
file(GLOB_RECURSE MAC_CXDEC_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/rust/src/cxdec/*.rs")
set(MAC_CARGO_TARGET_DIR ${CMAKE_CURRENT_BINARY_DIR}/cargo-presenter)
set(MAC_PRESENTER_LIB ${MAC_CARGO_TARGET_DIR}/release/libkr_presenter.a)
find_program(MAC_CARGO cargo REQUIRED)
add_custom_command(OUTPUT ${MAC_PRESENTER_LIB}
    COMMAND ${CMAKE_COMMAND} -E env CARGO_TARGET_DIR=${MAC_CARGO_TARGET_DIR}
        ${MAC_CARGO} build --locked --release --features scheduler
    WORKING_DIRECTORY ${MAC_PRESENTER_DIR}
    DEPENDS
        ${MAC_PRESENTER_DIR}/Cargo.toml
        ${MAC_PRESENTER_DIR}/Cargo.lock
        ${MAC_PRESENTER_DIR}/src/lib.rs
        ${MAC_PRESENTER_DIR}/src/gpu.rs
        ${MAC_PRESENTER_DIR}/src/surface.rs
        ${MAC_PRESENTER_DIR}/src/window.wgsl
        ${MAC_PRESENTER_DIR}/src/mesh.wgsl
        ${MAC_PRESENTER_DIR}/src/layer_op.wgsl
        ${CMAKE_CURRENT_SOURCE_DIR}/rust/Cargo.toml
        ${CMAKE_CURRENT_SOURCE_DIR}/rust/src/lib.rs
        ${CMAKE_CURRENT_SOURCE_DIR}/rust/src/session.rs
        ${CMAKE_CURRENT_SOURCE_DIR}/rust/src/ffi.rs
        ${CMAKE_CURRENT_SOURCE_DIR}/rust/src/scheduler.rs
        ${CMAKE_CURRENT_SOURCE_DIR}/rust/src/event.rs
        ${CMAKE_CURRENT_SOURCE_DIR}/rust/src/clock.rs
        ${MAC_CXDEC_SOURCES}
    VERBATIM)
add_custom_target(mac_presenter_build DEPENDS ${MAC_PRESENTER_LIB})
add_dependencies(krkrwgpu3_macos mac_presenter_build)

find_library(COCOA_FRAMEWORK Cocoa REQUIRED)
find_library(METAL_FRAMEWORK Metal REQUIRED)
find_library(QUARTZCORE_FRAMEWORK QuartzCore REQUIRED)
find_library(AUDIOTOOLBOX_FRAMEWORK AudioToolbox REQUIRED)
find_library(COREAUDIO_FRAMEWORK CoreAudio REQUIRED)
find_library(COREGRAPHICS_FRAMEWORK CoreGraphics REQUIRED)
find_library(IMAGEIO_FRAMEWORK ImageIO REQUIRED)
find_library(COREVIDEO_FRAMEWORK CoreVideo REQUIRED)
find_library(FOUNDATION_FRAMEWORK Foundation REQUIRED)
find_library(IOKIT_FRAMEWORK IOKit REQUIRED)

set(MACOS_LINK_LIBRARIES
    ${MAC_PRESENTER_LIB}
    avformat avcodec avutil swresample swscale
    png freetype jpeg turbojpeg
    vorbis vorbisfile vorbisenc ogg
    opus opusfile
    webp webpdemux webpdecoder sharpyuv
    onig plutovg z expat lz4
    ${COCOA_FRAMEWORK}
    ${METAL_FRAMEWORK}
    ${QUARTZCORE_FRAMEWORK}
    ${AUDIOTOOLBOX_FRAMEWORK}
    ${COREAUDIO_FRAMEWORK}
    ${COREGRAPHICS_FRAMEWORK}
    ${IMAGEIO_FRAMEWORK}
    ${COREVIDEO_FRAMEWORK}
    ${FOUNDATION_FRAMEWORK}
    ${IOKIT_FRAMEWORK}
    iconv)

target_link_libraries(krkrwgpu3_macos PRIVATE ${MACOS_LINK_LIBRARIES})
target_link_directories(krkrwgpu3_macos PRIVATE /opt/homebrew/lib)
target_link_options(krkrwgpu3_macos PRIVATE
    -Wl,-rpath,/opt/homebrew/lib
    -Wl,-rpath,@executable_path/../lib)

# Copy runtime resources next to the executable for GetResourceStream().
file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/Res DESTINATION ${CMAKE_CURRENT_BINARY_DIR})

# Host plugin unit tests (Phase 6). They link the same core objects as the
# macOS executable so the ported kirikiroid2-web plugin tests exercise the
# real core/plugin code without duplicating compilation.
if(KR_BUILD_PLUGIN_TESTS)
    enable_testing()
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/tests/plugin-tests
                     ${CMAKE_CURRENT_BINARY_DIR}/plugin-tests)
endif()
