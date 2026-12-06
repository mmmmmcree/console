#pragma once

#include <window/window.h>

#include <imgui.h>

#include <memory>

namespace lcf::console_sandbox {

class WindowRenderer
{
public:
    static std::unique_ptr<WindowRenderer> create(
        const lcf::win::platform::WindowHandle & handle,
        lcf::win::PixelSize pixel_size,
        float dpi_scale);
public:
    virtual ~WindowRenderer() noexcept = default;
    virtual ImGuiContext * getImGuiContext() const noexcept = 0;
    virtual void resize(lcf::win::PixelSize pixel_size) = 0;
    virtual bool beginFrame(float clear_r, float clear_g, float clear_b) = 0;
    virtual void endFrame() = 0;
};

} // namespace lcf::console_sandbox
