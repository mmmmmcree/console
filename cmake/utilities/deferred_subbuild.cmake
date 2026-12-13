include_guard(DIRECTORY)
include(ExternalProject)

# Register an on-demand (EXCLUDE_FROM_ALL) deferred sub-build rooted at ${lib_root}.
# External dependencies are fetched only when one of the registered targets is explicitly built.
function(lcf_defer_subbuild)
    cmake_parse_arguments(ARG "" "TARGET;BUILD_TARGET" "SUB_OPTIONS;PACKAGES;FORWARD_TARGETS;FORWARD_PREFIXES" ${ARGN})
    if(NOT ARG_TARGET)
        message(FATAL_ERROR "lcf_defer_subbuild requires TARGET")
    endif()
    if(NOT ARG_BUILD_TARGET)
        set(ARG_BUILD_TARGET "${ARG_TARGET}")
    endif()

    set(target "${ARG_TARGET}")
    set(build_dir "${CMAKE_CURRENT_BINARY_DIR}/build")
    set(arguments -DBUILD_SHARED_LIBS:BOOL=${BUILD_SHARED_LIBS})

    set(forward_regex "^(${lib_option_prefix}_USE_MODULES|FETCHCONTENT_SOURCE_DIR_.*|FETCHCONTENT_(FULLY|UPDATES)_DISCONNECTED|CMAKE_((C|CXX|OBJCXX)_COMPILER|(C|CXX|OBJCXX)_COMPILER_LAUNCHER|(C|CXX|OBJCXX)_FLAGS.*|MAKE_PROGRAM|TOOLCHAIN_FILE|BUILD_TYPE|CONFIGURATION_TYPES|MSVC_RUNTIME_LIBRARY|CXX_STANDARD|EXE_LINKER_FLAGS.*|PREFIX_PATH|FIND_ROOT_PATH|SYSROOT|OSX_.*)")
    foreach(prefix IN LISTS ARG_FORWARD_PREFIXES)
        string(APPEND forward_regex "|${prefix}.*")
    endforeach()
    string(APPEND forward_regex ")$")

    get_cmake_property(variables VARIABLES)
    foreach(variable IN LISTS variables)
        if(variable MATCHES "${forward_regex}")
            string(REPLACE ";" "|" value "${${variable}}")
            list(APPEND arguments "-D${variable}:STRING=${value}")
        endif()
    endforeach()

    set(packages ${lib_dependency_packages} ${ARG_PACKAGES})
    foreach(package IN LISTS packages)
        foreach(suffix DIR ROOT)
            set(variable ${package}_${suffix})
            if(DEFINED ${variable} AND NOT "${${variable}}" MATCHES "-NOTFOUND$")
                string(REPLACE ";" "|" value "${${variable}}")
                list(APPEND arguments "-D${variable}:PATH=${value}")
            endif()
        endforeach()
    endforeach()

    string(REPLACE ";" "|" parent_targets "${lib_external_dependency_targets}")
    if(parent_targets)
        list(APPEND arguments
            "-D${lib_option_prefix}_PARENT_DEPENDENCY_TARGETS:STRING=${parent_targets}")
    endif()

    set(prefix_path "${lib_dependency_prefix};${CMAKE_PREFIX_PATH}")
    string(REPLACE ";" "|" prefix_path "${prefix_path}")
    list(APPEND arguments
        "-DCMAKE_PREFIX_PATH:STRING=${prefix_path}"
        -D${lib_option_prefix}_INSTALL:BOOL=OFF
        -D${lib_option_prefix}_IN_MAIN_BUILD:BOOL=ON
        -D${lib_option_prefix}_BUILD_TESTS:BOOL=OFF
        -D${lib_option_prefix}_BUILD_EXAMPLES:BOOL=OFF
        -D${lib_option_prefix}_BUILD_SANDBOX:BOOL=OFF
        ${ARG_SUB_OPTIONS})

    set(dependency_target)
    if(TARGET ${lib_target}_install_dependencies)
        set(dependency_target ${lib_target}_install_dependencies)
    endif()

    set(step_targets_arg)
    if(ARG_FORWARD_TARGETS)
        set(step_targets_arg STEP_TARGETS configure)
    endif()

    ExternalProject_Add(${target}_project
        SOURCE_DIR "${lib_root}"
        BINARY_DIR "${build_dir}"
        PREFIX "${CMAKE_CURRENT_BINARY_DIR}/project"
        DOWNLOAD_COMMAND "" UPDATE_COMMAND "" INSTALL_COMMAND ""
        CMAKE_GENERATOR "${CMAKE_GENERATOR}"
        CMAKE_GENERATOR_PLATFORM "${CMAKE_GENERATOR_PLATFORM}"
        CMAKE_GENERATOR_TOOLSET "${CMAKE_GENERATOR_TOOLSET}"
        CMAKE_GENERATOR_INSTANCE "${CMAKE_GENERATOR_INSTANCE}"
        LIST_SEPARATOR |
        CMAKE_ARGS --no-warn-unused-cli ${arguments}
        DEPENDS ${dependency_target}
        EXCLUDE_FROM_ALL TRUE
        ${step_targets_arg}
        CONFIGURE_HANDLED_BY_BUILD TRUE BUILD_ALWAYS TRUE
        BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR>
            --config "$<CONFIG>" --target ${ARG_BUILD_TARGET}
        USES_TERMINAL_CONFIGURE TRUE USES_TERMINAL_BUILD TRUE)

    add_custom_target(${target} DEPENDS ${target}_project)

    foreach(forward_target IN LISTS ARG_FORWARD_TARGETS)
        add_custom_target(${forward_target}
            COMMAND "${CMAKE_COMMAND}" --build "${build_dir}"
                --config "$<CONFIG>" --target ${forward_target}
            DEPENDS ${target}_project-configure
            USES_TERMINAL VERBATIM)
    endforeach()
endfunction()
