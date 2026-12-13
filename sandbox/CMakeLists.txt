include("${lib_root}/cmake/utilities/dependencies/deps_manifest.cmake")
include("${lib_root}/cmake/utilities/targets/executable_target.cmake")

set(sandbox_target ${lib_target}_sandbox)
set(_sandbox_opt "${lib_option_prefix}_SANDBOX_ENABLED")
set(_sandbox_desc "Build the ${lib_name} sandbox executable")

lcf_consume_enable_flag(${_sandbox_opt} "${_sandbox_desc}")
lcf_deps_manifest_is_satisfied("${CMAKE_CURRENT_LIST_DIR}/deps.json" _sandbox_deps_ready)
option(${_sandbox_opt} "${_sandbox_desc}" ${_sandbox_deps_ready})

if(NOT ${_sandbox_opt})
    lcf_add_enable_target(${sandbox_target} ${_sandbox_opt})
    return()
endif()

lcf_fetch_deps_manifest("${CMAKE_CURRENT_LIST_DIR}/deps.json")

add_executable(${sandbox_target} EXCLUDE_FROM_ALL sandbox.cpp)
lcf_executable_target(${sandbox_target})
