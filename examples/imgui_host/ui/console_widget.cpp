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

namespace lcf::console_example {

namespace {

constexpr float k_filter_width_em = 10.0f;
constexpr float k_dim_alpha = 0.65f;
constexpr float k_opaque_alpha = 1.0f;
constexpr float k_rgb_channel_max = 255.0f;
constexpr std::size_t k_max_visible_candidates = 6u;
constexpr ImVec2 k_output_item_spacing {4.0f, 2.0f};
constexpr ImVec4 k_prompt_color {0.38f, 0.84f, 0.84f, 1.0f};
constexpr ImVec4 k_candidate_selected_color {0.42f, 0.86f, 0.96f, 1.0f};
constexpr ImVec4 k_candidate_label_color {0.82f, 0.86f, 0.92f, 1.0f};
constexpr ImVec4 k_hint_text_color {0.55f, 0.61f, 0.70f, 0.85f};
constexpr ImU32 k_ghost_text_col32 = IM_COL32(138, 152, 174, 175);

struct InputCallbackState
{
    con::Console & m_console;
    con::CompletionResult & m_completion;
    std::size_t & m_selected_candidate;
    std::optional<std::size_t> & m_pending_candidate_apply;
    bool & m_pending_accept_hint;
    bool & m_pending_clear_input;
    bool & m_completion_dismissed;
    bool & m_cursor_at_end;
};

void draw_toolbar(
    con::Console & console, const con::ConsoleSnapshot & snapshot, bool is_detached,
    bool & auto_scroll, std::span<char> filter_buffer, ConsoleWidgetActions & actions);
void draw_output_region(
    const con::ReadBuffer & buffer, std::string_view filter,
    bool auto_scroll, std::uint64_t & last_total_lines, float footer_height);
void draw_completion_bar(
    const con::CompletionResult & completion, std::size_t & selected_candidate,
    std::optional<std::size_t> & pending_candidate_apply, bool & focus_input_next);
void draw_input_bar(
    con::Console & console, std::string_view prompt, std::span<char> input_buffer,
    InputCallbackState & cb_state, bool & focus_input_next);

std::string_view active_ghost_hint(
    std::string_view input_text, const con::CompletionResult & completion,
    std::size_t selected_candidate, bool dismissed, bool cursor_at_end) noexcept;

} // namespace

ConsoleWidgetActions ConsoleWidget::draw(con::Console & console, bool is_detached)
{
    ConsoleWidgetActions actions {};
    const con::ConsoleSnapshot snapshot = console.getSnapshot();
    const con::InputState input_state = console.copyInputState();
    const std::string_view prompt = input_state.getPrompt().empty() ? std::string_view {"> "} : input_state.getPrompt();

    draw_toolbar(console, snapshot, is_detached, m_auto_scroll, m_filter_buffer, actions);
    ImGui::Separator();

    const bool show_candidates = not m_completion_dismissed and not m_completion.getCandidates().empty();
    const std::size_t visible_rows = std::min(m_completion.getCandidates().size(), k_max_visible_candidates);
    const float candidate_bar_height = show_candidates
        ? (static_cast<float>(visible_rows) * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f)
        : 0.0f;
    const float footer_height =
        candidate_bar_height + ImGui::GetStyle().ItemSpacing.y + ImGui::GetFrameHeightWithSpacing();

    // Lock-free read-only buffer; skips internal lock completely when revision is unchanged.
    (void)console.readLines(m_read_buffer);
    draw_output_region(m_read_buffer, std::string_view {m_filter_buffer.data()}, m_auto_scroll, m_last_total_lines, footer_height);
    ImGui::Separator();

    if (show_candidates) {
        draw_completion_bar(m_completion, m_selected_candidate, m_pending_candidate_apply, m_focus_input_next);
        ImGui::Separator();
    }

    InputCallbackState cb_state {
        .m_console = console,
        .m_completion = m_completion,
        .m_selected_candidate = m_selected_candidate,
        .m_pending_candidate_apply = m_pending_candidate_apply,
        .m_pending_accept_hint = m_pending_accept_hint,
        .m_pending_clear_input = m_pending_clear_input,
        .m_completion_dismissed = m_completion_dismissed,
        .m_cursor_at_end = m_cursor_at_end,
    };
    draw_input_bar(console, prompt, m_input_buffer, cb_state, m_focus_input_next);
    return actions;
}

namespace {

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

ImVec4 resolve_segment_color(const con::TextSegment & segment, con::StreamKind stream_kind) noexcept
{
    const con::Rgb rgb = con::resolve_rgb(segment.getStyle().getForeground(), stream_fallback_rgb(stream_kind));
    const float alpha = segment.getStyle().isDim() ? k_dim_alpha : k_opaque_alpha;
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

void draw_text_segment(const con::TextSegment & segment, con::StreamKind stream_kind)
{
    ImGui::PushStyleColor(ImGuiCol_Text, resolve_segment_color(segment, stream_kind));
    const std::string_view text = segment.getText();
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopStyleColor();
}

void draw_styled_line(const con::StyledLine & line)
{
    const std::span<const con::TextSegment> segments = line.getSegments();
    if (segments.empty()) { ImGui::TextUnformatted(""); return; }
    draw_text_segment(segments.front(), line.getStreamKind());
    for (const con::TextSegment & segment : segments.subspan(1u)) {
        ImGui::SameLine(0.0f, 0.0f);
        draw_text_segment(segment, line.getStreamKind());
    }
}

bool line_matches_filter(const con::StyledLine & line, std::string_view filter, std::string & scratch)
{
    scratch.clear();
    for (const con::TextSegment & segment : line.getSegments()) { scratch.append(segment.getText()); }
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

void refresh_completions(InputCallbackState & state)
{
    state.m_completion = state.m_console.queryCompletions();
    state.m_selected_candidate = 0u;
    state.m_completion_dismissed = false;
}

void sync_console_to_imgui(ImGuiInputTextCallbackData & data, const con::Console & console)
{
    const con::InputState state = console.copyInputState();
    const std::string_view text = state.getText();
    data.DeleteChars(0, data.BufTextLen);
    data.InsertChars(0, text.data(), text.data() + text.size());
    data.CursorPos = static_cast<int>(state.getCursorByteOffset());
}

void apply_candidate(ImGuiInputTextCallbackData & data, InputCallbackState & state, std::size_t index)
{
    const auto candidates = state.m_completion.getCandidates();
    if (index >= candidates.size()) { return; }
    const con::CompletionCandidate & cand = candidates[index];
    state.m_console.replaceInputRange(cand.getReplaceBegin(), cand.getReplaceEnd(), cand.getInsertText());
    sync_console_to_imgui(data, state.m_console);
    refresh_completions(state);
}

std::string_view active_ghost_hint(
    std::string_view input_text, const con::CompletionResult & completion,
    std::size_t selected_candidate, bool dismissed, bool cursor_at_end) noexcept
{
    if (dismissed or not cursor_at_end or input_text.empty()) { return {}; }
    const auto candidates = completion.getCandidates();
    if (selected_candidate < candidates.size()) {
        const con::CompletionCandidate & cand = candidates[selected_candidate];
        if (cand.getReplaceEnd() == input_text.size() and cand.getReplaceBegin() <= input_text.size()) {
            const std::string_view typed_token = input_text.substr(cand.getReplaceBegin());
            const std::string_view insert_text = cand.getInsertText();
            if (insert_text.size() > typed_token.size() and insert_text.starts_with(typed_token)) {
                return insert_text.substr(typed_token.size());
            }
        }
    }
    return completion.getInlineHint();
}

int input_text_callback(ImGuiInputTextCallbackData * data)
{
    auto * state_p = static_cast<InputCallbackState *>(data->UserData);
    if (not state_p) { return 0; }
    InputCallbackState & state = *state_p;

    if (data->EventFlag == ImGuiInputTextFlags_CallbackEdit) {
        state.m_console.setInputText(std::string_view {data->Buf, static_cast<std::size_t>(data->BufTextLen)});
        state.m_console.setInputCursor(static_cast<std::size_t>(data->CursorPos));
        state.m_cursor_at_end = (data->CursorPos == data->BufTextLen);
        refresh_completions(state);
        return 0;
    }

    if (data->EventFlag == ImGuiInputTextFlags_CallbackAlways) {
        state.m_cursor_at_end = (data->CursorPos == data->BufTextLen);
        state.m_console.setInputCursor(static_cast<std::size_t>(data->CursorPos));
        if (state.m_pending_clear_input) {
            state.m_pending_clear_input = false;
            state.m_console.applyAction(con::EditAction::eClear);
            sync_console_to_imgui(*data, state.m_console);
            state.m_completion = {};
            state.m_selected_candidate = 0u;
            return 0;
        }
        if (state.m_pending_candidate_apply.has_value()) {
            const std::size_t index = *std::exchange(state.m_pending_candidate_apply, std::nullopt);
            apply_candidate(*data, state, index);
            return 0;
        }
        if (state.m_pending_accept_hint) {
            state.m_pending_accept_hint = false;
            const std::string_view input_sv {data->Buf, static_cast<std::size_t>(data->BufTextLen)};
            const std::string_view hint = active_ghost_hint(
                input_sv, state.m_completion, state.m_selected_candidate,
                state.m_completion_dismissed, state.m_cursor_at_end);
            if (not hint.empty()) {
                state.m_console.feedText(hint);
                sync_console_to_imgui(*data, state.m_console);
                refresh_completions(state);
            }
            return 0;
        }
        return 0;
    }

    if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
        if (state.m_completion_dismissed) {
            refresh_completions(state);
            return 0;
        }
        if (not state.m_completion.getCandidates().empty()) {
            const std::size_t index = std::min(state.m_selected_candidate, state.m_completion.getCandidates().size() - 1u);
            apply_candidate(*data, state, index);
            return 0;
        }
        const std::string_view hint = state.m_completion.getInlineHint();
        if (not hint.empty() and data->CursorPos == data->BufTextLen) {
            state.m_console.feedText(hint);
            sync_console_to_imgui(*data, state.m_console);
            refresh_completions(state);
        }
        return 0;
    }

    if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        const auto candidates = state.m_completion.getCandidates();
        if (not state.m_completion_dismissed and candidates.size() > 1u) {
            if (data->EventKey == ImGuiKey_UpArrow) {
                state.m_selected_candidate = (state.m_selected_candidate + candidates.size() - 1u) % candidates.size();
            } else {
                state.m_selected_candidate = (state.m_selected_candidate + 1u) % candidates.size();
            }
            return 0;
        }
        const con::EditAction action =
            (data->EventKey == ImGuiKey_UpArrow) ? con::EditAction::eHistoryPrev : con::EditAction::eHistoryNext;
        state.m_console.applyAction(action);
        sync_console_to_imgui(*data, state.m_console);
        state.m_cursor_at_end = (data->CursorPos == data->BufTextLen);
        state.m_completion = {};
        state.m_selected_candidate = 0u;
        return 0;
    }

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
    bool auto_scroll, std::uint64_t & last_total_lines, float footer_height)
{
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

void draw_completion_bar(
    const con::CompletionResult & completion, std::size_t & selected_candidate,
    std::optional<std::size_t> & pending_candidate_apply, bool & focus_input_next)
{
    const auto candidates = completion.getCandidates();
    const std::size_t visible_count = std::min(candidates.size(), k_max_visible_candidates);
    selected_candidate = std::min(selected_candidate, candidates.size() - 1u);

    for (std::size_t i = 0u; i < visible_count; ++i) {
        const con::CompletionCandidate & cand = candidates[i];
        const bool is_selected = (i == selected_candidate);
        ImGui::PushID(static_cast<int>(i));
        ImGui::PushStyleColor(ImGuiCol_Text, is_selected ? k_candidate_selected_color : k_candidate_label_color);
        const std::string_view label = cand.getLabel();
        if (ImGui::Selectable(std::string {label}.c_str(), is_selected, ImGuiSelectableFlags_AllowOverlap)) {
            selected_candidate = i;
            pending_candidate_apply = i;
            focus_input_next = true;
        }
        ImGui::PopStyleColor();
        if (const std::string_view desc = cand.getDescription(); not desc.empty()) {
            ImGui::SameLine(140.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, k_hint_text_color);
            ImGui::TextUnformatted(desc.data(), desc.data() + desc.size());
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
}

void draw_input_bar(
    con::Console & console, std::string_view prompt, std::span<char> input_buffer,
    InputCallbackState & cb_state, bool & focus_input_next)
{
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, k_prompt_color);
    ImGui::TextUnformatted(prompt.data(), prompt.data() + prompt.size());
    ImGui::PopStyleColor();
    ImGui::SameLine();

    const bool window_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (not ImGui::GetIO().WantTextInput and window_focused and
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
        ImGuiInputTextFlags_CallbackHistory |
        ImGuiInputTextFlags_CallbackEdit |
        ImGuiInputTextFlags_CallbackAlways;
    const bool submitted = ImGui::InputTextWithHint(
        "##cmd_input", "Type message or /help, /log, /colors, /progress, /clear, /quit...",
        input_buffer.data(), input_buffer.size(), k_input_flags, &input_text_callback, &cb_state);

    const bool input_active = ImGui::IsItemActive();
    const std::string_view typed_text {input_buffer.data()};
    const std::string_view ghost_hint = active_ghost_hint(
        typed_text, cb_state.m_completion, cb_state.m_selected_candidate,
        cb_state.m_completion_dismissed, cb_state.m_cursor_at_end);

    // Draw dimmed inline ghost-text completion right after the typed prefix inside the input box.
    if (not ghost_hint.empty()) {
        const ImVec2 rect_min = ImGui::GetItemRectMin();
        const ImVec2 rect_max = ImGui::GetItemRectMax();
        const ImGuiStyle & style = ImGui::GetStyle();
        const float typed_width = ImGui::CalcTextSize(typed_text.data(), typed_text.data() + typed_text.size()).x;
        const ImVec2 ghost_pos {rect_min.x + style.FramePadding.x + typed_width, rect_min.y + style.FramePadding.y};
        if (ghost_pos.x < rect_max.x - style.FramePadding.x) {
            ImDrawList * draw_list = ImGui::GetWindowDrawList();
            draw_list->PushClipRect(rect_min, ImVec2(rect_max.x - style.FramePadding.x, rect_max.y), true);
            draw_list->AddText(ghost_pos, k_ghost_text_col32, ghost_hint.data(), ghost_hint.data() + ghost_hint.size());
            draw_list->PopClipRect();
        }
    }

    if (input_active and not ghost_hint.empty() and ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
        cb_state.m_pending_accept_hint = true;
    }
    if (window_focused and ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        if (not cb_state.m_completion_dismissed and not cb_state.m_completion.isEmpty()) {
            cb_state.m_completion_dismissed = true;
        } else if (not typed_text.empty()) {
            cb_state.m_pending_clear_input = true;
        }
    }
    if (window_focused and ImGui::GetIO().KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_C)) {
        console.triggerInterrupt();
    }

    ImGui::SameLine();
    const bool send_clicked = ImGui::Button("Send", ImVec2(-1.0f, 0.0f));
    if (submitted or send_clicked) {
        console.setInputText(typed_text);
        console.applyAction(con::EditAction::eSubmit);
        input_buffer[0] = '\0';
        cb_state.m_completion = {};
        cb_state.m_selected_candidate = 0u;
        cb_state.m_completion_dismissed = false;
        focus_input_next = true;
    }
}

} // namespace

} // namespace lcf::console_example
