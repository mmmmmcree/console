include("${lib_root}/cmake/utilities/dependencies/deps_manifest.cmake")
include("${lib_root}/cmake/utilities/targets/executable_target.cmake")

set(sandbox_target ${lib_target}_sandbox)
set(_sandbox_manifest "${CMAKE_CURRENT_LIST_DIR}/deps.json")

if(EXISTS "${_sandbox_manifest}")
    set(_sandbox_opt "${lib_option_prefix}_SANDBOX_IN_MAIN_BUILD")
    lcf_deps_manifest_is_satisfied("${_sandbox_manifest}" _sandbox_deps_ready)
    option(${_sandbox_opt} "Configure ${sandbox_target} in the main build tree (fetches deps.json during configure)" ${_sandbox_deps_ready})
    if(NOT ${_sandbox_opt})
        if(NOT _sandbox_deps_ready AND NOT ${lib_option_prefix}_IN_MAIN_BUILD)
            lcf_read_deps_packages("${_sandbox_manifest}" _sandbox_packages)
            include("${lib_root}/cmake/utilities/dependencies/deferred_subbuild.cmake")
            lcf_defer_subbuild(
                TARGET ${sandbox_target}
                SUB_OPTIONS
                    -D${lib_option_prefix}_BUILD_SANDBOX:BOOL=ON
                    -D${_sandbox_opt}:BOOL=ON
                PACKAGES ${_sandbox_packages}
            )
        endif()
        return()
    endif()
    lcf_fetch_deps_manifest("${_sandbox_manifest}")
endif()

add_executable(${sandbox_target} EXCLUDE_FROM_ALL sandbox.cpp)
lcf_executable_target(${sandbox_target})
