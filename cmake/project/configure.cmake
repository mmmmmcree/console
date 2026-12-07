# Library-private platform sources and compilation settings; keep OS headers strictly out of public headers.
if(WIN32)
    file(GLOB_RECURSE _platform_sources CONFIGURE_DEPENDS
        RELATIVE "${lib_root}"
        "${lib_root}/src/platform/win32/*.cpp")
    target_sources(${lib_target} PRIVATE ${_platform_sources})
    target_compile_definitions(${lib_target} PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        UNICODE
        _UNICODE
    )
elseif(UNIX)
    file(GLOB_RECURSE _platform_sources CONFIGURE_DEPENDS
        RELATIVE "${lib_root}"
        "${lib_root}/src/platform/posix/*.cpp")
    target_sources(${lib_target} PRIVATE ${_platform_sources})
    find_package(Threads REQUIRED)
    target_link_libraries(${lib_target} PRIVATE Threads::Threads)
else()
    message(FATAL_ERROR "Unsupported platform for lcf::console.")
endif()

target_compile_options(${lib_target} PRIVATE
    "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/W4;/utf-8>"
    "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang>:-Wall;-Wextra>"
)
