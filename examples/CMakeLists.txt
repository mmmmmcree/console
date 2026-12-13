cmake_minimum_required(VERSION 3.28)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include("${CMAKE_CURRENT_LIST_DIR}/../cmake/project/config.cmake")
    project(${lib_package}Examples LANGUAGES CXX)
    if(APPLE)
        enable_language(OBJCXX)
    endif()
    if(NOT DEFINED CMAKE_CXX_STANDARD)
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
    set(_examples_in_main_build ON)
    set(lib_example_exclude_from_all)
    set(_examples_cmake_root "${CMAKE_CURRENT_LIST_DIR}/../cmake")
else()
    set(_examples_in_main_build "${${lib_option_prefix}_IN_MAIN_BUILD}")
    set(lib_example_exclude_from_all EXCLUDE_FROM_ALL)
    set(_examples_cmake_root "${lib_root}/cmake")
endif()

include("${_examples_cmake_root}/utilities/deps_manifest.cmake")
include("${_examples_cmake_root}/utilities/executable.cmake")

file(GLOB _example_cmakes RELATIVE "${CMAKE_CURRENT_LIST_DIR}" CONFIGURE_DEPENDS "*/CMakeLists.txt")
list(FILTER _example_cmakes EXCLUDE REGEX "^common/")
list(SORT _example_cmakes)

set(lib_example_target_prefix "${lib_target}_example")
add_custom_target(${lib_target}_examples)

set(_in_tree_examples)
set(_deferred_examples)
set(_deferred_targets)
set(_deferred_packages)
set(_deferred_sub_options)

foreach(_cmake_file IN LISTS _example_cmakes)
    get_filename_component(_name "${_cmake_file}" DIRECTORY)
    string(TOUPPER "${_name}" _name_upper)
    option(${lib_option_prefix}_EXAMPLE_${_name_upper} "Enable the ${_name} example" ON)
    if(NOT ${lib_option_prefix}_EXAMPLE_${_name_upper})
        list(APPEND _deferred_sub_options -D${lib_option_prefix}_EXAMPLE_${_name_upper}:BOOL=OFF)
        continue()
    endif()

    set(_manifest "${CMAKE_CURRENT_LIST_DIR}/${_name}/deps.json")
    lcf_deps_manifest_is_satisfied("${_manifest}" _deps_ready)
    if(_examples_in_main_build OR _deps_ready)
        list(APPEND _in_tree_examples "${_name}")
        list(APPEND _deferred_sub_options -D${lib_option_prefix}_EXAMPLE_${_name_upper}:BOOL=OFF)
    else()
        list(APPEND _deferred_examples "${_name}")
        list(APPEND _deferred_targets "${lib_example_target_prefix}_${_name}")
        list(APPEND _deferred_sub_options -D${lib_option_prefix}_EXAMPLE_${_name_upper}:BOOL=ON)
        lcf_read_deps_packages("${_manifest}" _dep_pkgs)
        list(APPEND _deferred_packages ${_dep_pkgs})
    endif()
endforeach()
list(REMOVE_DUPLICATES _deferred_packages)

foreach(_name IN LISTS _in_tree_examples)
    add_subdirectory("${_name}")
    add_dependencies(${lib_target}_examples ${lib_example_target_prefix}_${_name})
endforeach()

if(_deferred_examples)
    include("${_examples_cmake_root}/utilities/deferred_subbuild.cmake")
    lcf_defer_subbuild(
        TARGET ${lib_target}_examples_deferred
        BUILD_TARGET ${lib_target}_examples
        SUB_OPTIONS
            -D${lib_option_prefix}_BUILD_EXAMPLES:BOOL=ON
            ${_deferred_sub_options}
        PACKAGES ${_deferred_packages}
        FORWARD_TARGETS ${_deferred_targets}
    )
    add_dependencies(${lib_target}_examples ${lib_target}_examples_deferred)
endif()
