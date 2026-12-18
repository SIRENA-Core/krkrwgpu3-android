set(KRKRSDL_ENVIRON_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ)

# Android-only environment. Keep SDL3 and the Unix file adapter used by Android.
set(KRKRSDL_SDL_NAME sdl3)
if(KR_NATIVE_HOST)
    # Group C standalone native host. No SDL sources, headers or dynamic
    # dependency: platform time/log/CPU/locale/screen/URL/thread/file/UI
    # services come from cpp/environ/common, audio uses the shared SDL-free
    # AAudio backend (android/audio_aaudio.cpp, dlopen'd at runtime) and the
    # request-based UI backend lives in android/native/native_ui.cpp. SDL
    # video, events, window, input and Java glue
    # (android_core/android_host_ui/sdl3_entry/sdl3_platform/sdl3_pump/
    # EngineSession) are excluded.
    set(KRKRSDL_ENVIRON_SRC
        ${KRKRSDL_ENVIRON_PATH}/common/FileStream.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/Threads.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformLog.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformInfo.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformTime.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/CpuInfo.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/HostUiRequests.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/HostUi.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/audio_aaudio.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/software_output.cpp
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
    # Audio output is the shared SDL-free AAudio backend (no SDL_INIT_AUDIO).
    # Android UI/JNI is handled by android_host_ui.cpp (Java HostUiBridge) and
    # sdl3_dialog.cpp has been removed.
    set(KRKRSDL_ENVIRON_SRC
        ${KRKRSDL_ENVIRON_PATH}/android/android_core.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/android_host_ui.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/EngineInput.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformLog.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformInfo.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/PlatformTime.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/CpuInfo.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/Threads.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/FileStream.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/HostUiRequests.cpp
        ${KRKRSDL_ENVIRON_PATH}/common/HostUi.cpp
        ${KRKRSDL_ENVIRON_PATH}/unix/unix_file.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/EngineSession.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_entry.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_platform.cpp
        ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_pump.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/audio_aaudio.cpp
        ${KRKRSDL_ENVIRON_PATH}/android/software_output.cpp
    )
endif()

if(ANDROID_PLATFORM MATCHES "^android-(1[0-9]|2[0-7])$")
    list(APPEND KRKRSDL_ENVIRON_SRC ${KRKRSDL_ENVIRON_PATH}/android/glob_compat.cpp)
endif()

if(NOT USE_FFMPEG)
    list(APPEND KRKRSDL_ENVIRON_SRC ${KRKRSDL_ENVIRON_PATH}/android/android_video.cpp)
endif()
