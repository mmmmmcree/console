#include "renderer.h"

#include "imgui_lcf_win.h"

#include <imgui_impl_metal.h>

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

namespace lcf::console_sandbox {

namespace {

class MetalWindowRenderer final : public WindowRenderer
{
public:
    ~MetalWindowRenderer() noexcept override
    {
        if (m_imgui_ctx) {
            ImGui::SetCurrentContext(m_imgui_ctx);
            ImGui_ImplMetal_Shutdown();
            ImGui::DestroyContext(m_imgui_ctx);
            m_imgui_ctx = nullptr;
        }
        m_command_queue = nil;
        m_device = nil;
        m_layer = nil;
    }

    bool init(CAMetalLayer * layer, float dpi_scale)
    {
        if (not layer) { return false; }
        m_layer = layer;
        m_device = MTLCreateSystemDefaultDevice();
        if (not m_device) { return false; }
        m_layer.device = m_device;
        m_layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        m_command_queue = [m_device newCommandQueue];
        if (not m_command_queue) { return false; }

        m_imgui_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(m_imgui_ctx);
        init_imgui_style_and_fonts(ImGui::GetIO(), dpi_scale);
        return ImGui_ImplMetal_Init(m_device);
    }

    ImGuiContext * getImGuiContext() const noexcept override { return m_imgui_ctx; }

    void resize(lcf::win::PixelSize pixel_size) override
    {
        if (not m_layer or pixel_size.isEmpty()) { return; }
        m_layer.drawableSize = CGSizeMake(pixel_size.getWidth(), pixel_size.getHeight());
    }

    bool beginFrame(float clear_r, float clear_g, float clear_b) override
    {
        if (not m_layer or not m_imgui_ctx) { return false; }
        m_drawable = [m_layer nextDrawable];
        if (not m_drawable) { return false; }
        m_pass_desc = [MTLRenderPassDescriptor renderPassDescriptor];
        m_pass_desc.colorAttachments[0].texture = m_drawable.texture;
        m_pass_desc.colorAttachments[0].loadAction = MTLLoadActionClear;
        m_pass_desc.colorAttachments[0].storeAction = MTLStoreActionStore;
        m_pass_desc.colorAttachments[0].clearColor = MTLClearColorMake(clear_r, clear_g, clear_b, 1.0);

        ImGui::SetCurrentContext(m_imgui_ctx);
        ImGui_ImplMetal_NewFrame(m_pass_desc);
        ImGui::NewFrame();
        return true;
    }

    void endFrame() override
    {
        if (not m_drawable or not m_pass_desc or not m_imgui_ctx) { return; }
        ImGui::SetCurrentContext(m_imgui_ctx);
        ImGui::Render();

        id<MTLCommandBuffer> cmd_buf = [m_command_queue commandBuffer];
        id<MTLRenderCommandEncoder> encoder = [cmd_buf renderCommandEncoderWithDescriptor:m_pass_desc];
        ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), cmd_buf, encoder);
        [encoder endEncoding];
        [cmd_buf presentDrawable:m_drawable];
        [cmd_buf commit];

        m_drawable = nil;
        m_pass_desc = nil;
    }
private:
    CAMetalLayer * m_layer = nil;
    id<MTLDevice> m_device = nil;
    id<MTLCommandQueue> m_command_queue = nil;
    id<CAMetalDrawable> m_drawable = nil;
    MTLRenderPassDescriptor * m_pass_desc = nil;
    ImGuiContext * m_imgui_ctx = nullptr;
};

} // namespace

std::unique_ptr<WindowRenderer> WindowRenderer::create(
    const lcf::win::platform::WindowHandle & handle,
    lcf::win::PixelSize,
    float dpi_scale)
{
    auto * layer = (__bridge CAMetalLayer *)const_cast<void *>(handle.getLayer());
    auto renderer = std::make_unique<MetalWindowRenderer>();
    if (not renderer->init(layer, dpi_scale)) { return nullptr; }
    return renderer;
}

} // namespace lcf::console_sandbox
