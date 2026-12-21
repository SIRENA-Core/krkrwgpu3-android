set(KRKRWGPU3_ENVIRON_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ)

# Android-only environment. Keep SDL3 and the Unix file adapter used by Android.
set(KRKRWGPU3_SDL_NAME sdl3)
if(KR_NATIVE_HOST)
    # Group C standalone native host. No SDL sources, headers or dynamic
    # dependency: platform time/log/CPU/locale/screen/URL/thread/file/UI
    # services come from cpp/environ/common, audio uses the shared SDL-free
    # AAudio backend (android/audio_aaudio.cpp, dlopen'd at runtime) and the
    # request-based UI backend lives in android/native/native_ui.cpp. SDL
    # video, events, window, input and Java glue
    # (android_core/android_host_ui/sdl3_entry/sdl3_platform/sdl3_pump/
    # EngineSession) are excluded.
    set(KRKRWGPU3_ENVIRON_SRC
        ${KRKRWGPU3_ENVIRON_PATH}/common/FileStream.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/Threads.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/PlatformLog.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/PlatformInfo.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/PlatformTime.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/CpuInfo.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/HostUiRequests.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/HostUi.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/audio_aaudio.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/software_output.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/EngineInput.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/unix/unix_file.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/native/native_core.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/native/native_pump.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/native/native_session.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/native/native_entry.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/native/native_jni.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/native/native_ui.cpp
    )
else()
    # A/B SDL hosts share the same SDL-free platform services from common/.
    # Audio output is the shared SDL-free AAudio backend (no SDL_INIT_AUDIO).
    # Android UI/JNI is handled by android_host_ui.cpp (Java HostUiBridge) and
    # sdl3_dialog.cpp has been removed.
    set(KRKRWGPU3_ENVIRON_SRC
        ${KRKRWGPU3_ENVIRON_PATH}/android/android_core.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/android_host_ui.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/EngineInput.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/PlatformLog.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/PlatformInfo.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/PlatformTime.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/CpuInfo.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/Threads.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/FileStream.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/HostUiRequests.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/common/HostUi.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/unix/unix_file.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/sdl3/EngineSession.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/sdl3/sdl3_entry.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/sdl3/sdl3_platform.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/sdl3/sdl3_pump.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/audio_aaudio.cpp
        ${KRKRWGPU3_ENVIRON_PATH}/android/software_output.cpp
    )
endif()

if(ANDROID_PLATFORM MATCHES "^android-(1[0-9]|2[0-7])$")
    list(APPEND KRKRWGPU3_ENVIRON_SRC ${KRKRWGPU3_ENVIRON_PATH}/android/glob_compat.cpp)
endif()

if(NOT USE_FFMPEG)
    list(APPEND KRKRWGPU3_ENVIRON_SRC ${KRKRWGPU3_ENVIRON_PATH}/android/android_video.cpp)
endif()
