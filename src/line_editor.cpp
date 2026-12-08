#include "internal/LineEditor.h"

#include "internal/utf8.h"

#include <cstddef>
#include <memory>

namespace lcf::console::details {

namespace {
constexpr std::size_t k_string_storage_slack = alignof(std::max_align_t);
} // namespace

StorageRequirements LineEditor::storage_requirements(std::size_t max_input_bytes, std::size_t history_capacity) noexcept
{
    const StorageRequirements string_buf {max_input_bytes + k_string_storage_slack, alignof(std::max_align_t)};
    return string_buf + string_buf + StringRing::storage_requirements(history_capacity, max_input_bytes);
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
    if (utf8_text.empty() or m_input.size() >= m_max_input_bytes) { return; }
    const std::string_view clipped = truncate_utf8(utf8_text, m_max_input_bytes - m_input.size());
    if (clipped.empty()) { return; }
    m_input.insert(m_cursor, clipped.data(), clipped.size());
    m_cursor += clipped.size();
    m_history_cursor.reset();
}

void LineEditor::setText(std::string_view utf8_text) noexcept
{
    this->assignBuffer(utf8_text);
    m_history_cursor.reset();
}

void LineEditor::clear() noexcept
{
    m_input.clear();
    m_cursor = 0;
    m_history_cursor.reset();
}

void LineEditor::pushHistory(std::string_view line) noexcept
{
    if (line.empty() or m_history.getStorageBytes() == 0u) { return; }
    if (m_history.back() == line) { return; }
    const std::string_view clipped = truncate_utf8(line, m_history.getStorageBytes());
    if (clipped.empty()) { return; }
    m_history.push(clipped);
}

void LineEditor::feedKey(EditKey key) noexcept
{
    switch (key) {
        case EditKey::eBackspace: { this->eraseBeforeCursor(); } break;
        case EditKey::eDelete: { this->eraseAtCursor(); } break;
        case EditKey::eLeft: { m_cursor = prev_utf8_index(m_input, m_cursor); } break;
        case EditKey::eRight: { m_cursor = next_utf8_index(m_input, m_cursor); } break;
        case EditKey::eHome: { m_cursor = 0; } break;
        case EditKey::eEnd: { m_cursor = m_input.size(); } break;
        case EditKey::eUp: { this->stepHistoryOlder(); } break;
        case EditKey::eDown: { this->stepHistoryNewer(); } break;
        case EditKey::eEscape: { this->clear(); } break;
        case EditKey::eTab: { break; }
        case EditKey::eEnter: { this->commitCurrentInput(); } break;
    }
}

InputState LineEditor::copyState() const
{
    return InputState {
        .m_text = std::string {std::string_view {m_input}},
        .m_cursor_byte_offset = m_cursor,
        .m_history_index = m_history_cursor,
    };
}

void LineEditor::assignBuffer(std::string_view text) noexcept
{
    const std::string_view clipped = truncate_utf8(text, m_max_input_bytes);
    m_input.assign(clipped.data(), clipped.size());
    m_cursor = m_input.size();
}

void LineEditor::eraseBeforeCursor() noexcept
{
    if (m_cursor == 0u) { return; }
    const std::size_t prev = prev_utf8_index(m_input, m_cursor);
    m_input.erase(prev, m_cursor - prev);
    m_cursor = prev;
    m_history_cursor.reset();
}

void LineEditor::eraseAtCursor() noexcept
{
    if (m_cursor >= m_input.size()) { return; }
    const std::size_t next = next_utf8_index(m_input, m_cursor);
    m_input.erase(m_cursor, next - m_cursor);
    m_history_cursor.reset();
}

void LineEditor::stepHistoryOlder() noexcept
{
    if (m_history.isEmpty()) { return; }
    if (not m_history_cursor.has_value()) {
        m_draft.assign(m_input);
        m_history_cursor = m_history.size() - 1u;
    } else if (*m_history_cursor > 0u) {
        --(*m_history_cursor);
    }
    if (const auto entry = m_history.at(*m_history_cursor)) { this->assignBuffer(*entry); }
}

void LineEditor::stepHistoryNewer() noexcept
{
    if (not m_history_cursor.has_value()) { return; }
    if (*m_history_cursor + 1u < m_history.size()) {
        ++(*m_history_cursor);
        if (const auto entry = m_history.at(*m_history_cursor)) { this->assignBuffer(*entry); }
        return;
    }
    m_history_cursor.reset();
    this->assignBuffer(m_draft);
}

void LineEditor::commitCurrentInput() noexcept
{
    this->pushHistory(m_input);
    m_input.clear();
    m_cursor = 0;
    m_history_cursor.reset();
}

} // namespace lcf::console::details
