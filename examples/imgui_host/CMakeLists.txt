lcf_fetch_deps_manifest("${CMAKE_CURRENT_LIST_DIR}/deps.json")

set(imgui_host_target ${lib_example_target_prefix}_imgui_host)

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

add_library(${imgui_host_target}_imgui STATIC EXCLUDE_FROM_ALL ${imgui_sources})
target_include_directories(${imgui_host_target}_imgui PUBLIC
    "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends"
)
set_target_properties(${imgui_host_target}_imgui PROPERTIES
    CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES OFF
)
if(WIN32)
    target_compile_definitions(${imgui_host_target}_imgui PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS
    )
    target_link_libraries(${imgui_host_target}_imgui PUBLIC d3d11 dxgi d3dcompiler imm32)
elseif(APPLE)
    target_compile_options(${imgui_host_target}_imgui PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
    target_link_libraries(${imgui_host_target}_imgui PUBLIC
        "-framework Metal"
        "-framework QuartzCore"
        "-framework Cocoa"
    )
elseif(UNIX)
    target_link_libraries(${imgui_host_target}_imgui PUBLIC ${CMAKE_DL_LIBS})
endif()

set(imgui_host_sources
    imgui_host_main.cpp
    imgui_lcf_win.cpp
    console_widget.cpp
)
if(WIN32)
    list(APPEND imgui_host_sources renderer_dx11.cpp)
elseif(APPLE)
    list(APPEND imgui_host_sources renderer_metal.mm)
elseif(UNIX)
    list(APPEND imgui_host_sources renderer_opengl.cpp)
endif()

add_executable(${imgui_host_target} ${lib_example_exclude_from_all} ${imgui_host_sources})
lcf_executable_target(${imgui_host_target}
    LCFLog::log
    LCFWindow::window
    ${imgui_host_target}_imgui
)

if(WIN32)
    target_compile_definitions(${imgui_host_target} PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        UNICODE
        _UNICODE
    )
elseif(APPLE)
    target_compile_options(${imgui_host_target} PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc;-Wall;-Wextra>")
    set_target_properties(${imgui_host_target} PROPERTIES
        OBJCXX_STANDARD ${CMAKE_CXX_STANDARD}
        OBJCXX_STANDARD_REQUIRED ON
        OBJCXX_EXTENSIONS OFF
    )
endif()
