# Optional test-only include. No changes to the production target by default.
function(attach_render_fault)
    if(NOT RENDER_FAULT MATCHES "^[1-8]$")
        message(FATAL_ERROR "Select one RENDER_FAULT (1 to 8)")
    endif()
    set(wrapper "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/faults.cpp")
    target_sources(krkrwgpu3 PRIVATE "${wrapper}")
    set_source_files_properties("${wrapper}" PROPERTIES COMPILE_DEFINITIONS
                                "RENDER_FAULT=${RENDER_FAULT}")
    foreach(api CreateRenderer GL_MakeCurrent GL_SwapWindow RenderPresent GL_GetCurrentContext GetWindowSizeInPixels)
        target_link_options(krkrwgpu3 PRIVATE "-Wl,--wrap=SDL_${api}")
    endforeach()
endfunction()

cmake_language(DEFER CALL attach_render_fault)
