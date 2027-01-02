# Opt in with -DCMAKE_PROJECT_krkrwgpu3_INCLUDE=<absolute path to this file>.
function(add_render_contracts)
    add_executable(mesh_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/mesh_contract.cpp")
    target_compile_options(mesh_contract PRIVATE -UNDEBUG)
    target_link_libraries(mesh_contract PRIVATE krkrwgpu3)
    if(KR_WGPU_ACTIVE)
        add_executable(wgpu_shader_contract EXCLUDE_FROM_ALL
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/wgpu_shader_contract.cpp")
        target_include_directories(wgpu_shader_contract PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/presenter")
        target_link_libraries(wgpu_shader_contract PRIVATE kr_presenter log)
    endif()
    add_executable(renderer_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/renderer_contract.cpp")
    if(KR_WGPU_ACTIVE)
        target_compile_definitions(renderer_contract PRIVATE KR_CONTRACT_WGPU=1)
    elseif(KR_ENABLE_VULKAN)
        target_compile_definitions(renderer_contract PRIVATE KR_CONTRACT_VULKAN=1)
    endif()
    target_link_libraries(renderer_contract PRIVATE krkrwgpu3)
    add_executable(stage_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/stage_contract.c")
    target_compile_options(stage_contract PRIVATE -UNDEBUG)
    target_link_libraries(stage_contract PRIVATE krkrwgpu3)
    if(NOT KR_RUST_LOOP AND NOT KR_NATIVE_HOST)
        add_executable(session_contract EXCLUDE_FROM_ALL
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../session/session_contract.cpp")
        target_compile_options(session_contract PRIVATE -UNDEBUG)
        target_link_libraries(session_contract PRIVATE krkrwgpu3 SDL3::SDL3)
    endif()
    add_executable(file_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../session/file_contract.cpp")
    target_compile_options(file_contract PRIVATE -UNDEBUG)
    target_link_libraries(file_contract PRIVATE krkrwgpu3)
    add_executable(layer_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../core/layer_contract.cpp")
    target_compile_options(layer_contract PRIVATE -UNDEBUG)
    target_link_libraries(layer_contract PRIVATE krkrwgpu3)
    add_executable(render_font_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../core/render_font_contract.cpp")
    target_compile_options(render_font_contract PRIVATE -UNDEBUG)
    if(KR_WGPU_ACTIVE)
        target_compile_definitions(render_font_contract PRIVATE KR_CONTRACT_WGPU=1)
        target_include_directories(render_font_contract PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/presenter")
        add_executable(mesh_stride_contract EXCLUDE_FROM_ALL
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../core/mesh_stride_contract.cpp")
        target_compile_options(mesh_stride_contract PRIVATE -UNDEBUG)
        target_compile_definitions(mesh_stride_contract PRIVATE KR_CONTRACT_WGPU=1)
        target_include_directories(mesh_stride_contract PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/presenter")
        target_link_libraries(mesh_stride_contract PRIVATE krkrwgpu3)
    endif()
    target_link_libraries(render_font_contract PRIVATE krkrwgpu3)
    add_executable(path_gradient_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../core/path_gradient_contract.cpp")
    target_compile_options(path_gradient_contract PRIVATE -UNDEBUG)
    target_link_libraries(path_gradient_contract PRIVATE krkrwgpu3 plutovg::plutovg)
    add_executable(debug_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../core/debug_contract.cpp")
    target_compile_options(debug_contract PRIVATE -UNDEBUG)
    target_link_libraries(debug_contract PRIVATE krkrwgpu3)
    add_executable(archive_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../core/archive_contract.cpp")
    target_compile_options(archive_contract PRIVATE -UNDEBUG)
    target_link_libraries(archive_contract PRIVATE krkrwgpu3)
    add_executable(startup_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../core/startup_contract.cpp")
    target_compile_options(startup_contract PRIVATE -UNDEBUG)
    target_link_libraries(startup_contract PRIVATE krkrwgpu3)
    if(KR_NATIVE_HOST)
        add_executable(pump_contract EXCLUDE_FROM_ALL
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../nativehost/pump_contract.cpp"
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/environ/android/native/native_pump.cpp")
        target_include_directories(pump_contract PRIVATE
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/environ")
        if(KR_WGPU_ACTIVE)
            target_link_libraries(pump_contract PRIVATE kr_presenter android log dl)
        else()
            target_link_libraries(pump_contract PRIVATE kr_runtime log dl)
        endif()
        add_executable(queue_contract EXCLUDE_FROM_ALL
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../nativehost/queue_contract.cpp")
        target_include_directories(queue_contract PRIVATE
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/environ")
        if(KR_WGPU_ACTIVE)
            target_link_libraries(queue_contract PRIVATE kr_presenter android log dl)
        else()
            target_link_libraries(queue_contract PRIVATE kr_runtime log dl)
        endif()
    endif()
    add_executable(audio_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../audio/audio_contract.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../audio/aaudio_fake.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/environ/android/audio_aaudio.cpp")
    target_compile_definitions(audio_contract PRIVATE KR_TEST_AAUDIO_FAKE=1)
    target_compile_options(audio_contract PRIVATE -UNDEBUG)
    target_include_directories(audio_contract PRIVATE
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../audio"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/environ"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/archive"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/main"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/media/font"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/media/image"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/media/movie"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/media/sound"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/msg"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/render"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/script"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/utils"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/core/utils/math"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/tjs2"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../cpp/plugins")
    target_link_libraries(audio_contract PRIVATE android log dl m)
endfunction()

cmake_language(DEFER CALL add_render_contracts)

# Instrument only the test kernel. Preserve existing per-source Vulkan flags.
option(KR_SCENE_TRACE "Time non-modal Android scene stages on SDLThread" OFF)
if(KR_SCENE_TRACE)
    function(enable_scene_trace)
        set_property(SOURCE cpp/core/render/DrawDevice.cpp cpp/core/render/TVPCompositor.cpp
            cpp/core/script/tjsNativeLayer.cpp cpp/environ/sdl3/sdl3_entry.cpp
            APPEND PROPERTY COMPILE_DEFINITIONS KR_SCENE_TRACE=1)
    endfunction()
    cmake_language(DEFER CALL enable_scene_trace)
endif()

option(KR_MESH_REFERENCE "Compare software DrawMesh with the original implementation" OFF)
if(KR_MESH_REFERENCE)
    if(NOT EXISTS "${CMAKE_BINARY_DIR}/mesh_reference.inc")
        message(FATAL_ERROR "Run tests/render/mesh_reference.py with the test build directory")
    endif()
    function(enable_mesh_reference)
        set_property(SOURCE cpp/core/render/TVPCompositor.cpp APPEND PROPERTY
            COMPILE_DEFINITIONS KR_MESH_REFERENCE=1)
        set_property(SOURCE cpp/core/render/TVPCompositor.cpp APPEND PROPERTY
            INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}")
    endfunction()
    cmake_language(DEFER CALL enable_mesh_reference)
endif()

option(KR_TEST_WGPU_RETRY "Reject first upload per wgpu output in the test kernel" OFF)
if(KR_TEST_WGPU_RETRY)
    function(enable_wgpu_retry_test)
        if(NOT KR_WGPU_ACTIVE)
            message(FATAL_ERROR "KR_TEST_WGPU_RETRY needs the arm64 wgpu test kernel")
        endif()
        set(source "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/wgpu_failure.cpp")
        target_sources(krkrwgpu3 PRIVATE "${source}")
        set_property(SOURCE "${source}" APPEND PROPERTY INCLUDE_DIRECTORIES
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/presenter")
        target_link_options(krkrwgpu3 PRIVATE -Wl,--wrap=krwg_surface_open
            -Wl,--wrap=krwg_texture_upload)
    endfunction()
    cmake_language(DEFER CALL enable_wgpu_retry_test)
endif()

option(KR_TEST_WGPU_STARTUP_FAIL "Reject the first wgpu surface open before startup in the test kernel" OFF)
if(KR_TEST_WGPU_STARTUP_FAIL AND KR_TEST_WGPU_RETRY)
    message(FATAL_ERROR
        "KR_TEST_WGPU_STARTUP_FAIL and KR_TEST_WGPU_RETRY both wrap krwg_surface_open; enable only one")
endif()
if(KR_TEST_WGPU_STARTUP_FAIL)
    function(enable_wgpu_startup_failure_test)
        if(NOT KR_WGPU_ACTIVE)
            message(FATAL_ERROR "KR_TEST_WGPU_STARTUP_FAIL needs the arm64 wgpu test kernel")
        endif()
        set(source "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/wgpu_startup_failure.cpp")
        target_sources(krkrwgpu3 PRIVATE "${source}")
        set_property(SOURCE "${source}" APPEND PROPERTY INCLUDE_DIRECTORIES
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/presenter")
        target_link_options(krkrwgpu3 PRIVATE -Wl,--wrap=krwg_surface_open)
    endfunction()
    cmake_language(DEFER CALL enable_wgpu_startup_failure_test)
endif()
