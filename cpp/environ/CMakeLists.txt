set(KRKRSDL_ENVIRON_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ)

# Android-only environment. Keep SDL3 and the Unix file adapter used by Android.
set(KRKRSDL_SDL_NAME sdl3)
if(KR_NATIVE_HOST)
    # Group C standalone native host. No SDL sources, headers or dynamic
    # dependency: platform time/log/CPU/locale/screen/URL services come from
    # cpp/environ/common, and file/thread/audio have SDL-free implementations
    # under cpp/environ/native. SDL video, events, window, input and Java glue
    # (android_core/sdl3_entry/sdl3_platform/sdl3_pump/sdl3_dialog/
    # EngineSession) are excluded.
    set(KRKRSDL_ENVIRON_SRC
        ${KRKRSDL_ENVIRON_PATH}/native/native_file.cpp
        ${KRKRSDL_ENVIRON_PATH}/native/native_thread.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformLog.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformInfo.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformTime.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/CpuInfo.cpp
        ${KRKRSDL_ENVIRON_PATH}/native/native_audio.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/EngineInput.cpp
        ${KRKRSDL_ENVIRON_PATH}/unix/unix_file.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/native/native_core.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/native/native_pump.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/native/native_session.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/native/native_entry.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/native/native_jni.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/native/native_ui.cpp
    )
else()
    # A/B SDL hosts share the same SDL-free platform services from common/.
    set(KRKRSDL_ENVIRON_SRC
        ${KRKRSDL_ENVIRON_PATH}/android/android_core.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/EngineInput.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformLog.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformInfo.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformTime.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/CpuInfo.cpp
        ${KRKRSDL_ENVIRON_PATH}/unix/unix_file.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_dialog.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/EngineSession.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_entry.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_platform.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_pump.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_file.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_thread.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_audio.cpp
    )
endif()

if(NOT USE_FFMPEG)
    list(APPEND KRKRSDL_ENVIRON_SRC ${KRKRSDL_ENVIRON_PATH}/android/android_video.cpp)
endif()
