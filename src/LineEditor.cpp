#include "internal/LineEditor.h"

#include "internal/utf8.h"

#include <cstddef>
#include <memory>

namespace lcf::console::details {

namespace {
constexpr std::size_t k_string_storage_slack = alignof(std::max_align_t);
} // namespace

StorageRequirements LineEditor::getStorageRequirements(std::size_t max_input_bytes, std::size_t history_capacity) noexcept
{
    const StorageRequirements string_storage {max_input_bytes + k_string_storage_slack, alignof(std::max_align_t)};
    return container_overhead(2u) + StringRing::getStorageRequirements(history_capacity, max_input_bytes) + string_storage + string_storage;
}

LineEditor::LineEditor(std::pmr::memory_resource & resource, std::size_t max_input_bytes, std::size_t history_capacity) :
    m_max_input_bytes(max_input_bytes),
    m_input(std::addressof(resource)),
    m_draft(std::addressof(resource)),
    m_history(resource, history_capacity, max_input_bytes)
{
    m_input.reserve(max_input_bytes);
    m_draft.reserve(max_input_bytes);
}

void LineEditor::feedText(std::string_view utf8_text) noexcept
{
    const std::string_view clipped = truncate_utf8(utf8_text, m_max_input_bytes - m_input.size());
    if (clipped.empty()) { return; }
    m_input.insert(m_cursor, clipped);
    m_cursor += clipped.size();
    m_history_index.reset();
}

void LineEditor::setText(std::string_view utf8_text) noexcept
{
    const std::string_view clipped = truncate_utf8(utf8_text, m_max_input_bytes);
    if (m_input == clipped) { return; }
    m_input.assign(clipped);
    m_cursor = m_input.size();
    m_history_index.reset();
}

void LineEditor::setCursor(std::size_t cursor_byte_offset) noexcept
{
    m_cursor = clamp_utf8_index(m_input, cursor_byte_offset);
}

void LineEditor::replaceRange(std::size_t begin_byte, std::size_t end_byte, std::string_view replacement) noexcept
{
    const std::size_t begin = clamp_utf8_index(m_input, begin_byte);
    const std::size_t end = clamp_utf8_index(m_input, std::max(begin, end_byte));
    const std::size_t erased_length = end - begin;
    const std::size_t available = m_max_input_bytes - (m_input.size() - erased_length);
    const std::string_view clipped = truncate_utf8(replacement, available);
    m_input.replace(begin, erased_length, clipped);
    m_cursor = begin + clipped.size();
    if (erased_length > 0u or not clipped.empty()) { m_history_index.reset(); }
}

void LineEditor::clear() noexcept
{
    m_input.clear();
    m_cursor = 0;
    m_history_index.reset();
}

void LineEditor::pushHistory(std::string_view line) noexcept
{
    if (line.empty() or m_history.back() == line) { return; }
    const std::string_view clipped = truncate_utf8(line, m_history.getStorageCapacityBytes());
    if (clipped.empty()) { return; }
    m_history.push(clipped);
    ++m_history_revision;
}

void LineEditor::applyAction(EditAction action) noexcept
{
    using enum EditAction;
    switch (action) {
        case eCursorLeft: { m_cursor = prev_utf8_index(m_input, m_cursor); } break;
        case eCursorRight: { m_cursor = next_utf8_index(m_input, m_cursor); } break;
        case eWordLeft: { m_cursor = prev_word_index(m_input, m_cursor); } break;
        case eWordRight: { m_cursor = next_word_index(m_input, m_cursor); } break;
        case eLineStart: { m_cursor = 0u; } break;
        case eLineEnd: { m_cursor = m_input.size(); } break;
        case eDeleteBackChar: { this->eraseRange(prev_utf8_index(m_input, m_cursor), m_cursor); } break;
        case eDeleteForwardChar: { this->eraseRange(m_cursor, next_utf8_index(m_input, m_cursor)); } break;
        case eDeleteBackWord: { this->eraseRange(prev_word_index(m_input, m_cursor), m_cursor); } break;
        case eDeleteToLineStart: { this->eraseRange(0u, m_cursor); } break;
        case eDeleteToLineEnd: { this->eraseRange(m_cursor, m_input.size()); } break;
        case eHistoryPrev: { this->selectPreviousHistoryEntry(); } break;
        case eHistoryNext: { this->selectNextHistoryEntry(); } break;
        case eInsertNewline: { this->feedText("\n"); } break;
        case eClear: { this->clear(); } break;
        case eSubmit: {
            this->pushHistory(m_input);
            this->clear();
        } break;
    }
}

InputState LineEditor::copyState(std::string_view prompt) const
{
    return InputState {
        .m_prompt = std::string {prompt},
        .m_text = std::string {std::string_view {m_input}},
        .m_cursor_byte_offset = m_cursor,
        .m_history_index = m_history_index,
    };
}

void LineEditor::assignInputText(std::string_view text) noexcept
{
    m_input.assign(truncate_utf8(text, m_max_input_bytes));
    m_cursor = m_input.size();
}

void LineEditor::eraseRange(std::size_t first, std::size_t last) noexcept
{
    if (first == last) { return; }
    m_input.erase(first, last - first);
    m_cursor = first;
    m_history_index.reset();
}

void LineEditor::selectPreviousHistoryEntry() noexcept
{
    if (m_history.empty()) { return; }
    if (not m_history_index.has_value()) {
        m_draft.assign(m_input);
        m_history_index = m_history.size() - 1u;
    } else if (*m_history_index > 0u) {
        --(*m_history_index);
    }
    if (const auto entry = m_history.at(*m_history_index)) { this->assignInputText(*entry); }
}

void LineEditor::selectNextHistoryEntry() noexcept
{
    if (not m_history_index.has_value()) { return; }
    if (*m_history_index + 1u < m_history.size()) {
        ++(*m_history_index);
        if (const auto entry = m_history.at(*m_history_index)) { this->assignInputText(*entry); }
        return;
    }
    m_history_index.reset();
    this->assignInputText(m_draft);
}

} // namespace lcf::console::details
