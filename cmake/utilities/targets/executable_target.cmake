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
                -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/copy_runtime_dlls.cmake"
            VERBATIM)
    endif()
endfunction()

# Consume a one-shot enable flag produced by lcf_add_enable_target() before recording the CONFIGURE_DEPENDS glob.
function(lcf_consume_enable_flag option_name description)
    set(_flag_dir "${CMAKE_BINARY_DIR}/CMakeFiles/lcf_enabled_targets")
    file(MAKE_DIRECTORY "${_flag_dir}")
    set(_flag_file "${_flag_dir}/${option_name}.flag")
    if(EXISTS "${_flag_file}")
        set(${option_name} ON CACHE BOOL "${description}" FORCE)
        file(REMOVE "${_flag_file}")
    endif()
    file(GLOB _lcf_enable_flag_${option_name} CONFIGURE_DEPENDS "${_flag_file}")
endfunction()

# Register a Utility target that drops a one-shot enable flag without recursively invoking CMake inside Ninja.
# The next reconfigure or build triggers Ninja's own safe regeneration, fetching deps and promoting to EXECUTABLE.
function(lcf_add_enable_target target option_name)
    set(_flag_dir "${CMAKE_BINARY_DIR}/CMakeFiles/lcf_enabled_targets")
    set(_flag_file "${_flag_dir}/${option_name}.flag")
    add_custom_target(enable_${target}
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_flag_dir}"
        COMMAND "${CMAKE_COMMAND}" -E touch "${_flag_file}"
        COMMENT "Enabled ${target} (${option_name}=ON); reconfigure or build to fetch deps and register EXECUTABLE."
        VERBATIM
    )
endfunction()
