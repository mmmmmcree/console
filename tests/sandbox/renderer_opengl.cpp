#include "renderer.h"

#include "imgui_lcf_win.h"

#include <imgui_impl_opengl3.h>

#include <dlfcn.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <variant>

namespace lcf::console_sandbox {

namespace {

using EGLDisplay = void *;
using EGLConfig = void *;
using EGLContext = void *;
using EGLSurface = void *;
using EGLClientBuffer = void *;
using EGLenum = unsigned int;
using EGLint = std::int32_t;
using EGLBoolean = unsigned int;
using EGLAttrib = std::intptr_t;
using EGLNativeWindowType = std::uintptr_t;

inline constexpr EGLBoolean k_egl_true = 1u;
inline constexpr EGLDisplay k_egl_no_display = nullptr;
inline constexpr EGLContext k_egl_no_context = nullptr;
inline constexpr EGLSurface k_egl_no_surface = nullptr;

inline constexpr EGLint k_egl_none = 0x3038;
inline constexpr EGLint k_egl_surface_type = 0x3033;
inline constexpr EGLint k_egl_window_bit = 0x0004;
inline constexpr EGLint k_egl_renderable_type = 0x3040;
inline constexpr EGLint k_egl_opengl_bit = 0x0008;
inline constexpr EGLint k_egl_red_size = 0x3024;
inline constexpr EGLint k_egl_green_size = 0x3023;
inline constexpr EGLint k_egl_blue_size = 0x3022;
inline constexpr EGLint k_egl_alpha_size = 0x3021;
inline constexpr EGLint k_egl_depth_size = 0x3025;
inline constexpr EGLenum k_egl_opengl_api = 0x30A2;
inline constexpr EGLint k_egl_context_major_version = 0x3098;
inline constexpr EGLint k_egl_context_minor_version = 0x30FB;
inline constexpr EGLint k_egl_context_opengl_profile_mask = 0x30FD;
inline constexpr EGLint k_egl_context_opengl_core_profile_bit = 0x00000001;
inline constexpr EGLenum k_egl_platform_wayland_khr = 0x31D8;
inline constexpr EGLenum k_egl_platform_x11_khr = 0x31D5;
inline constexpr EGLenum k_egl_platform_xcb_ext = 0x31DC;
inline constexpr unsigned int k_gl_color_buffer_bit = 0x00004000u;

struct wl_egl_window;

struct EglApi
{
    void * m_egl_lib = nullptr;
    void * m_gl_lib = nullptr;
    void * m_wl_egl_lib = nullptr;
    void * m_x11_lib = nullptr;

    EGLDisplay (*get_platform_display)(EGLenum, void *, const EGLAttrib *) = nullptr;
    EGLDisplay (*get_platform_display_ext)(EGLenum, void *, const EGLint *) = nullptr;
    EGLDisplay (*get_display)(void *) = nullptr;
    EGLBoolean (*initialize)(EGLDisplay, EGLint *, EGLint *) = nullptr;
    EGLBoolean (*terminate)(EGLDisplay) = nullptr;
    EGLBoolean (*bind_api)(EGLenum) = nullptr;
    EGLBoolean (*choose_config)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *) = nullptr;
    EGLContext (*create_context)(EGLDisplay, EGLConfig, EGLContext, const EGLint *) = nullptr;
    EGLBoolean (*destroy_context)(EGLDisplay, EGLContext) = nullptr;
    EGLSurface (*create_platform_window_surface)(EGLDisplay, EGLConfig, void *, const EGLAttrib *) = nullptr;
    EGLSurface (*create_window_surface)(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *) = nullptr;
    EGLBoolean (*destroy_surface)(EGLDisplay, EGLSurface) = nullptr;
    EGLBoolean (*make_current)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = nullptr;
    EGLBoolean (*swap_buffers)(EGLDisplay, EGLSurface) = nullptr;
    EGLBoolean (*swap_interval)(EGLDisplay, EGLint) = nullptr;
    void * (*get_proc_address)(const char *) = nullptr;

    void (*gl_viewport)(std::int32_t, std::int32_t, std::int32_t, std::int32_t) = nullptr;
    void (*gl_clear_color)(float, float, float, float) = nullptr;
    void (*gl_clear)(unsigned int) = nullptr;

    wl_egl_window * (*wl_egl_window_create)(void *, int, int) = nullptr;
    void (*wl_egl_window_destroy)(wl_egl_window *) = nullptr;
    void (*wl_egl_window_resize)(wl_egl_window *, int, int, int, int) = nullptr;

    void * (*x_open_display)(const char *) = nullptr;
    int (*x_close_display)(void *) = nullptr;

    template <typename Fn>
    static bool load_sym(void * lib, const char * name, Fn & out) noexcept
    {
        out = reinterpret_cast<Fn>(::dlsym(lib, name));
        return out != nullptr;
    }

    bool load() noexcept
    {
        if (m_egl_lib and m_gl_lib) { return true; }
        m_egl_lib = ::dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
        if (not m_egl_lib) { m_egl_lib = ::dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL); }
        m_gl_lib = ::dlopen("libGL.so.1", RTLD_NOW | RTLD_LOCAL);
        if (not m_gl_lib) { m_gl_lib = ::dlopen("libGL.so", RTLD_NOW | RTLD_LOCAL); }
        if (not m_egl_lib or not m_gl_lib) { return false; }

        bool ok = true;
        ok = load_sym(m_egl_lib, "eglGetDisplay", get_display) and ok;
        ok = load_sym(m_egl_lib, "eglInitialize", initialize) and ok;
        ok = load_sym(m_egl_lib, "eglTerminate", terminate) and ok;
        ok = load_sym(m_egl_lib, "eglBindAPI", bind_api) and ok;
        ok = load_sym(m_egl_lib, "eglChooseConfig", choose_config) and ok;
        ok = load_sym(m_egl_lib, "eglCreateContext", create_context) and ok;
        ok = load_sym(m_egl_lib, "eglDestroyContext", destroy_context) and ok;
        ok = load_sym(m_egl_lib, "eglCreateWindowSurface", create_window_surface) and ok;
        ok = load_sym(m_egl_lib, "eglDestroySurface", destroy_surface) and ok;
        ok = load_sym(m_egl_lib, "eglMakeCurrent", make_current) and ok;
        ok = load_sym(m_egl_lib, "eglSwapBuffers", swap_buffers) and ok;
        ok = load_sym(m_egl_lib, "eglSwapInterval", swap_interval) and ok;
        ok = load_sym(m_egl_lib, "eglGetProcAddress", get_proc_address) and ok;

        (void)load_sym(m_egl_lib, "eglGetPlatformDisplay", get_platform_display);
        (void)load_sym(m_egl_lib, "eglCreatePlatformWindowSurface", create_platform_window_surface);
        if (get_proc_address) {
            get_platform_display_ext = reinterpret_cast<decltype(get_platform_display_ext)>(get_proc_address("eglGetPlatformDisplayEXT"));
        }

        ok = load_sym(m_gl_lib, "glViewport", gl_viewport) and ok;
        ok = load_sym(m_gl_lib, "glClearColor", gl_clear_color) and ok;
        ok = load_sym(m_gl_lib, "glClear", gl_clear) and ok;
        return ok;
    }

    bool loadWaylandEgl() noexcept
    {
        if (m_wl_egl_lib) { return true; }
        m_wl_egl_lib = ::dlopen("libwayland-egl.so.1", RTLD_NOW | RTLD_LOCAL);
        if (not m_wl_egl_lib) { m_wl_egl_lib = ::dlopen("libwayland-egl.so", RTLD_NOW | RTLD_LOCAL); }
        if (not m_wl_egl_lib) { return false; }
        return load_sym(m_wl_egl_lib, "wl_egl_window_create", wl_egl_window_create)
            and load_sym(m_wl_egl_lib, "wl_egl_window_destroy", wl_egl_window_destroy)
            and load_sym(m_wl_egl_lib, "wl_egl_window_resize", wl_egl_window_resize);
    }

    bool loadX11() noexcept
    {
        if (m_x11_lib) { return true; }
        m_x11_lib = ::dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
        if (not m_x11_lib) { m_x11_lib = ::dlopen("libX11.so", RTLD_NOW | RTLD_LOCAL); }
        if (not m_x11_lib) { return false; }
        return load_sym(m_x11_lib, "XOpenDisplay", x_open_display)
            and load_sym(m_x11_lib, "XCloseDisplay", x_close_display);
    }
};

EglApi & egl_api() noexcept
{
    static EglApi api {};
    return api;
}

class OpenGlWindowRenderer final : public WindowRenderer
{
public:
    ~OpenGlWindowRenderer() noexcept override
    {
        auto & api = egl_api();
        if (m_imgui_ctx) {
            if (m_egl_display != k_egl_no_display and m_egl_context != k_egl_no_context and m_egl_surface != k_egl_no_surface) {
                (void)api.make_current(m_egl_display, m_egl_surface, m_egl_surface, m_egl_context);
            }
            ImGui::SetCurrentContext(m_imgui_ctx);
            ImGui_ImplOpenGL3_Shutdown();
            ImGui::DestroyContext(m_imgui_ctx);
            m_imgui_ctx = nullptr;
        }
        if (m_egl_display != k_egl_no_display) {
            (void)api.make_current(m_egl_display, k_egl_no_surface, k_egl_no_surface, k_egl_no_context);
            if (m_egl_surface != k_egl_no_surface) { (void)api.destroy_surface(m_egl_display, m_egl_surface); }
            if (m_egl_context != k_egl_no_context) { (void)api.destroy_context(m_egl_display, m_egl_context); }
        }
        if (m_wl_egl_window and api.wl_egl_window_destroy) { api.wl_egl_window_destroy(m_wl_egl_window); }
        if (m_x11_display and api.x_close_display) { (void)api.x_close_display(m_x11_display); }
    }

    bool init(const lcf::win::platform::WindowHandle & handle, lcf::win::PixelSize pixel_size, float dpi_scale)
    {
        auto & api = egl_api();
        if (not api.load()) { return false; }

        m_width = std::max(1u, pixel_size.getWidth());
        m_height = std::max(1u, pixel_size.getHeight());

        EGLConfig config = nullptr;
        const auto choose_and_init_display = [&](EGLDisplay dpy) -> bool {
            if (dpy == k_egl_no_display) { return false; }
            EGLint major = 0, minor = 0;
            if (api.initialize(dpy, &major, &minor) != k_egl_true) { return false; }
            if (api.bind_api(k_egl_opengl_api) != k_egl_true) { return false; }
            constexpr EGLint k_cfg_attribs[] {
                k_egl_surface_type, k_egl_window_bit,
                k_egl_renderable_type, k_egl_opengl_bit,
                k_egl_red_size, 8,
                k_egl_green_size, 8,
                k_egl_blue_size, 8,
                k_egl_alpha_size, 8,
                k_egl_depth_size, 0,
                k_egl_none,
            };
            EGLint num_configs = 0;
            if (api.choose_config(dpy, k_cfg_attribs, &config, 1, &num_configs) != k_egl_true or num_configs < 1) { return false; }
            m_egl_display = dpy;
            return true;
        };

        const bool surface_ok = std::visit([&](const auto & native) -> bool {
            using T = std::decay_t<decltype(native)>;
            if constexpr (std::is_same_v<T, lcf::win::platform::WaylandWindowHandle>) {
                if (not native.isValid() or not api.loadWaylandEgl()) { return false; }
                EGLDisplay dpy = k_egl_no_display;
                if (api.get_platform_display) {
                    dpy = api.get_platform_display(k_egl_platform_wayland_khr, native.getDisplay(), nullptr);
                }
                if (dpy == k_egl_no_display and api.get_platform_display_ext) {
                    dpy = api.get_platform_display_ext(k_egl_platform_wayland_khr, native.getDisplay(), nullptr);
                }
                if (dpy == k_egl_no_display) { dpy = api.get_display(native.getDisplay()); }
                if (not choose_and_init_display(dpy)) { return false; }

                m_wl_egl_window = api.wl_egl_window_create(native.getSurface(), static_cast<int>(m_width), static_cast<int>(m_height));
                if (not m_wl_egl_window) { return false; }
                if (api.create_platform_window_surface) {
                    m_egl_surface = api.create_platform_window_surface(m_egl_display, config, m_wl_egl_window, nullptr);
                }
                if (m_egl_surface == k_egl_no_surface) {
                    m_egl_surface = api.create_window_surface(m_egl_display, config, reinterpret_cast<EGLNativeWindowType>(m_wl_egl_window), nullptr);
                }
                return m_egl_surface != k_egl_no_surface;
            } else {
                if (not native.isValid()) { return false; }
                // Prefer direct EGL_EXT_platform_xcb; fall back to X11 display if Mesa lacks XCB platform.
                EGLDisplay dpy = k_egl_no_display;
                bool use_xcb_platform = false;
                if (api.get_platform_display_ext) {
                    dpy = api.get_platform_display_ext(k_egl_platform_xcb_ext, native.getConnection(), nullptr);
                    use_xcb_platform = (dpy != k_egl_no_display);
                }
                if (dpy == k_egl_no_display and api.get_platform_display) {
                    dpy = api.get_platform_display(k_egl_platform_xcb_ext, native.getConnection(), nullptr);
                    use_xcb_platform = (dpy != k_egl_no_display);
                }
                if (use_xcb_platform and choose_and_init_display(dpy)) {
                    std::uint32_t xid = native.getWindow();
                    if (api.create_platform_window_surface) {
                        m_egl_surface = api.create_platform_window_surface(m_egl_display, config, &xid, nullptr);
                    }
                    if (m_egl_surface == k_egl_no_surface) {
                        m_egl_surface = api.create_window_surface(m_egl_display, config, static_cast<EGLNativeWindowType>(xid), nullptr);
                    }
                    if (m_egl_surface != k_egl_no_surface) { return true; }
                }
                if (not api.loadX11()) { return false; }
                m_x11_display = api.x_open_display(nullptr);
                if (not m_x11_display) { return false; }
                dpy = api.get_platform_display
                    ? api.get_platform_display(k_egl_platform_x11_khr, m_x11_display, nullptr)
                    : api.get_display(m_x11_display);
                if (not choose_and_init_display(dpy)) { return false; }
                m_egl_surface = api.create_window_surface(
                    m_egl_display, config, static_cast<EGLNativeWindowType>(native.getWindow()), nullptr);
                return m_egl_surface != k_egl_no_surface;
            }
        }, handle);
        if (not surface_ok) { return false; }

        constexpr EGLint k_ctx_attribs_33[] {
            k_egl_context_major_version, 3,
            k_egl_context_minor_version, 3,
            k_egl_context_opengl_profile_mask, k_egl_context_opengl_core_profile_bit,
            k_egl_none,
        };
        m_egl_context = api.create_context(m_egl_display, config, k_egl_no_context, k_ctx_attribs_33);
        const char * glsl_version = "#version 330 core";
        if (m_egl_context == k_egl_no_context) {
            constexpr EGLint k_ctx_attribs_30[] {k_egl_context_major_version, 3, k_egl_context_minor_version, 0, k_egl_none};
            m_egl_context = api.create_context(m_egl_display, config, k_egl_no_context, k_ctx_attribs_30);
            glsl_version = "#version 130";
        }
        if (m_egl_context == k_egl_no_context) { return false; }
        if (api.make_current(m_egl_display, m_egl_surface, m_egl_surface, m_egl_context) != k_egl_true) { return false; }
        (void)api.swap_interval(m_egl_display, 1);

        m_imgui_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(m_imgui_ctx);
        init_imgui_style_and_fonts(ImGui::GetIO(), dpi_scale);
        return ImGui_ImplOpenGL3_Init(glsl_version);
    }

    ImGuiContext * getImGuiContext() const noexcept override { return m_imgui_ctx; }

    void resize(lcf::win::PixelSize pixel_size) override
    {
        if (pixel_size.isEmpty()) { return; }
        m_width = pixel_size.getWidth();
        m_height = pixel_size.getHeight();
        auto & api = egl_api();
        if (m_wl_egl_window and api.wl_egl_window_resize) {
            api.wl_egl_window_resize(m_wl_egl_window, static_cast<int>(m_width), static_cast<int>(m_height), 0, 0);
        }
    }

    bool beginFrame(float clear_r, float clear_g, float clear_b) override
    {
        if (not m_imgui_ctx or m_egl_display == k_egl_no_display) { return false; }
        auto & api = egl_api();
        if (api.make_current(m_egl_display, m_egl_surface, m_egl_surface, m_egl_context) != k_egl_true) { return false; }
        m_clear_r = clear_r;
        m_clear_g = clear_g;
        m_clear_b = clear_b;
        ImGui::SetCurrentContext(m_imgui_ctx);
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::NewFrame();
        return true;
    }

    void endFrame() override
    {
        if (not m_imgui_ctx or m_egl_display == k_egl_no_display) { return; }
        auto & api = egl_api();
        if (api.make_current(m_egl_display, m_egl_surface, m_egl_surface, m_egl_context) != k_egl_true) { return; }
        ImGui::SetCurrentContext(m_imgui_ctx);
        ImGui::Render();
        api.gl_viewport(0, 0, static_cast<std::int32_t>(m_width), static_cast<std::int32_t>(m_height));
        api.gl_clear_color(m_clear_r, m_clear_g, m_clear_b, 1.0f);
        api.gl_clear(k_gl_color_buffer_bit);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        (void)api.swap_buffers(m_egl_display, m_egl_surface);
    }
private:
    EGLDisplay m_egl_display = k_egl_no_display;
    EGLSurface m_egl_surface = k_egl_no_surface;
    EGLContext m_egl_context = k_egl_no_context;
    wl_egl_window * m_wl_egl_window = nullptr;
    void * m_x11_display = nullptr;
    std::uint32_t m_width = 1u;
    std::uint32_t m_height = 1u;
    float m_clear_r = 0.08f;
    float m_clear_g = 0.10f;
    float m_clear_b = 0.14f;
    ImGuiContext * m_imgui_ctx = nullptr;
};

} // namespace

std::unique_ptr<WindowRenderer> WindowRenderer::create(
    const lcf::win::platform::WindowHandle & handle,
    lcf::win::PixelSize pixel_size,
    float dpi_scale)
{
    if (not lcf::win::platform::is_valid(handle)) { return nullptr; }
    auto renderer = std::make_unique<OpenGlWindowRenderer>();
    if (not renderer->init(handle, pixel_size, dpi_scale)) { return nullptr; }
    return renderer;
}

} // namespace lcf::console_sandbox
