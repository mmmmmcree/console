cmake_minimum_required(VERSION 3.28)

include(cmake/project/config.cmake)
project(${lib_package} VERSION ${lib_version} LANGUAGES CXX)
if(APPLE)
    enable_language(OBJCXX)
endif()
include(cmake/utilities/core/library.cmake)

if(EXISTS "${lib_root}/cmake/project/configure.cmake")
    include(cmake/project/configure.cmake)
endif()

if(${lib_option_prefix}_BUILD_TESTS AND EXISTS "${lib_root}/tests/CMakeLists.txt")
    enable_testing()
    add_subdirectory(tests)
endif()

if(${lib_option_prefix}_BUILD_EXAMPLES AND EXISTS "${lib_root}/examples/CMakeLists.txt")
    add_subdirectory(examples)
endif()

if(${lib_option_prefix}_BUILD_SANDBOX AND EXISTS "${lib_root}/sandbox/CMakeLists.txt")
    add_subdirectory(sandbox)
endif()

if(${lib_option_prefix}_INSTALL)
    include(cmake/utilities/packaging/install.cmake)
endif()
