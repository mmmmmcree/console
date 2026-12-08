include(FetchContent)

set(sandbox_has_gui ON)

block()
    set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
    set(BUILD_SHARED_LIBS OFF)
    set(LCF_LOG_BUILD_TESTS OFF)
    set(LCF_LOG_INSTALL OFF)
    set(LCF_LOG_USE_MODULES OFF)
    if(NOT TARGET LCFLog::log)
        FetchContent_Declare(log
            GIT_REPOSITORY https://github.com/mmmmmcree/log.git
            GIT_TAG d76687d3da5e2550205ba6d9dab31b58ca461bef)
        FetchContent_MakeAvailable(log)
    endif()

    set(LCF_WINDOW_BUILD_TESTS OFF)
    set(LCF_WINDOW_INSTALL OFF)
    set(LCF_WINDOW_USE_MODULES OFF)
    if(NOT TARGET LCFWindow::window)
        FetchContent_Declare(window
            GIT_REPOSITORY https://github.com/mmmmmcree/window.git
            GIT_TAG 0234736ebf10eb51a410f9a520187b7412a3d6b4)
        FetchContent_MakeAvailable(window)
    endif()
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
    elseif(UNIX)
        list(APPEND imgui_sources "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp")
    endif()

    add_library(console_sandbox_imgui STATIC ${imgui_sources})
    target_include_directories(console_sandbox_imgui PUBLIC
        "${imgui_SOURCE_DIR}"
        "${imgui_SOURCE_DIR}/backends"
    )
    set_target_properties(console_sandbox_imgui PROPERTIES
        CXX_EXTENSIONS OFF
        CXX_SCAN_FOR_MODULES OFF
    )
    if(WIN32)
        target_compile_definitions(console_sandbox_imgui PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
            IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS
        )
        target_link_libraries(console_sandbox_imgui PUBLIC d3d11 dxgi d3dcompiler imm32)
    elseif(APPLE)
        target_compile_options(console_sandbox_imgui PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
        target_link_libraries(console_sandbox_imgui PUBLIC
            "-framework Metal"
            "-framework QuartzCore"
            "-framework Cocoa"
        )
    elseif(UNIX)
        target_link_libraries(console_sandbox_imgui PUBLIC ${CMAKE_DL_LIBS})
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
    elseif(UNIX)
        list(APPEND sandbox_sources renderer_opengl.cpp)
    endif()
endif()

set(sandbox_target ${lib_target}_sandbox)
set(sandbox_test ${lib_target}.sandbox)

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

add_test(NAME ${sandbox_test}
    COMMAND ${sandbox_target} --smoke
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(${sandbox_test} PROPERTIES LABELS sandbox TIMEOUT 20)
