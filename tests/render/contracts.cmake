# Opt in with -DCMAKE_PROJECT_krkrsdl3_INCLUDE=<absolute path to this file>.
function(add_render_contracts)
    add_executable(renderer_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/renderer_contract.cpp")
    target_link_libraries(renderer_contract PRIVATE krkrsdl3)
    add_executable(stage_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/stage_contract.c")
    target_compile_options(stage_contract PRIVATE -UNDEBUG)
    target_link_libraries(stage_contract PRIVATE krkrsdl3)
    add_executable(session_contract EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../session/session_contract.cpp")
    target_compile_options(session_contract PRIVATE -UNDEBUG)
    target_link_libraries(session_contract PRIVATE krkrsdl3 SDL3::SDL3)
endfunction()

cmake_language(DEFER CALL add_render_contracts)
