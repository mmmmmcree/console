# Library-private platform sources and compilation settings; keep OS headers strictly out of public headers.
if(WIN32)
    target_sources(${lib_target} PRIVATE
        src/platform/win32/win32_io_redirect.cpp
        src/platform/win32/win32_overlapped_pipe.cpp
    )
    target_compile_definitions(${lib_target} PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        UNICODE
        _UNICODE
    )
elseif(UNIX)
    target_sources(${lib_target} PRIVATE
        src/platform/posix/posix_io_redirect.cpp
    )
    find_package(Threads REQUIRED)
    target_link_libraries(${lib_target} PRIVATE Threads::Threads)
else()
    message(FATAL_ERROR "Unsupported platform for lcf::console.")
endif()

target_compile_options(${lib_target} PRIVATE
    "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/W4;/utf-8>"
    "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang>:-Wall;-Wextra>"
)
