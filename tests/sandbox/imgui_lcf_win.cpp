#include "imgui_lcf_win.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <variant>

namespace win = lcf::win;

namespace lcf::console_sandbox {

namespace {

ImGuiKey to_imgui_key(win::KeyCode key) noexcept
{
    switch (key) {
        case win::KeyCode::eTab: { return ImGuiKey_Tab; }
        case win::KeyCode::eLeft: { return ImGuiKey_LeftArrow; }
        case win::KeyCode::eRight: { return ImGuiKey_RightArrow; }
        case win::KeyCode::eUp: { return ImGuiKey_UpArrow; }
        case win::KeyCode::eDown: { return ImGuiKey_DownArrow; }
        case win::KeyCode::ePageUp: { return ImGuiKey_PageUp; }
        case win::KeyCode::ePageDown: { return ImGuiKey_PageDown; }
        case win::KeyCode::eHome: { return ImGuiKey_Home; }
        case win::KeyCode::eEnd: { return ImGuiKey_End; }
        case win::KeyCode::eInsert: { return ImGuiKey_Insert; }
        case win::KeyCode::eDelete: { return ImGuiKey_Delete; }
        case win::KeyCode::eBackspace: { return ImGuiKey_Backspace; }
        case win::KeyCode::eSpace: { return ImGuiKey_Space; }
        case win::KeyCode::eEnter: { return ImGuiKey_Enter; }
        case win::KeyCode::eEscape: { return ImGuiKey_Escape; }
        case win::KeyCode::eApostrophe: { return ImGuiKey_Apostrophe; }
        case win::KeyCode::eComma: { return ImGuiKey_Comma; }
        case win::KeyCode::eMinus: { return ImGuiKey_Minus; }
        case win::KeyCode::ePeriod: { return ImGuiKey_Period; }
        case win::KeyCode::eSlash: { return ImGuiKey_Slash; }
        case win::KeyCode::eSemicolon: { return ImGuiKey_Semicolon; }
        case win::KeyCode::eEqual: { return ImGuiKey_Equal; }
        case win::KeyCode::eLeftBracket: { return ImGuiKey_LeftBracket; }
        case win::KeyCode::eBackslash: { return ImGuiKey_Backslash; }
        case win::KeyCode::eRightBracket: { return ImGuiKey_RightBracket; }
        case win::KeyCode::eGrave: { return ImGuiKey_GraveAccent; }
        case win::KeyCode::eCapsLock: { return ImGuiKey_CapsLock; }
        case win::KeyCode::eScrollLock: { return ImGuiKey_ScrollLock; }
        case win::KeyCode::eNumLock: { return ImGuiKey_NumLock; }
        case win::KeyCode::ePrintScreen: { return ImGuiKey_PrintScreen; }
        case win::KeyCode::ePause: { return ImGuiKey_Pause; }
        case win::KeyCode::eKp0: { return ImGuiKey_Keypad0; }
        case win::KeyCode::eKp1: { return ImGuiKey_Keypad1; }
        case win::KeyCode::eKp2: { return ImGuiKey_Keypad2; }
        case win::KeyCode::eKp3: { return ImGuiKey_Keypad3; }
        case win::KeyCode::eKp4: { return ImGuiKey_Keypad4; }
        case win::KeyCode::eKp5: { return ImGuiKey_Keypad5; }
        case win::KeyCode::eKp6: { return ImGuiKey_Keypad6; }
        case win::KeyCode::eKp7: { return ImGuiKey_Keypad7; }
        case win::KeyCode::eKp8: { return ImGuiKey_Keypad8; }
        case win::KeyCode::eKp9: { return ImGuiKey_Keypad9; }
        case win::KeyCode::eKpDecimal: { return ImGuiKey_KeypadDecimal; }
        case win::KeyCode::eKpDivide: { return ImGuiKey_KeypadDivide; }
        case win::KeyCode::eKpMultiply: { return ImGuiKey_KeypadMultiply; }
        case win::KeyCode::eKpSubtract: { return ImGuiKey_KeypadSubtract; }
        case win::KeyCode::eKpAdd: { return ImGuiKey_KeypadAdd; }
        case win::KeyCode::eKpEnter: { return ImGuiKey_KeypadEnter; }
        case win::KeyCode::eKpEqual: { return ImGuiKey_KeypadEqual; }
        case win::KeyCode::eLeftShift: { return ImGuiKey_LeftShift; }
        case win::KeyCode::eLeftControl: { return ImGuiKey_LeftCtrl; }
        case win::KeyCode::eLeftAlt: { return ImGuiKey_LeftAlt; }
        case win::KeyCode::eLeftSuper: { return ImGuiKey_LeftSuper; }
        case win::KeyCode::eRightShift: { return ImGuiKey_RightShift; }
        case win::KeyCode::eRightControl: { return ImGuiKey_RightCtrl; }
        case win::KeyCode::eRightAlt: { return ImGuiKey_RightAlt; }
        case win::KeyCode::eRightSuper: { return ImGuiKey_RightSuper; }
        case win::KeyCode::eMenu: { return ImGuiKey_Menu; }
        case win::KeyCode::eDigit0: { return ImGuiKey_0; }
        case win::KeyCode::eDigit1: { return ImGuiKey_1; }
        case win::KeyCode::eDigit2: { return ImGuiKey_2; }
        case win::KeyCode::eDigit3: { return ImGuiKey_3; }
        case win::KeyCode::eDigit4: { return ImGuiKey_4; }
        case win::KeyCode::eDigit5: { return ImGuiKey_5; }
        case win::KeyCode::eDigit6: { return ImGuiKey_6; }
        case win::KeyCode::eDigit7: { return ImGuiKey_7; }
        case win::KeyCode::eDigit8: { return ImGuiKey_8; }
        case win::KeyCode::eDigit9: { return ImGuiKey_9; }
        case win::KeyCode::eA: { return ImGuiKey_A; }
        case win::KeyCode::eB: { return ImGuiKey_B; }
        case win::KeyCode::eC: { return ImGuiKey_C; }
        case win::KeyCode::eD: { return ImGuiKey_D; }
        case win::KeyCode::eE: { return ImGuiKey_E; }
        case win::KeyCode::eF: { return ImGuiKey_F; }
        case win::KeyCode::eG: { return ImGuiKey_G; }
        case win::KeyCode::eH: { return ImGuiKey_H; }
        case win::KeyCode::eI: { return ImGuiKey_I; }
        case win::KeyCode::eJ: { return ImGuiKey_J; }
        case win::KeyCode::eK: { return ImGuiKey_K; }
        case win::KeyCode::eL: { return ImGuiKey_L; }
        case win::KeyCode::eM: { return ImGuiKey_M; }
        case win::KeyCode::eN: { return ImGuiKey_N; }
        case win::KeyCode::eO: { return ImGuiKey_O; }
        case win::KeyCode::eP: { return ImGuiKey_P; }
        case win::KeyCode::eQ: { return ImGuiKey_Q; }
        case win::KeyCode::eR: { return ImGuiKey_R; }
        case win::KeyCode::eS: { return ImGuiKey_S; }
        case win::KeyCode::eT: { return ImGuiKey_T; }
        case win::KeyCode::eU: { return ImGuiKey_U; }
        case win::KeyCode::eV: { return ImGuiKey_V; }
        case win::KeyCode::eW: { return ImGuiKey_W; }
        case win::KeyCode::eX: { return ImGuiKey_X; }
        case win::KeyCode::eY: { return ImGuiKey_Y; }
        case win::KeyCode::eZ: { return ImGuiKey_Z; }
        case win::KeyCode::eF1: { return ImGuiKey_F1; }
        case win::KeyCode::eF2: { return ImGuiKey_F2; }
        case win::KeyCode::eF3: { return ImGuiKey_F3; }
        case win::KeyCode::eF4: { return ImGuiKey_F4; }
        case win::KeyCode::eF5: { return ImGuiKey_F5; }
        case win::KeyCode::eF6: { return ImGuiKey_F6; }
        case win::KeyCode::eF7: { return ImGuiKey_F7; }
        case win::KeyCode::eF8: { return ImGuiKey_F8; }
        case win::KeyCode::eF9: { return ImGuiKey_F9; }
        case win::KeyCode::eF10: { return ImGuiKey_F10; }
        case win::KeyCode::eF11: { return ImGuiKey_F11; }
        case win::KeyCode::eF12: { return ImGuiKey_F12; }
        default: { return ImGuiKey_None; }
    }
}

int to_imgui_mouse_button(win::MouseButton button) noexcept
{
    switch (button) {
        case win::MouseButton::eLeft: { return 0; }
        case win::MouseButton::eRight: { return 1; }
        case win::MouseButton::eMiddle: { return 2; }
        case win::MouseButton::eX1: { return 3; }
        case win::MouseButton::eX2: { return 4; }
        default: { return -1; }
    }
}

void sync_mods(ImGuiIO & io, win::KeyModFlags mods) noexcept
{
    io.AddKeyEvent(ImGuiMod_Ctrl, win::has_flags(mods, win::KeyModFlags::eControl));
    io.AddKeyEvent(ImGuiMod_Shift, win::has_flags(mods, win::KeyModFlags::eShift));
    io.AddKeyEvent(ImGuiMod_Alt, win::has_flags(mods, win::KeyModFlags::eAlt));
    io.AddKeyEvent(ImGuiMod_Super, win::has_flags(mods, win::KeyModFlags::eSuper));
}

} // namespace

void init_imgui_style_and_fonts(ImGuiIO & io, float dpi_scale)
{
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

    ImGui::StyleColorsDark();
    ImGuiStyle & style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.ScrollbarRounding = 4.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.09f, 0.10f, 0.12f, 0.94f);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0.07f, 0.08f, 0.10f, 1.00f);

    const float scale = std::max(1.0f, dpi_scale);
    const float font_px = std::round(16.0f * scale);
#if defined(_WIN32)
    style.ScaleAllSizes(scale);
#endif
    bool loaded = false;
#if defined(_WIN32)
    const char * mono_path = "C:/Windows/Fonts/consola.ttf";
    const char * cjk_path = "C:/Windows/Fonts/msyh.ttc";
#elif defined(__APPLE__)
    const char * mono_path = "/System/Library/Fonts/Menlo.ttc";
    const char * cjk_path = "/System/Library/Fonts/PingFang.ttc";
#elif defined(__linux__)
    const char * mono_path = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf";
    const char * cjk_path = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc";
#else
    const char * mono_path = nullptr;
    const char * cjk_path = nullptr;
#endif
    if (mono_path and std::filesystem::exists(mono_path)) {
        if (io.Fonts->AddFontFromFileTTF(mono_path, font_px) != nullptr) {
            loaded = true;
            if (cjk_path and std::filesystem::exists(cjk_path)) {
                ImFontConfig merge_cfg {};
                merge_cfg.MergeMode = true;
                io.Fonts->AddFontFromFileTTF(cjk_path, font_px, &merge_cfg, io.Fonts->GetGlyphRangesChineseFull());
            }
        }
    }
    if (not loaded) { io.Fonts->AddFontDefault(); }
#if defined(_WIN32)
    io.FontGlobalScale = 1.0f;
#else
    io.FontGlobalScale = 1.0f / scale;
#endif
}

void feed_window_event_to_imgui(ImGuiContext * ctx, const win::Event & ev, float dpi_scale)
{
    (void)dpi_scale;
    if (not ctx) { return; }
    ImGui::SetCurrentContext(ctx);
    ImGuiIO & io = ImGui::GetIO();

    std::visit([&](const auto & payload) {
        using T = std::decay_t<decltype(payload)>;
        if constexpr (std::is_same_v<T, win::PointerMoveEvent>) {
            io.AddMousePosEvent(payload.getX(), payload.getY());
        } else if constexpr (std::is_same_v<T, win::PointerLeaveEvent>) {
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        } else if constexpr (std::is_same_v<T, win::MouseButtonPressedEvent>) {
            sync_mods(io, payload.getMods());
            if (const int btn = to_imgui_mouse_button(payload.getButton()); btn >= 0) {
                io.AddMousePosEvent(payload.getX(), payload.getY());
                io.AddMouseButtonEvent(btn, true);
            }
        } else if constexpr (std::is_same_v<T, win::MouseButtonReleasedEvent>) {
            sync_mods(io, payload.getMods());
            if (const int btn = to_imgui_mouse_button(payload.getButton()); btn >= 0) {
                io.AddMousePosEvent(payload.getX(), payload.getY());
                io.AddMouseButtonEvent(btn, false);
            }
        } else if constexpr (std::is_same_v<T, win::MouseScrollEvent>) {
            sync_mods(io, payload.getMods());
            io.AddMouseWheelEvent(payload.getDeltaX(), payload.getDeltaY());
        } else if constexpr (std::is_same_v<T, win::FocusGainedEvent>) {
            io.AddFocusEvent(true);
        } else if constexpr (std::is_same_v<T, win::FocusLostEvent>) {
            io.AddFocusEvent(false);
        } else if constexpr (std::is_same_v<T, win::KeyPressedEvent>) {
            sync_mods(io, payload.getMods());
            if (const ImGuiKey ik = to_imgui_key(payload.getKey()); ik != ImGuiKey_None) {
                io.AddKeyEvent(ik, true);
            }
        } else if constexpr (std::is_same_v<T, win::KeyReleasedEvent>) {
            sync_mods(io, payload.getMods());
            if (const ImGuiKey ik = to_imgui_key(payload.getKey()); ik != ImGuiKey_None) {
                io.AddKeyEvent(ik, false);
            }
        } else if constexpr (std::is_same_v<T, win::TextInputEvent>) {
            std::array<char, 24> nul_term {};
            const auto sv = payload.getText();
            std::copy_n(sv.data(), sv.size(), nul_term.data());
            io.AddInputCharactersUTF8(nul_term.data());
        }
    }, ev.getPayload());
}

void begin_imgui_window_frame(ImGuiContext * ctx, const win::WindowStateSnapshot & snap, float delta_seconds)
{
    if (not ctx) { return; }
    ImGui::SetCurrentContext(ctx);
    ImGuiIO & io = ImGui::GetIO();
    const auto [pw, ph] = snap.getPixelSize();
#if defined(_WIN32)
    // ImGui DX11 renders directly in pixel space (viewport = DisplaySize, ignoring FramebufferScale).
    io.DisplaySize = ImVec2(static_cast<float>(std::max(1u, pw)), static_cast<float>(std::max(1u, ph)));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
#else
    const auto [lw, lh] = snap.getLogicalSize();
    io.DisplaySize = ImVec2(static_cast<float>(std::max(1u, lw)), static_cast<float>(std::max(1u, lh)));
    io.DisplayFramebufferScale = ImVec2(
        lw > 0u ? static_cast<float>(pw) / static_cast<float>(lw) : 1.0f,
        lh > 0u ? static_cast<float>(ph) / static_cast<float>(lh) : 1.0f);
#endif
    io.DeltaTime = std::clamp(delta_seconds, 1.0f / 240.0f, 0.1f);
}

} // namespace lcf::console_sandbox
