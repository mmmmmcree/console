#include "console_widget.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace con = lcf::console;

namespace lcf::console_sandbox {

namespace {

constexpr char ascii_to_lower(char c) noexcept
{
    const bool is_upper = static_cast<unsigned char>(c - 'A') < 26u;
    return static_cast<char>(static_cast<unsigned char>(c) | (static_cast<unsigned>(is_upper) << 5u));
}

ImVec4 resolve_run_color(const con::StyledRun & run, con::StreamKind stream) noexcept
{
    static_assert(std::to_underlying(con::StreamKind::eStdout) == 0u);
    static_assert(std::to_underlying(con::StreamKind::eStderr) == 1u);
    static_assert(std::to_underlying(con::StreamKind::eSystem) == 2u);
    static_assert(std::to_underlying(con::StreamKind::eInputEcho) == 3u);
    constexpr std::array<con::Rgb, 4> k_stream_fallbacks {{
        {224u, 228u, 234u}, // eStdout
        {240u, 110u, 110u}, // eStderr
        {130u, 195u, 255u}, // eSystem
        {224u, 228u, 234u}, // eInputEcho
    }};
    const auto idx = static_cast<std::size_t>(std::to_underlying(stream));
    const con::Rgb fallback = (idx < k_stream_fallbacks.size()) ? k_stream_fallbacks[idx] : k_stream_fallbacks[0];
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
    const auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [](char a, char b) noexcept { return ascii_to_lower(a) == ascii_to_lower(b); });
    return it != haystack.end();
}

void draw_styled_line(const con::StyledLine & line)
{
    const auto runs = line.getRuns();
    if (runs.empty()) {
        ImGui::TextUnformatted("");
        return;
    }
    for (std::size_t i = 0; i < runs.size(); ++i) {
        if (i > 0u) { ImGui::SameLine(0.0f, 0.0f); }
        ImGui::PushStyleColor(ImGuiCol_Text, resolve_run_color(runs[i], line.getStream()));
        const auto sv = runs[i].getText();
        ImGui::TextUnformatted(sv.data(), sv.data() + sv.size());
        ImGui::PopStyleColor();
    }
}

int input_text_callback(ImGuiInputTextCallbackData * data)
{
    auto * console_p = static_cast<con::Console *>(data->UserData);
    if (not console_p) { return 0; }

    con::EditKey key {};
    if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        key = (data->EventKey == ImGuiKey_UpArrow) ? con::EditKey::eUp : con::EditKey::eDown;
    } else if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
        key = con::EditKey::eTab;
    } else {
        return 0;
    }

    console_p->setInputText(std::string_view {data->Buf, static_cast<std::size_t>(data->BufTextLen)});
    (void)console_p->feedKey(key);
    const std::string text = console_p->copyInputText();
    data->DeleteChars(0, data->BufTextLen);
    data->InsertChars(0, text.c_str(), text.c_str() + text.size());
    return 0;
}

void draw_filtered_lines(const con::Console & console, std::size_t line_count, std::string_view filter)
{
    std::string full;
    console.visitLines(0, line_count, [&](const con::StyledLine & line) {
        full.clear();
        for (const auto & run : line.getRuns()) { full.append(run.getText()); }
        if (contains_case_insensitive(full, filter)) { draw_styled_line(line); }
    });
}

void draw_clipped_lines(const con::Console & console, std::size_t line_count)
{
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(line_count));
    while (clipper.Step()) {
        const auto start = static_cast<std::size_t>(clipper.DisplayStart);
        const auto count = static_cast<std::size_t>(clipper.DisplayEnd - clipper.DisplayStart);
        console.visitLines(start, count, &draw_styled_line);
    }
}

} // namespace

ConsoleWidgetActions ConsoleWidget::draw(con::Console & console, bool is_detached)
{
    ConsoleWidgetActions actions {};

    // Toolbar
    if (ImGui::Button("Clear")) { console.clear(); }
    ImGui::SameLine();
    bool mirror = console.isMirroringOriginalStreams();
    if (ImGui::Checkbox("Mirror Terminal", &mirror)) { console.setMirrorOriginalStreams(mirror); }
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
        if (filter.empty()) { draw_clipped_lines(console, line_count); }
        else { draw_filtered_lines(console, line_count, filter); }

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
        m_input_buf.data(), m_input_buf.size(), k_input_flags, &input_text_callback, &console);
    ImGui::SameLine();
    const bool send_clicked = ImGui::Button("Send", ImVec2(-1.0f, 0.0f));
    if (submitted or send_clicked) {
        const std::string_view line {m_input_buf.data()};
        (void)console.submitLine(line);
        m_input_buf[0] = '\0';
        m_focus_input_next = true;
    }

    return actions;
}

} // namespace lcf::console_sandbox
