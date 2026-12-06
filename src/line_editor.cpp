#include "internal/LineEditor.h"

#include <algorithm>
#include <cstring>

namespace lcf::console::details {

namespace {

constexpr std::size_t align_up(std::size_t value, std::size_t alignment) noexcept
{
    return (value + alignment - 1u) & ~(alignment - 1u);
}

constexpr std::size_t history_storage_bytes(std::size_t max_input_bytes, std::size_t history_capacity) noexcept
{
    if (history_capacity == 0u) { return 0u; }
    const std::size_t per_entry = std::clamp<std::size_t>(max_input_bytes / 4u, 64u, 256u);
    return std::max<std::size_t>(max_input_bytes, history_capacity * per_entry);
}

constexpr bool is_utf8_continuation(char c) noexcept
{
    return (static_cast<unsigned char>(c) & 0xC0u) == 0x80u;
}

} // namespace

StorageRequirements LineEditor::storage_requirements(std::size_t max_input_bytes, std::size_t history_capacity) noexcept
{
    std::size_t total = 0;
    total += align_up(max_input_bytes + 1u, alignof(std::max_align_t)) * 2u; // input + draft
    if (history_capacity > 0u) {
        total += align_up(history_storage_bytes(max_input_bytes, history_capacity), alignof(std::max_align_t));
        total += align_up(history_capacity * sizeof(HistoryEntry), alignof(std::max_align_t));
    }
    return {.m_size_bytes = total, .m_alignment = alignof(std::max_align_t)};
}

LineEditor::LineEditor(std::pmr::memory_resource * resource_p, std::size_t max_input_bytes, std::size_t history_capacity) :
    m_max_input_bytes(max_input_bytes),
    m_input(resource_p),
    m_draft(resource_p),
    m_history_storage(history_storage_bytes(max_input_bytes, history_capacity), '\0', resource_p),
    m_history_entries(history_capacity, HistoryEntry {}, resource_p)
{
    m_input.reserve(max_input_bytes);
    m_draft.reserve(max_input_bytes);
}

std::size_t LineEditor::prevUtf8Index(std::size_t pos) const noexcept
{
    if (pos == 0u) { return 0u; }
    --pos;
    while (pos > 0u and is_utf8_continuation(m_input[pos])) { --pos; }
    return pos;
}

std::size_t LineEditor::nextUtf8Index(std::size_t pos) const noexcept
{
    if (pos >= m_input.size()) { return m_input.size(); }
    ++pos;
    while (pos < m_input.size() and is_utf8_continuation(m_input[pos])) { ++pos; }
    return pos;
}

void LineEditor::setBuffer(std::string_view text) noexcept
{
    std::size_t len = std::min(text.size(), m_max_input_bytes);
    while (len > 0u and len < text.size() and is_utf8_continuation(text[len])) { --len; }
    m_input.assign(text.data(), len);
    m_cursor = m_input.size();
}

void LineEditor::feedText(std::string_view utf8_text) noexcept
{
    if (utf8_text.empty() or m_input.size() >= m_max_input_bytes) { return; }
    const std::size_t avail = m_max_input_bytes - m_input.size();
    std::size_t len = std::min(utf8_text.size(), avail);
    while (len > 0u and len < utf8_text.size() and is_utf8_continuation(utf8_text[len])) { --len; }
    if (len == 0u) { return; }
    m_input.insert(m_cursor, utf8_text.data(), len);
    m_cursor += len;
    m_history_cursor.reset();
}

void LineEditor::setText(std::string_view utf8_text) noexcept
{
    this->setBuffer(utf8_text);
    m_history_cursor.reset();
}

void LineEditor::clear() noexcept
{
    m_input.clear();
    m_cursor = 0;
    m_history_cursor.reset();
}

std::string_view LineEditor::historyAt(std::size_t index) const noexcept
{
    if (index >= m_history_count or m_history_entries.empty()) { return {}; }
    const HistoryEntry & e = m_history_entries[(m_history_head + index) % m_history_entries.size()];
    return {m_history_storage.data() + e.m_offset, e.m_length};
}

void LineEditor::pushHistory(std::string_view line) noexcept
{
    if (line.empty() or m_history_entries.empty() or m_history_storage.empty()) { return; }
    if (m_history_count > 0u and this->historyAt(m_history_count - 1u) == line) { return; }

    std::size_t len = std::min(line.size(), m_history_storage.size());
    while (len > 0u and len < line.size() and is_utf8_continuation(line[len])) { --len; }
    if (len == 0u) { return; }

    const std::size_t storage_cap = m_history_storage.size();
    if (m_history_write_pos + len > storage_cap) { m_history_write_pos = 0; }
    const std::size_t write_begin = m_history_write_pos;
    const std::size_t write_end = write_begin + len;

    // Evict any oldest entries whose byte range overlaps [write_begin, write_end), or when slot ring is full.
    while (m_history_count > 0u) {
        const HistoryEntry & oldest = m_history_entries[m_history_head];
        const bool overlaps = (oldest.m_offset < write_end) and (oldest.m_offset + oldest.m_length > write_begin);
        if (m_history_count < m_history_entries.size() and not overlaps) { break; }
        m_history_head = (m_history_head + 1u) % m_history_entries.size();
        --m_history_count;
    }

    std::memcpy(m_history_storage.data() + write_begin, line.data(), len);
    const std::size_t slot_idx = (m_history_head + m_history_count) % m_history_entries.size();
    m_history_entries[slot_idx] = HistoryEntry {.m_offset = write_begin, .m_length = len};
    ++m_history_count;
    m_history_write_pos = (write_end == storage_cap) ? 0u : write_end;
}

std::optional<std::string> LineEditor::feedKey(EditKey key, const completion_callback_t & completer) noexcept
{
    switch (key) {
        case EditKey::eBackspace: {
            if (m_cursor > 0u) {
                const std::size_t prev = this->prevUtf8Index(m_cursor);
                m_input.erase(prev, m_cursor - prev);
                m_cursor = prev;
                m_history_cursor.reset();
            }
        } break;
        case EditKey::eDelete: {
            if (m_cursor < m_input.size()) {
                const std::size_t next = this->nextUtf8Index(m_cursor);
                m_input.erase(m_cursor, next - m_cursor);
                m_history_cursor.reset();
            }
        } break;
        case EditKey::eLeft: { m_cursor = this->prevUtf8Index(m_cursor); } break;
        case EditKey::eRight: { m_cursor = this->nextUtf8Index(m_cursor); } break;
        case EditKey::eHome: { m_cursor = 0; } break;
        case EditKey::eEnd: { m_cursor = m_input.size(); } break;
        case EditKey::eUp: {
            if (m_history_count == 0u) { break; }
            if (not m_history_cursor.has_value()) {
                m_draft.assign(m_input);
                m_history_cursor = m_history_count - 1u;
            } else if (*m_history_cursor > 0u) {
                --(*m_history_cursor);
            }
            this->setBuffer(this->historyAt(*m_history_cursor));
        } break;
        case EditKey::eDown: {
            if (not m_history_cursor.has_value()) { break; }
            if (*m_history_cursor + 1u < m_history_count) {
                ++(*m_history_cursor);
                this->setBuffer(this->historyAt(*m_history_cursor));
            } else {
                m_history_cursor.reset();
                this->setBuffer(m_draft);
            }
        } break;
        case EditKey::eEscape: { this->clear(); } break;
        case EditKey::eTab: {
            if (completer) {
                try {
                    const std::string completed = completer(std::string_view {m_input});
                    if (not completed.empty()) {
                        this->setBuffer(completed);
                        m_history_cursor.reset();
                    }
                } catch (...) {}
            }
        } break;
        case EditKey::eEnter: {
            try {
                std::string submitted {m_input.data(), m_input.size()};
                this->pushHistory(submitted);
                this->clear();
                return submitted;
            } catch (...) {
                return std::nullopt;
            }
        }
    }
    return std::nullopt;
}

InputStateView LineEditor::getStateView() const noexcept
{
    return InputStateView {
        .m_text = std::string_view {m_input.data(), m_input.size()},
        .m_cursor_byte_offset = m_cursor,
        .m_history_index = m_history_cursor,
    };
}

std::string LineEditor::copyText() const
{
    return std::string {m_input.data(), m_input.size()};
}

} // namespace lcf::console::details
