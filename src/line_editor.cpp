#include "internal/LineEditor.h"

#include "internal/utf8.h"

#include <cstddef>

namespace lcf::console::details {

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
    if (state.m_cursor == 0u) { return; }
    const std::size_t prev = prev_utf8_index(state.m_input, state.m_cursor);
    state.m_input.erase(prev, state.m_cursor - prev);
    state.m_cursor = prev;
    state.m_history_cursor.reset();
}

void erase_at_cursor(LineEditorState & state) noexcept
{
    if (state.m_cursor >= state.m_input.size()) { return; }
    const std::size_t next = next_utf8_index(state.m_input, state.m_cursor);
    state.m_input.erase(state.m_cursor, next - state.m_cursor);
    state.m_history_cursor.reset();
}

void step_history_older(LineEditorState & state) noexcept
{
    if (state.m_history.isEmpty()) { return; }
    if (not state.m_history_cursor.has_value()) {
        state.m_draft.assign(state.m_input);
        state.m_history_cursor = state.m_history.size() - 1u;
    } else if (*state.m_history_cursor > 0u) {
        --(*state.m_history_cursor);
    }
    assign_buffer(state, state.m_history.at(*state.m_history_cursor));
}

void step_history_newer(LineEditorState & state) noexcept
{
    if (not state.m_history_cursor.has_value()) { return; }
    if (*state.m_history_cursor + 1u < state.m_history.size()) {
        ++(*state.m_history_cursor);
        assign_buffer(state, state.m_history.at(*state.m_history_cursor));
        return;
    }
    state.m_history_cursor.reset();
    assign_buffer(state, state.m_draft);
}

void apply_completion(LineEditorState & state, const LineEditor::completion_callback_t & completer) noexcept
{
    if (not completer) { return; }
    try {
        const std::string completed = completer(std::string_view {state.m_input});
        if (completed.empty()) { return; }
        assign_buffer(state, completed);
        state.m_history_cursor.reset();
    } catch (...) {}
}

std::optional<std::string> submit_current_input(LineEditorState & state) noexcept
{
    try {
        std::string submitted {state.m_input.data(), state.m_input.size()};
        push_history_entry(state.m_history, submitted);
        state.m_input.clear();
        state.m_cursor = 0;
        state.m_history_cursor.reset();
        return submitted;
    } catch (...) {
        return std::nullopt;
    }
}

} // namespace

StorageRequirements LineEditor::storage_requirements(std::size_t max_input_bytes, std::size_t history_capacity) noexcept
{
    const StorageRequirements string_buf {max_input_bytes + alignof(std::max_align_t), alignof(std::max_align_t)};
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
    if (utf8_text.empty() or m_state.m_input.size() >= m_state.m_max_input_bytes) { return; }
    const std::string_view clipped = truncate_utf8(utf8_text, m_state.m_max_input_bytes - m_state.m_input.size());
    if (clipped.empty()) { return; }
    m_state.m_input.insert(m_state.m_cursor, clipped.data(), clipped.size());
    m_state.m_cursor += clipped.size();
    m_state.m_history_cursor.reset();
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

std::optional<std::string> LineEditor::feedKey(EditKey key, const completion_callback_t & completer) noexcept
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
        case EditKey::eEnter: { return submit_current_input(m_state); }
    }
    return std::nullopt;
}

InputStateView LineEditor::getStateView() const noexcept
{
    return InputStateView {
        .m_text = std::string_view {m_state.m_input.data(), m_state.m_input.size()},
        .m_cursor_byte_offset = m_state.m_cursor,
        .m_history_index = m_state.m_history_cursor,
    };
}

std::string LineEditor::copyText() const
{
    return std::string {m_state.m_input.data(), m_state.m_input.size()};
}

} // namespace lcf::console::details
