#pragma once

#include <window/Display.h>

#include <imgui.h>

namespace lcf::console_example {

void init_imgui_style_and_fonts(ImGuiIO & io, float dpi_scale);
void feed_window_event_to_imgui(ImGuiContext * ctx, const lcf::win::Event & ev, float dpi_scale);
void begin_imgui_window_frame(ImGuiContext * ctx, const lcf::win::WindowStateSnapshot & snap, float delta_seconds);

} // namespace lcf::console_example
