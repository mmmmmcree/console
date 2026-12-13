include_guard(GLOBAL)

# Common compile and runtime settings for executables consuming this library (examples, sandbox, tests).
function(lcf_executable_target target)
    set(_lib_ns "${lib_namespace}")
    if(NOT _lib_ns)
        set(_lib_ns "${lib_package}")
    endif()
    set(_lib_tgt "${lib_target}")
    if(NOT _lib_tgt)
        set(_lib_tgt "${lib_name}")
    endif()

    target_link_libraries(${target} PRIVATE "${_lib_ns}::${_lib_tgt}" ${ARGN})
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(${target} PRIVATE
        "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/W4;/utf-8>"
        "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang>:-Wall;-Wextra>"
    )
    if(WIN32 AND TARGET "${_lib_tgt}")
        get_target_property(_target_type "${_lib_tgt}" TYPE)
        if(_target_type STREQUAL "SHARED_LIBRARY")
            set_target_properties(${target} PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:${_lib_tgt}>")
        endif()
    endif()
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" "-DFILES=$<TARGET_RUNTIME_DLLS:${target}>"
                "-DDESTINATION=$<TARGET_FILE_DIR:${target}>"
                -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/copy_runtime.cmake"
            VERBATIM)
    endif()
endfunction()
