lcf_fetch_deps_manifest("${CMAKE_CURRENT_LIST_DIR}/deps.json")

set(imgui_host_target ${lib_example_target_prefix}_imgui_host)

set(imgui_sources
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
)
set(imgui_host_sources
    imgui_host_main.cpp
    backend/imgui_lcf_win.cpp
    ui/console_widget.cpp
)
set(imgui_backend_defines)
set(imgui_backend_libs)
set(imgui_host_defines)

if(WIN32)
    list(APPEND imgui_sources "${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp")
    list(APPEND imgui_host_sources backend/renderer_dx11.cpp)
    list(APPEND imgui_backend_defines NOMINMAX WIN32_LEAN_AND_MEAN IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS)
    list(APPEND imgui_backend_libs d3d11 dxgi d3dcompiler imm32)
    list(APPEND imgui_host_defines NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
elseif(APPLE)
    enable_language(OBJCXX)
    list(APPEND imgui_sources "${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm")
    list(APPEND imgui_host_sources backend/renderer_metal.mm)
    list(APPEND imgui_backend_libs "-framework Metal" "-framework QuartzCore" "-framework Cocoa")
elseif(UNIX)
    list(APPEND imgui_sources "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp")
    list(APPEND imgui_host_sources backend/renderer_opengl.cpp)
    list(APPEND imgui_backend_libs ${CMAKE_DL_LIBS})
else()
    message(FATAL_ERROR "Unsupported platform for ${imgui_host_target}.")
endif()

add_library(${imgui_host_target}_imgui STATIC EXCLUDE_FROM_ALL ${imgui_sources})
target_include_directories(${imgui_host_target}_imgui PUBLIC
    "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends"
)
target_compile_definitions(${imgui_host_target}_imgui PRIVATE ${imgui_backend_defines})
target_link_libraries(${imgui_host_target}_imgui PUBLIC ${imgui_backend_libs})
set_target_properties(${imgui_host_target}_imgui PROPERTIES
    CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES OFF
)

add_executable(${imgui_host_target} ${lib_example_exclude_from_all} ${imgui_host_sources})
lcf_executable_target(${imgui_host_target}
    LCFLog::log
    LCFWindow::window
    ${imgui_host_target}_imgui
)
target_include_directories(${imgui_host_target} PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
target_compile_definitions(${imgui_host_target} PRIVATE ${imgui_host_defines})

if(APPLE)
    set(_objcxx_std "${CMAKE_CXX_STANDARD}")
    if(NOT _objcxx_std)
        set(_objcxx_std ${lib_cxx_standard})
    endif()
    set_target_properties(${imgui_host_target}_imgui ${imgui_host_target} PROPERTIES
        OBJCXX_STANDARD ${_objcxx_std}
        OBJCXX_STANDARD_REQUIRED ON
        OBJCXX_EXTENSIONS OFF
    )
    target_compile_options(${imgui_host_target}_imgui PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
    target_compile_options(${imgui_host_target} PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc;-Wall;-Wextra>")
endif()
