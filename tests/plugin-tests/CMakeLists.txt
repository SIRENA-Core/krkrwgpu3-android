set(PLUGIN_TEST_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/tvp_get_list_at.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/lzfs-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/datapack-image.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/alphamovie-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/psbfile-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/textrender-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cxdec_compat_plugins.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/layerExAlpha-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/motionplayer-ttstr-hash-test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/motionplayer-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/wgpu_presenter_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/toml-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/packinone-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/msdfrender-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/wfBasicEffect-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/k2compat-dll.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/lllj-compat-plugins-dll.cpp)

add_executable(plugin_tests
    $<TARGET_OBJECTS:krkrwgpu3_macos_core>
    ${PLUGIN_TEST_SOURCES})

target_include_directories(plugin_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/shim
    ${CMAKE_CURRENT_SOURCE_DIR}/support
    ${CMAKE_SOURCE_DIR}/cpp/plugins/ncbind
    ${CMAKE_SOURCE_DIR}/rust/presenter
    ${MACOS_INCLUDE_DIRS})

target_compile_definitions(plugin_tests PRIVATE
    ${MACOS_COMPILE_DEFINITIONS}
    TEST_FILES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/files"
    KR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# The reference math tests assert separate FMUL/FADD rounding; keep test-side
# inline helpers reference-faithful on arm64 clang.
target_compile_options(plugin_tests PRIVATE -ffp-contract=off)

if(DEFINED MAC_PRESENTER_LIB)
    add_dependencies(plugin_tests mac_presenter_build)
endif()
target_link_libraries(plugin_tests PRIVATE ${MACOS_LINK_LIBRARIES})
target_link_directories(plugin_tests PRIVATE /opt/homebrew/lib)
target_link_options(plugin_tests PRIVATE
    -Wl,-rpath,/opt/homebrew/lib)

add_test(NAME plugin_tests COMMAND plugin_tests)
