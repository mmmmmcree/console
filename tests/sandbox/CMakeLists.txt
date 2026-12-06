if(NOT ${lib_option_prefix}_TESTS_IN_MAIN_BUILD)
    include("${lib_root}/tests/cmake/deferred_tests.cmake")
    lcf_defer_test(sandbox SANDBOX)
    return()
endif()

include(FetchContent)

set(sandbox_has_gui OFF)
if(WIN32 OR APPLE)
    set(sandbox_has_gui ON)
endif()
if(APPLE)
    enable_language(OBJCXX)
endif()

block()
    set(BUILD_SHARED_LIBS OFF)
    set(LCF_LOG_BUILD_TESTS OFF)
    set(LCF_LOG_INSTALL OFF)
    set(LCF_LOG_USE_MODULES OFF)
    FetchContent_Declare(log
        GIT_REPOSITORY https://github.com/mmmmmcree/log.git
        GIT_TAG main)
    FetchContent_MakeAvailable(log)

    set(LCF_WINDOW_BUILD_TESTS OFF)
    set(LCF_WINDOW_INSTALL OFF)
    set(LCF_WINDOW_USE_MODULES OFF)
    FetchContent_Declare(window
        GIT_REPOSITORY https://github.com/mmmmmcree/window.git
        GIT_TAG main)
    FetchContent_MakeAvailable(window)
endblock()

set(sandbox_extra_libs LCFLog::log LCFWindow::window)
set(sandbox_sources sandbox.cpp)

if(sandbox_has_gui)
    FetchContent_Declare(imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG v1.91.9
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(imgui)

    set(imgui_sources
        "${imgui_SOURCE_DIR}/imgui.cpp"
        "${imgui_SOURCE_DIR}/imgui_draw.cpp"
        "${imgui_SOURCE_DIR}/imgui_tables.cpp"
        "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    )
    if(WIN32)
        list(APPEND imgui_sources "${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp")
    elseif(APPLE)
        list(APPEND imgui_sources "${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm")
    endif()

    add_library(console_sandbox_imgui STATIC ${imgui_sources})
    target_include_directories(console_sandbox_imgui PUBLIC
        "${imgui_SOURCE_DIR}"
        "${imgui_SOURCE_DIR}/backends"
    )
    set_target_properties(console_sandbox_imgui PROPERTIES CXX_EXTENSIONS OFF)
    if(WIN32)
        target_compile_definitions(console_sandbox_imgui PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(console_sandbox_imgui PUBLIC d3d11 dxgi d3dcompiler)
    elseif(APPLE)
        target_compile_options(console_sandbox_imgui PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
        target_link_libraries(console_sandbox_imgui PUBLIC
            "-framework Metal"
            "-framework QuartzCore"
            "-framework Cocoa"
        )
    endif()

    list(APPEND sandbox_extra_libs console_sandbox_imgui)
    list(APPEND sandbox_sources
        imgui_lcf_win.cpp
        console_widget.cpp
    )
    if(WIN32)
        list(APPEND sandbox_sources renderer_dx11.cpp)
    elseif(APPLE)
        list(APPEND sandbox_sources renderer_metal.mm)
    endif()
endif()

set(sandbox_target ${lib_target}_sandbox)
add_executable(${sandbox_target} ${sandbox_sources})
lcf_test_target(${sandbox_target} ${sandbox_extra_libs})
target_compile_definitions(${sandbox_target} PRIVATE
    LCF_CONSOLE_SANDBOX_HAS_GUI=$<BOOL:${sandbox_has_gui}>
)
if(WIN32)
    target_compile_definitions(${sandbox_target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
elseif(APPLE)
    target_compile_options(${sandbox_target} PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc;-Wall;-Wextra>")
    set_target_properties(${sandbox_target} PROPERTIES
        OBJCXX_STANDARD ${lib_cxx_standard}
        OBJCXX_STANDARD_REQUIRED ON
        OBJCXX_EXTENSIONS OFF
    )
endif()
target_compile_options(${sandbox_target} PRIVATE
    "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/W4;/utf-8>"
    "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang>:-Wall;-Wextra>"
)
