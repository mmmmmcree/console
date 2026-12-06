#include "console_widget.h"

#include <imgui.h>

#include <algorithm>
#include <cstring>
#include <string_view>

namespace con = lcf::console;

namespace lcf::console_sandbox {

namespace {

ImVec4 resolve_run_color(const con::StyledRun & run, con::StreamKind stream) noexcept
{
    const con::Rgb fallback = (stream == con::StreamKind::eStderr)
        ? con::Rgb {240u, 110u, 110u}
        : ((stream == con::StreamKind::eSystem) ? con::Rgb {130u, 195u, 255u} : con::Rgb {224u, 228u, 234u});
    const con::Rgb rgb = run.getStyle().getForeground().resolveRgb(fallback);
    const float alpha = run.getStyle().isDim() ? 0.65f : 1.0f;
    return ImVec4(
        static_cast<float>(rgb.getR()) / 255.0f,
        static_cast<float>(rgb.getG()) / 255.0f,
        static_cast<float>(rgb.getB()) / 255.0f,
        alpha);
}

bool contains_case_insensitive(std::string_view haystack, std::string_view needle) noexcept
{
    if (needle.empty()) { return true; }
    const auto to_lower = [](char c) noexcept {
        return (c >= 'A' and c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    const auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [&](char a, char b) noexcept { return to_lower(a) == to_lower(b); });
    return it != haystack.end();
}

} // namespace

int ConsoleWidget::input_text_callback(ImGuiInputTextCallbackData * data)
{
    auto * self = static_cast<ConsoleWidget *>(data->UserData);
    if (not self or not self->m_active_console_p) { return 0; }
    auto & console = *self->m_active_console_p;

    if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        console.setInputText(std::string_view {data->Buf, static_cast<std::size_t>(data->BufTextLen)});
        (void)console.feedKey(data->EventKey == ImGuiKey_UpArrow ? con::EditKey::eUp : con::EditKey::eDown);
        const std::string text = console.copyInputText();
        data->DeleteChars(0, data->BufTextLen);
        data->InsertChars(0, text.c_str(), text.c_str() + text.size());
    } else if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
        console.setInputText(std::string_view {data->Buf, static_cast<std::size_t>(data->BufTextLen)});
        (void)console.feedKey(con::EditKey::eTab);
        const std::string text = console.copyInputText();
        data->DeleteChars(0, data->BufTextLen);
        data->InsertChars(0, text.c_str(), text.c_str() + text.size());
    }
    return 0;
}

ConsoleWidgetActions ConsoleWidget::draw(con::Console & console, bool is_detached)
{
    ConsoleWidgetActions actions {};
    m_active_console_p = &console;

    // Toolbar
    if (ImGui::Button("Clear")) { console.clear(); }
    ImGui::SameLine();
    bool mirror = console.mirrorsToOriginalStreams();
    if (ImGui::Checkbox("Mirror Terminal", &mirror)) { console.setMirrorToOriginalStreams(mirror); }
    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &m_auto_scroll);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    ImGui::InputTextWithHint("##filter", "Filter...", m_filter_buf.data(), m_filter_buf.size());
    ImGui::SameLine();
    if (ImGui::Button(is_detached ? "Dock In Window" : "Pop Out Window")) {
        actions.m_request_toggle_detach = true;
    }
    if (not is_detached) {
        ImGui::SameLine();
        if (ImGui::Button("Hide (~)")) { actions.m_request_close_overlay = true; }
    }
    ImGui::Separator();

    // Scrollable log output
    const float footer_height = ImGui::GetStyle().ItemSpacing.y + ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginChild("##scroll_region", ImVec2(0.0f, -footer_height), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 2.0f));
        const std::string_view filter {m_filter_buf.data()};
        const std::size_t line_count = console.getLineCount();

        if (filter.empty()) {
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(line_count));
            while (clipper.Step()) {
                const auto start = static_cast<std::size_t>(clipper.DisplayStart);
                const auto count = static_cast<std::size_t>(clipper.DisplayEnd - clipper.DisplayStart);
                console.visitLines(start, count, [](const con::StyledLine & line) {
                    const auto runs = line.getRuns();
                    if (runs.empty()) { ImGui::TextUnformatted(""); return; }
                    bool first = true;
                    for (const auto & run : runs) {
                        if (not first) { ImGui::SameLine(0.0f, 0.0f); }
                        first = false;
                        const ImVec4 col = resolve_run_color(run, line.getStream());
                        ImGui::PushStyleColor(ImGuiCol_Text, col);
                        const auto sv = run.getText();
                        ImGui::TextUnformatted(sv.data(), sv.data() + sv.size());
                        ImGui::PopStyleColor();
                    }
                });
            }
        } else {
            console.visitLines(0, line_count, [&](const con::StyledLine & line) {
                std::string full;
                for (const auto & run : line.getRuns()) { full.append(run.getText()); }
                if (not contains_case_insensitive(full, filter)) { return; }
                bool first = true;
                for (const auto & run : line.getRuns()) {
                    if (not first) { ImGui::SameLine(0.0f, 0.0f); }
                    first = false;
                    const ImVec4 col = resolve_run_color(run, line.getStream());
                    ImGui::PushStyleColor(ImGuiCol_Text, col);
                    const auto sv = run.getText();
                    ImGui::TextUnformatted(sv.data(), sv.data() + sv.size());
                    ImGui::PopStyleColor();
                }
            });
        }

        const std::uint64_t total_lines = console.getTotalLineCount();
        if (m_auto_scroll and (total_lines != m_last_total_lines or ImGui::GetScrollY() >= ImGui::GetScrollMaxY())) {
            ImGui::SetScrollHereY(1.0f);
        }
        m_last_total_lines = total_lines;
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    ImGui::Separator();

    // Command input bar (feeds directly into std::cin via Console::submitLine)
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImVec4(0.38f, 0.84f, 0.84f, 1.0f), ">");
    ImGui::SameLine();
    if (not ImGui::GetIO().WantTextInput and ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)
        and (ImGui::IsKeyPressed(ImGuiKey_Slash) or ImGui::IsKeyPressed(ImGuiKey_Enter))) {
        m_focus_input_next = true;
    }
    if (m_focus_input_next) {
        ImGui::SetKeyboardFocusHere();
        m_focus_input_next = false;
    }
    const float send_w = ImGui::CalcTextSize("Send").x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(-send_w);
    constexpr ImGuiInputTextFlags k_input_flags =
        ImGuiInputTextFlags_EnterReturnsTrue |
        ImGuiInputTextFlags_CallbackCompletion |
        ImGuiInputTextFlags_CallbackHistory;
    const bool submitted = ImGui::InputTextWithHint(
        "##cmd_input", "Type message or /help, /log, /colors, /progress, /clear, /quit...",
        m_input_buf.data(), m_input_buf.size(), k_input_flags, &ConsoleWidget::input_text_callback, this);
    ImGui::SameLine();
    const bool send_clicked = ImGui::Button("Send", ImVec2(-1.0f, 0.0f));
    if (submitted or send_clicked) {
        const std::string_view line {m_input_buf.data()};
        (void)console.submitLine(line);
        m_input_buf[0] = '\0';
        m_focus_input_next = true;
    }

    m_active_console_p = nullptr;
    return actions;
}

} // namespace lcf::console_sandbox
