include_guard(GLOBAL)

# Opt-in lazy target promotion helpers (used by examples/ and sandbox/ for targets with external deps.json).
# Caveat: relies on file(GLOB ... CONFIGURE_DEPENDS); Ninja/Make auto-reconfigure on the next build,
# while IDE generators such as Visual Studio/MSBuild require a reconfigure pass after running enable_<target>.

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
