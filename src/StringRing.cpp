#include "internal/StringRing.h"

#include "internal/utf8.h"

#include <algorithm>
#include <span>

namespace lcf::console::details {

namespace stdr = std::ranges;

void StringRing::push(std::string_view item) noexcept
{
    if (m_slots.empty() or m_storage.empty()) { return; }
    const std::size_t storage_capacity = m_storage.size();
    const std::string_view clipped = truncate_utf8(item, storage_capacity);
    const std::size_t length = clipped.size();
    if (m_count == m_slots.size()) { this->popFront(); }
    // Charge the unused tail to the entry that wraps, as in StyledLineBuffer.
    const std::size_t tail = storage_capacity - m_write_pos;
    const std::size_t gap = static_cast<std::size_t>(length > tail) * tail;
    while (m_count and gap + length > storage_capacity - m_used) { this->popFront(); }
    if (not m_count or gap) { m_write_pos = 0u; }
    const std::size_t reserved = length + static_cast<std::size_t>(m_count > 0u) * gap;
    stdr::copy(clipped, std::span {m_storage}.subspan(m_write_pos, length).begin());
    const std::size_t slot_index = (m_head + m_count) % m_slots.size();
    m_slots[slot_index] = Slot {.m_offset = m_write_pos, .m_length = length, .m_reserved = reserved};
    m_used += reserved;
    ++m_count;
    m_write_pos = (m_write_pos + length) % storage_capacity;
}

} // namespace lcf::console::details
