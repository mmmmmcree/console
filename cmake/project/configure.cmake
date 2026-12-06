# Library-private compilation settings; keep OS headers strictly out of public headers.
if(WIN32)
    target_compile_definitions(${lib_target} PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        UNICODE
        _UNICODE
    )
elseif(UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(${lib_target} PRIVATE Threads::Threads)
endif()

target_compile_options(${lib_target} PRIVATE
    "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/W4;/utf-8>"
    "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang>:-Wall;-Wextra>"
)
