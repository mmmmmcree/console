#include "renderer.h"

#include "imgui_lcf_win.h"

#include <imgui_impl_dx11.h>

#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>

namespace lcf::console_sandbox {

namespace {

template <typename T>
class ComPtr
{
public:
    ~ComPtr() noexcept { this->reset(); }
    ComPtr() noexcept = default;
    ComPtr(const ComPtr &) = delete;
    ComPtr & operator=(const ComPtr &) = delete;
    T * get() const noexcept { return m_ptr; }
    T * operator->() const noexcept { return m_ptr; }
    T ** put() noexcept { this->reset(); return &m_ptr; }
    explicit operator bool() const noexcept { return m_ptr != nullptr; }
    void reset() noexcept
    {
        if (m_ptr) { m_ptr->Release(); m_ptr = nullptr; }
    }
private:
    T * m_ptr = nullptr;
};

class Dx11WindowRenderer final : public WindowRenderer
{
public:
    ~Dx11WindowRenderer() noexcept override
    {
        if (m_imgui_ctx) {
            ImGui::SetCurrentContext(m_imgui_ctx);
            ImGui_ImplDX11_Shutdown();
            ImGui::DestroyContext(m_imgui_ctx);
            m_imgui_ctx = nullptr;
        }
        m_rtv.reset();
        m_swapchain.reset();
        m_context.reset();
        m_device.reset();
    }

    bool init(HWND hwnd, lcf::win::PixelSize pixel_size, float dpi_scale)
    {
        DXGI_SWAP_CHAIN_DESC sd {};
        sd.BufferCount = 2;
        sd.BufferDesc.Width = std::max(1u, pixel_size.getWidth());
        sd.BufferDesc.Height = std::max(1u, pixel_size.getHeight());
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.RefreshRate.Numerator = 60;
        sd.BufferDesc.RefreshRate.Denominator = 1;
        sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = hwnd;
        sd.SampleDesc.Count = 1;
        sd.SampleDesc.Quality = 0;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        D3D_FEATURE_LEVEL feature_level {};
        constexpr D3D_FEATURE_LEVEL k_levels[2] {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, k_levels, 2, D3D11_SDK_VERSION,
            &sd, m_swapchain.put(), m_device.put(), &feature_level, m_context.put());
        if (FAILED(hr)) {
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, k_levels, 2, D3D11_SDK_VERSION,
                &sd, m_swapchain.put(), m_device.put(), &feature_level, m_context.put());
        }
        if (FAILED(hr)) { return false; }

        if (not this->createRenderTarget()) { return false; }

        m_imgui_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(m_imgui_ctx);
        ImGuiViewport * main_viewport = ImGui::GetMainViewport();
        main_viewport->PlatformHandle = main_viewport->PlatformHandleRaw = static_cast<void *>(hwnd);
        init_imgui_style_and_fonts(ImGui::GetIO(), dpi_scale);
        return ImGui_ImplDX11_Init(m_device.get(), m_context.get());
    }

    ImGuiContext * getImGuiContext() const noexcept override { return m_imgui_ctx; }

    void resize(lcf::win::PixelSize pixel_size) override
    {
        if (not m_swapchain or pixel_size.isEmpty()) { return; }
        m_rtv.reset();
        (void)m_swapchain->ResizeBuffers(0, pixel_size.getWidth(), pixel_size.getHeight(), DXGI_FORMAT_UNKNOWN, 0);
        (void)this->createRenderTarget();
    }

    bool beginFrame(float clear_r, float clear_g, float clear_b) override
    {
        if (not m_rtv or not m_imgui_ctx) { return false; }
        m_clear_color[0] = clear_r;
        m_clear_color[1] = clear_g;
        m_clear_color[2] = clear_b;
        m_clear_color[3] = 1.0f;
        ImGui::SetCurrentContext(m_imgui_ctx);
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        return true;
    }

    void endFrame() override
    {
        if (not m_rtv or not m_imgui_ctx) { return; }
        ImGui::SetCurrentContext(m_imgui_ctx);
        ImGui::Render();
        ID3D11RenderTargetView * rtv = m_rtv.get();
        m_context->OMSetRenderTargets(1, &rtv, nullptr);
        m_context->ClearRenderTargetView(rtv, m_clear_color);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        (void)m_swapchain->Present(1, 0);
    }
private:
    bool createRenderTarget()
    {
        ComPtr<ID3D11Texture2D> back_buffer;
        if (FAILED(m_swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(back_buffer.put())))) {
            return false;
        }
        return SUCCEEDED(m_device->CreateRenderTargetView(back_buffer.get(), nullptr, m_rtv.put()));
    }
private:
    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<IDXGISwapChain> m_swapchain;
    ComPtr<ID3D11RenderTargetView> m_rtv;
    ImGuiContext * m_imgui_ctx = nullptr;
    float m_clear_color[4] {0.08f, 0.10f, 0.14f, 1.0f};
};

} // namespace

std::unique_ptr<WindowRenderer> WindowRenderer::create(
    const lcf::win::platform::WindowHandle & handle,
    lcf::win::PixelSize pixel_size,
    float dpi_scale)
{
    auto * hwnd = static_cast<HWND>(handle.getHwnd());
    if (not hwnd) { return nullptr; }
    auto renderer = std::make_unique<Dx11WindowRenderer>();
    if (not renderer->init(hwnd, pixel_size, dpi_scale)) { return nullptr; }
    return renderer;
}

} // namespace lcf::console_sandbox
