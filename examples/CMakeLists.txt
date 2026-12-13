cmake_minimum_required(VERSION 3.28)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include("${CMAKE_CURRENT_LIST_DIR}/../cmake/project/config.cmake")
    project(${lib_package}Examples LANGUAGES CXX)
    if(NOT CMAKE_CXX_STANDARD)
        set(CMAKE_CXX_STANDARD ${lib_cxx_standard})
    endif()
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    if(NOT lib_namespace)
        set(lib_namespace ${lib_package})
    endif()
    if(NOT lib_option_prefix)
        string(TOUPPER "${lib_name}" _lib_key)
        set(lib_option_prefix LCF_${_lib_key})
    endif()
    set(lib_target ${lib_name})
    find_package(${lib_package} CONFIG REQUIRED)
    set(_examples_standalone ON)
    set(lib_example_exclude_from_all)
    set(_examples_cmake_root "${CMAKE_CURRENT_LIST_DIR}/../cmake")
    include("${_examples_cmake_root}/utilities/core/build_gitignore.cmake")
    lcf_write_build_gitignore("${CMAKE_BINARY_DIR}")
else()
    set(_examples_standalone OFF)
    set(lib_example_exclude_from_all EXCLUDE_FROM_ALL)
    set(_examples_cmake_root "${lib_root}/cmake")
endif()

include("${_examples_cmake_root}/utilities/dependencies/deps_manifest.cmake")
include("${_examples_cmake_root}/utilities/targets/executable_target.cmake")

file(GLOB _example_cmakes RELATIVE "${CMAKE_CURRENT_LIST_DIR}" CONFIGURE_DEPENDS "*/CMakeLists.txt")
list(FILTER _example_cmakes EXCLUDE REGEX "^common/")
list(SORT _example_cmakes)

set(lib_example_target_prefix "${lib_target}_example")
add_custom_target(${lib_target}_examples)

foreach(_cmake_file IN LISTS _example_cmakes)
    get_filename_component(_name "${_cmake_file}" DIRECTORY)
    string(TOUPPER "${_name}" _name_upper)
    set(_opt "${lib_option_prefix}_EXAMPLE_${_name_upper}")
    set(_target "${lib_example_target_prefix}_${_name}")
    set(_manifest "${CMAKE_CURRENT_LIST_DIR}/${_name}/deps.json")

    if(NOT _examples_standalone)
        lcf_deps_manifest_is_satisfied("${_manifest}" _deps_ready)
        option(${_opt} "Configure ${_name} example in the main build tree (fetches deps.json during configure)" ${_deps_ready})
        if(NOT ${_opt})
            if(NOT _deps_ready AND NOT ${lib_option_prefix}_IN_MAIN_BUILD)
                lcf_read_deps_packages("${_manifest}" _example_packages)
                include("${_examples_cmake_root}/utilities/dependencies/deferred_subbuild.cmake")
                lcf_defer_subbuild(
                    TARGET ${_target}
                    WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/${_name}"
                    SUB_OPTIONS
                        -D${lib_option_prefix}_BUILD_EXAMPLES:BOOL=ON
                        -D${_opt}:BOOL=ON
                    PACKAGES ${_example_packages}
                )
            endif()
            continue()
        endif()
    else()
        option(${_opt} "Build the ${_name} example" ON)
        if(NOT ${_opt})
            continue()
        endif()
    endif()

    add_subdirectory("${_name}")
    add_dependencies(${lib_target}_examples ${_target})
endforeach()
