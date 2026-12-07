# Per-library identity and explicit file lists. Consumers select BUILD_SHARED_LIBS.
set(lib_name console)
set(lib_package LCFConsole)
set(lib_version 0.1.0)
set(lib_cxx_standard 23)
set(lib_header_only OFF)
set(lib_namespace "")
set(lib_option_prefix "")

file(GLOB_RECURSE lib_headers CONFIGURE_DEPENDS
    RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/${lib_name}/*.h")

set(lib_sources
    src/ansi_parser.cpp
    src/console.cpp
    src/console_input.cpp
    src/console_service.cpp
    src/error.cpp
    src/line_buffer.cpp
    src/line_editor.cpp
    src/string_ring.cpp
)

if(WIN32)
    list(APPEND lib_sources
        src/platform/win32/win32_io_redirect.cpp
        src/platform/win32/win32_overlapped_pipe.cpp
    )
elseif(UNIX)
    list(APPEND lib_sources
        src/platform/posix/posix_io_redirect.cpp
    )
else()
    message(FATAL_ERROR "Unsupported platform for lcf::console.")
endif()

set(lib_module_files modules/console.cppm)
set(lib_module_name lcf.console)
set(lib_test_header console/console.h)
