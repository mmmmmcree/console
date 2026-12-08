#include "internal/LineEditor.h"

#include "internal/utf8.h"

#include <cstddef>

namespace lcf::console::details {

namespace {

constexpr std::size_t k_string_storage_slack = alignof(std::max_align_t);

void assign_buffer(LineEditorState & state, std::string_view text) noexcept;
void push_history_entry(StringRing & history, std::string_view line) noexcept;
void erase_before_cursor(LineEditorState & state) noexcept;
void erase_at_cursor(LineEditorState & state) noexcept;
void step_history_older(LineEditorState & state) noexcept;
void step_history_newer(LineEditorState & state) noexcept;
void apply_completion(LineEditorState & state, const LineEditor::completion_callback_t & completer) noexcept;
void commit_current_input(LineEditorState & state) noexcept;

} // namespace

StorageRequirements LineEditor::storage_requirements(std::size_t max_input_bytes, std::size_t history_capacity) noexcept
{
    const StorageRequirements string_buf {max_input_bytes + k_string_storage_slack, alignof(std::max_align_t)};
    return string_buf + string_buf + StringRing::storage_requirements(history_capacity, max_input_bytes);
}

LineEditor::LineEditor(std::pmr::memory_resource * resource_p, std::size_t max_input_bytes, std::size_t history_capacity) :
    m_state {
        .m_max_input_bytes = max_input_bytes,
        .m_input = std::pmr::string {resource_p},
        .m_draft = std::pmr::string {resource_p},
        .m_cursor = 0,
        .m_history = StringRing {resource_p, history_capacity, max_input_bytes},
    }
{
    m_state.m_input.reserve(max_input_bytes);
    m_state.m_draft.reserve(max_input_bytes);
}

void LineEditor::feedText(std::string_view utf8_text) noexcept
{
    auto & [max_bytes, input, draft, cursor, history, history_cursor] = m_state;
    if (utf8_text.empty() or input.size() >= max_bytes) { return; }
    const std::string_view clipped = truncate_utf8(utf8_text, max_bytes - input.size());
    if (clipped.empty()) { return; }
    input.insert(cursor, clipped.data(), clipped.size());
    cursor += clipped.size();
    history_cursor.reset();
}

void LineEditor::setText(std::string_view utf8_text) noexcept
{
    assign_buffer(m_state, utf8_text);
    m_state.m_history_cursor.reset();
}

void LineEditor::clear() noexcept
{
    m_state.m_input.clear();
    m_state.m_cursor = 0;
    m_state.m_history_cursor.reset();
}

void LineEditor::pushHistory(std::string_view line) noexcept
{
    push_history_entry(m_state.m_history, line);
}

void LineEditor::feedKey(EditKey key, const completion_callback_t & completer) noexcept
{
    switch (key) {
        case EditKey::eBackspace: { erase_before_cursor(m_state); } break;
        case EditKey::eDelete: { erase_at_cursor(m_state); } break;
        case EditKey::eLeft: { m_state.m_cursor = prev_utf8_index(m_state.m_input, m_state.m_cursor); } break;
        case EditKey::eRight: { m_state.m_cursor = next_utf8_index(m_state.m_input, m_state.m_cursor); } break;
        case EditKey::eHome: { m_state.m_cursor = 0; } break;
        case EditKey::eEnd: { m_state.m_cursor = m_state.m_input.size(); } break;
        case EditKey::eUp: { step_history_older(m_state); } break;
        case EditKey::eDown: { step_history_newer(m_state); } break;
        case EditKey::eEscape: { this->clear(); } break;
        case EditKey::eTab: { apply_completion(m_state, completer); } break;
        case EditKey::eEnter: { commit_current_input(m_state); } break;
    }
}

InputState LineEditor::copyState() const
{
    return InputState {
        .m_text = std::string {std::string_view {m_state.m_input}},
        .m_cursor_byte_offset = m_state.m_cursor,
        .m_history_index = m_state.m_history_cursor,
    };
}

namespace {

void assign_buffer(LineEditorState & state, std::string_view text) noexcept
{
    const std::string_view clipped = truncate_utf8(text, state.m_max_input_bytes);
    state.m_input.assign(clipped.data(), clipped.size());
    state.m_cursor = state.m_input.size();
}

void push_history_entry(StringRing & history, std::string_view line) noexcept
{
    if (line.empty() or history.storageBytes() == 0u) { return; }
    if (not history.isEmpty() and history.back() == line) { return; }
    const std::string_view clipped = truncate_utf8(line, history.storageBytes());
    if (clipped.empty()) { return; }
    history.push(clipped);
}

void erase_before_cursor(LineEditorState & state) noexcept
{
    auto & [max_bytes, input, draft, cursor, history, history_cursor] = state;
    if (cursor == 0u) { return; }
    const std::size_t prev = prev_utf8_index(input, cursor);
    input.erase(prev, cursor - prev);
    cursor = prev;
    history_cursor.reset();
}

void erase_at_cursor(LineEditorState & state) noexcept
{
    auto & [max_bytes, input, draft, cursor, history, history_cursor] = state;
    if (cursor >= input.size()) { return; }
    const std::size_t next = next_utf8_index(input, cursor);
    input.erase(cursor, next - cursor);
    history_cursor.reset();
}

void step_history_older(LineEditorState & state) noexcept
{
    auto & [max_bytes, input, draft, cursor, history, history_cursor] = state;
    if (history.isEmpty()) { return; }
    if (not history_cursor.has_value()) {
        draft.assign(input);
        history_cursor = history.size() - 1u;
    } else if (*history_cursor > 0u) {
        --(*history_cursor);
    }
    assign_buffer(state, history.at(*history_cursor));
}

void step_history_newer(LineEditorState & state) noexcept
{
    auto & [max_bytes, input, draft, cursor, history, history_cursor] = state;
    if (not history_cursor.has_value()) { return; }
    if (*history_cursor + 1u < history.size()) {
        ++(*history_cursor);
        assign_buffer(state, history.at(*history_cursor));
        return;
    }
    history_cursor.reset();
    assign_buffer(state, draft);
}

std::string invoke_completer(const LineEditor::completion_callback_t & completer, std::string_view input) noexcept
{
    try { return completer(input); }
    catch (...) { return {}; }
}

void apply_completion(LineEditorState & state, const LineEditor::completion_callback_t & completer) noexcept
{
    if (not completer) { return; }
    const std::string completed = invoke_completer(completer, state.m_input);
    if (completed.empty()) { return; }
    assign_buffer(state, completed);
    state.m_history_cursor.reset();
}

void commit_current_input(LineEditorState & state) noexcept
{
    push_history_entry(state.m_history, state.m_input);
    state.m_input.clear();
    state.m_cursor = 0;
    state.m_history_cursor.reset();
}

} // namespace

} // namespace lcf::console::details
