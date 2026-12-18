set(KRKRSDL_ENVIRON_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cpp/environ)

# Android-only environment. Keep SDL3 and the Unix file adapter used by Android.
set(KRKRSDL_SDL_NAME sdl3)
set(KRKRSDL_ENVIRON_SRC
    ${KRKRSDL_ENVIRON_PATH}/Platform.cpp
    ${KRKRSDL_ENVIRON_PATH}/android/android_core.cpp
    ${KRKRSDL_ENVIRON_PATH}/common/EngineInput.cpp
    ${KRKRSDL_ENVIRON_PATH}/unix/unix_file.cpp
    ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_dialog.cpp
    ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_utils.cpp
    ${KRKRSDL_ENVIRON_PATH}/sdl3/EngineSession.cpp
    ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_entry.cpp
    ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_platform.cpp
    ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_pump.cpp
    ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_file.cpp
    ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_thread.cpp
    ${KRKRSDL_ENVIRON_PATH}/sdl3/sdl3_audio.cpp
)

if(NOT USE_FFMPEG)
    list(APPEND KRKRSDL_ENVIRON_SRC ${KRKRSDL_ENVIRON_PATH}/android/android_video.cpp)
endif()
