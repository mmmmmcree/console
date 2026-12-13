include("${lib_root}/cmake/utilities/deps_manifest.cmake")

set(sandbox_target ${lib_target}_sandbox)

lcf_deps_manifest_is_satisfied("${CMAKE_CURRENT_LIST_DIR}/deps.json" _sandbox_deps_ready)
if(NOT _sandbox_deps_ready AND NOT ${lib_option_prefix}_IN_MAIN_BUILD)
    lcf_read_deps_packages("${CMAKE_CURRENT_LIST_DIR}/deps.json" _sandbox_packages)
    include("${lib_root}/cmake/utilities/deferred_subbuild.cmake")
    lcf_defer_subbuild(
        TARGET ${sandbox_target}
        SUB_OPTIONS -D${lib_option_prefix}_BUILD_SANDBOX:BOOL=ON
        PACKAGES ${_sandbox_packages}
    )
    return()
endif()

lcf_fetch_deps_manifest("${CMAKE_CURRENT_LIST_DIR}/deps.json")
include("${lib_root}/cmake/utilities/executable.cmake")

add_executable(${sandbox_target} EXCLUDE_FROM_ALL sandbox.cpp)
lcf_executable_target(${sandbox_target})
