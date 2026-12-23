# Called only for the effective arm64 option. Keep Cargo away from other ABIs.
find_program(KR_CARGO cargo REQUIRED)
set(kr_rust_dir "${CMAKE_CURRENT_SOURCE_DIR}/rust")
set(kr_rust_target aarch64-linux-android)
set(kr_cargo_dir "${CMAKE_CURRENT_BINARY_DIR}/cargo/${ANDROID_ABI}/${CMAKE_BUILD_TYPE}/scheduler")
set(kr_profile release)
set(kr_profile_flag --release)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(kr_profile debug)
    set(kr_profile_flag "")
endif()
set(kr_archive "${kr_cargo_dir}/${kr_rust_target}/${kr_profile}/libkr_runtime.a")
file(GLOB_RECURSE kr_cxdec_sources CONFIGURE_DEPENDS "${kr_rust_dir}/src/cxdec/*.rs")
add_custom_command(OUTPUT "${kr_archive}"
    COMMAND "${KR_CARGO}" build --locked --target ${kr_rust_target} --no-default-features
            --features scheduler,cxdec ${kr_profile_flag} --target-dir "${kr_cargo_dir}"
    WORKING_DIRECTORY "${kr_rust_dir}"
    DEPENDS "${kr_rust_dir}/Cargo.toml" "${kr_rust_dir}/Cargo.lock"
            "${kr_rust_dir}/rust-toolchain.toml" "${kr_rust_dir}/src/lib.rs"
            "${kr_rust_dir}/src/clock.rs" "${kr_rust_dir}/src/event.rs"
            "${kr_rust_dir}/src/session.rs" "${kr_rust_dir}/src/ffi.rs"
            "${kr_rust_dir}/src/scheduler.rs"
            ${kr_cxdec_sources}
    VERBATIM)
add_custom_target(kr_rust_build DEPENDS "${kr_archive}")
add_library(kr_runtime STATIC IMPORTED)
set_target_properties(kr_runtime PROPERTIES IMPORTED_LOCATION "${kr_archive}")
add_dependencies(kr_runtime kr_rust_build)
# Resolve libm and compiler builtins with the same NDK used by the C++ build.
# Otherwise Rust compiler_builtins can replace fmod and __emutls_get_address.
execute_process(
    COMMAND "${CMAKE_CXX_COMPILER}" --target=aarch64-linux-android${CMAKE_SYSTEM_VERSION}
            -print-libgcc-file-name
    OUTPUT_VARIABLE kr_builtins OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
if(NOT EXISTS "${kr_builtins}")
    message(FATAL_ERROR "NDK compiler builtins not found: ${kr_builtins}")
endif()
target_link_libraries(krkrwgpu3 PRIVATE m "${kr_builtins}" kr_runtime)
target_link_options(krkrwgpu3 PRIVATE "-Wl,--exclude-libs,libkr_runtime.a")
# The archive layer calls the cxdec/Hxv4 Rust core only when it is present.
target_compile_definitions(${PROJECT_NAME} PRIVATE KR_CXDEC_RUST=1)
