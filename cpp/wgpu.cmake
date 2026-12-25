find_program(KR_CARGO cargo REQUIRED)
set(krwg_dir "${CMAKE_CURRENT_SOURCE_DIR}/rust/presenter")
set(krwg_target aarch64-linux-android)
set(krwg_build "${CMAKE_CURRENT_BINARY_DIR}/cargo/${ANDROID_ABI}/${CMAKE_BUILD_TYPE}/wgpu")
if(KR_RUST_ACTIVE)
    string(APPEND krwg_build "-scheduler")
    set(krwg_features --features scheduler)
endif()
file(GLOB_RECURSE kr_cxdec_sources CONFIGURE_DEPENDS "${krwg_dir}/../src/cxdec/*.rs")
set(krwg_archive "${krwg_build}/${krwg_target}/release/libkr_presenter.a")
add_custom_command(OUTPUT "${krwg_archive}"
    COMMAND "${KR_CARGO}" build --locked --release ${krwg_features} --target ${krwg_target}
            --target-dir "${krwg_build}"
    WORKING_DIRECTORY "${krwg_dir}"
    DEPENDS "${krwg_dir}/../Cargo.toml" "${krwg_dir}/../src/lib.rs"
            "${krwg_dir}/../src/clock.rs" "${krwg_dir}/../src/event.rs"
            "${krwg_dir}/../src/session.rs" "${krwg_dir}/../src/ffi.rs"
            "${krwg_dir}/../src/scheduler.rs"
            ${kr_cxdec_sources}
            "${krwg_dir}/Cargo.toml" "${krwg_dir}/Cargo.lock"
            "${krwg_dir}/rust-toolchain.toml" "${krwg_dir}/src/lib.rs"
            "${krwg_dir}/src/surface.rs"
            "${krwg_dir}/src/gpu.rs" "${krwg_dir}/src/window.wgsl"
            "${krwg_dir}/src/mesh.wgsl" "${krwg_dir}/src/layer_op.wgsl"
    VERBATIM)
add_custom_target(krwg_build DEPENDS "${krwg_archive}")
add_library(kr_presenter STATIC IMPORTED)
set_target_properties(kr_presenter PROPERTIES IMPORTED_LOCATION "${krwg_archive}")
add_dependencies(kr_presenter krwg_build)
execute_process(COMMAND "${CMAKE_CXX_COMPILER}" --target=aarch64-linux-android${CMAKE_SYSTEM_VERSION}
    -print-libgcc-file-name OUTPUT_VARIABLE krwg_builtins OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
target_link_libraries(krkrwgpu3 PRIVATE m "${krwg_builtins}" kr_presenter dl)
target_link_options(krkrwgpu3 PRIVATE "-Wl,--exclude-libs,libkr_presenter.a")
# Presenter's staticlib bundles kr_runtime with its default cxdec feature.
target_compile_definitions(${PROJECT_NAME} PRIVATE KR_CXDEC_RUST=1)
