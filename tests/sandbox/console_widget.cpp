#include "console_widget.h"

#include <console/utils/color.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace con = lcf::console;
namespace stdr = std::ranges;

namespace lcf::console_sandbox {

namespace {

void draw_toolbar(
    con::Console & console, const con::ConsoleSnapshot & snapshot, bool is_detached,
    bool & auto_scroll, std::span<char> filter_buffer, ConsoleWidgetActions & actions);
void draw_output_region(
    const con::ReadBuffer & buffer, std::string_view filter,
    bool auto_scroll, std::uint64_t & last_total_lines);
void draw_input_bar(con::Console & console, std::span<char> input_buffer, bool & focus_input_next);

} // namespace

ConsoleWidgetActions ConsoleWidget::draw(con::Console & console, bool is_detached)
{
    ConsoleWidgetActions actions {};
    const con::ConsoleSnapshot snapshot = console.getSnapshot();

    draw_toolbar(console, snapshot, is_detached, m_auto_scroll, m_filter_buffer, actions);
    ImGui::Separator();

    // Lock-free read-only buffer; skips internal lock completely when revision is unchanged.
    (void)console.readLines(m_read_buffer);
    draw_output_region(m_read_buffer, std::string_view {m_filter_buffer.data()}, m_auto_scroll, m_last_total_lines);
    ImGui::Separator();

    draw_input_bar(console, m_input_buffer, m_focus_input_next);
    return actions;
}

namespace {

constexpr float k_filter_width_em = 10.0f;
constexpr float k_dim_alpha = 0.65f;
constexpr float k_opaque_alpha = 1.0f;
constexpr float k_rgb_channel_max = 255.0f;
constexpr ImVec2 k_output_item_spacing {4.0f, 2.0f};
constexpr ImVec4 k_prompt_color {0.38f, 0.84f, 0.84f, 1.0f};

constexpr char ascii_to_lower(char ch) noexcept
{
    return static_cast<char>(ch + static_cast<int>(ch >= 'A' and ch <= 'Z') * ('a' - 'A'));
}

constexpr con::Rgb stream_fallback_rgb(con::StreamKind stream_kind) noexcept
{
    constexpr std::array<con::Rgb, 4> k_fallbacks {{
        {224u, 228u, 234u},
        {240u, 110u, 110u},
        {130u, 195u, 255u},
        {224u, 228u, 234u},
    }};
    return k_fallbacks[std::to_underlying(stream_kind)];
}

ImVec4 resolve_run_color(const con::StyledRun & run, con::StreamKind stream_kind) noexcept
{
    const con::Rgb rgb = con::resolve_rgb(run.getStyle().getForeground(), stream_fallback_rgb(stream_kind));
    const float alpha = run.getStyle().isDim() ? k_dim_alpha : k_opaque_alpha;
    return ImVec4(
        static_cast<float>(rgb.getR()) / k_rgb_channel_max,
        static_cast<float>(rgb.getG()) / k_rgb_channel_max,
        static_cast<float>(rgb.getB()) / k_rgb_channel_max,
        alpha);
}

bool contains_case_insensitive(std::string_view haystack, std::string_view needle) noexcept
{
    return stdr::contains_subrange(haystack, needle, {}, ascii_to_lower, ascii_to_lower);
}

void draw_styled_run(const con::StyledRun & run, con::StreamKind stream_kind)
{
    ImGui::PushStyleColor(ImGuiCol_Text, resolve_run_color(run, stream_kind));
    const std::string_view text = run.getText();
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopStyleColor();
}

void draw_styled_line(const con::StyledLine & line)
{
    const std::span<const con::StyledRun> runs = line.getRuns();
    if (runs.empty()) { ImGui::TextUnformatted(""); return; }
    draw_styled_run(runs.front(), line.getStreamKind());
    for (const con::StyledRun & run : runs.subspan(1u)) {
        ImGui::SameLine(0.0f, 0.0f);
        draw_styled_run(run, line.getStreamKind());
    }
}

bool line_matches_filter(const con::StyledLine & line, std::string_view filter, std::string & scratch)
{
    scratch.clear();
    for (const con::StyledRun & run : line.getRuns()) { scratch.append(run.getText()); }
    return contains_case_insensitive(scratch, filter);
}

void draw_filtered_lines(const con::ReadBuffer & buffer, std::string_view filter)
{
    std::string line_text;
    for (const con::StyledLine & line : buffer) {
        if (line_matches_filter(line, filter, line_text)) { draw_styled_line(line); }
    }
}

void draw_clipped_lines(const con::ReadBuffer & buffer)
{
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(buffer.size()));
    while (clipper.Step()) {
        const auto start = static_cast<std::size_t>(clipper.DisplayStart);
        const auto count = static_cast<std::size_t>(clipper.DisplayEnd - clipper.DisplayStart);
        for (const con::StyledLine & line : buffer.getLines().subspan(start, count)) { draw_styled_line(line); }
    }
}

std::optional<con::EditKey> map_callback_key(const ImGuiInputTextCallbackData & data) noexcept
{
    switch (data.EventFlag) {
        case ImGuiInputTextFlags_CallbackHistory: {
            return (data.EventKey == ImGuiKey_UpArrow) ? con::EditKey::eUp : con::EditKey::eDown;
        }
        case ImGuiInputTextFlags_CallbackCompletion: { return con::EditKey::eTab; }
        default: { return std::nullopt; }
    }
}

int input_text_callback(ImGuiInputTextCallbackData * data)
{
    auto * console_p = static_cast<con::Console *>(data->UserData);
    if (not console_p) { return 0; }
    const std::optional<con::EditKey> key = map_callback_key(*data);
    if (not key.has_value()) { return 0; }

    console_p->setInputText(std::string_view {data->Buf, static_cast<std::size_t>(data->BufTextLen)});
    console_p->feedKey(*key);
    const con::InputState state = console_p->copyInputState();
    const std::string_view text = state.getText();
    data->DeleteChars(0, data->BufTextLen);
    data->InsertChars(0, text.data(), text.data() + text.size());
    return 0;
}

void draw_toolbar(
    con::Console & console, const con::ConsoleSnapshot & snapshot, bool is_detached,
    bool & auto_scroll, std::span<char> filter_buffer, ConsoleWidgetActions & actions)
{
    if (ImGui::Button("Clear")) { console.clear(con::ConsoleClearFlags::eOutput); }
    ImGui::SameLine();
    bool mirror_host = not con::has_flags(snapshot.getFlags(), con::ConsoleFlags::eNoHostOutput);
    if (ImGui::Checkbox("Mirror Terminal", &mirror_host)) {
        if (mirror_host) { console.removeFlags(con::ConsoleFlags::eNoHostOutput); }
        else { console.addFlags(con::ConsoleFlags::eNoHostOutput); }
    }
    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &auto_scroll);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * k_filter_width_em);
    ImGui::InputTextWithHint("##filter", "Filter...", filter_buffer.data(), filter_buffer.size());
    ImGui::SameLine();
    if (ImGui::Button(is_detached ? "Dock In Window" : "Pop Out Window")) { actions.m_request_toggle_detach = true; }
    if (is_detached) { return; }
    ImGui::SameLine();
    if (ImGui::Button("Hide (~)")) { actions.m_request_close_overlay = true; }
}

void draw_output_region(
    const con::ReadBuffer & buffer, std::string_view filter,
    bool auto_scroll, std::uint64_t & last_total_lines)
{
    const float footer_height = ImGui::GetStyle().ItemSpacing.y + ImGui::GetFrameHeightWithSpacing();
    if (not ImGui::BeginChild("##scroll_region", ImVec2(0.0f, -footer_height), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::EndChild();
        return;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, k_output_item_spacing);
    if (filter.empty()) { draw_clipped_lines(buffer); }
    else { draw_filtered_lines(buffer, filter); }

    const std::uint64_t total_lines = buffer.getTotalLineCount();
    if (auto_scroll and (total_lines != last_total_lines or ImGui::GetScrollY() >= ImGui::GetScrollMaxY())) {
        ImGui::SetScrollHereY(1.0f);
    }
    last_total_lines = total_lines;
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

void draw_input_bar(con::Console & console, std::span<char> input_buffer, bool & focus_input_next)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(k_prompt_color, ">");
    ImGui::SameLine();
    if (not ImGui::GetIO().WantTextInput and ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) and
        (ImGui::IsKeyPressed(ImGuiKey_Slash) or ImGui::IsKeyPressed(ImGuiKey_Enter))) {
        focus_input_next = true;
    }
    if (focus_input_next) {
        ImGui::SetKeyboardFocusHere();
        focus_input_next = false;
    }
    const float send_button_width =
        ImGui::CalcTextSize("Send").x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(-send_button_width);
    constexpr ImGuiInputTextFlags k_input_flags =
        ImGuiInputTextFlags_EnterReturnsTrue |
        ImGuiInputTextFlags_CallbackCompletion |
        ImGuiInputTextFlags_CallbackHistory;
    const bool submitted = ImGui::InputTextWithHint(
        "##cmd_input", "Type message or /help, /log, /colors, /progress, /clear, /quit...",
        input_buffer.data(), input_buffer.size(), k_input_flags, &input_text_callback, &console);
    ImGui::SameLine();
    const bool send_clicked = ImGui::Button("Send", ImVec2(-1.0f, 0.0f));
    if (submitted or send_clicked) {
        (void)console.submitLine(std::string_view {input_buffer.data()});
        input_buffer[0] = '\0';
        focus_input_next = true;
    }
}

} // namespace

} // namespace lcf::console_sandbox
