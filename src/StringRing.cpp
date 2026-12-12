#include "internal/StringRing.h"

#include "internal/utf8.h"

#include <cstring>

namespace lcf::console::details {

void StringRing::push(std::string_view item) noexcept
{
    if (m_slots.empty() or m_storage.empty()) { return; }
    const std::size_t storage_capacity = m_storage.size();
    const std::string_view clipped = truncate_utf8(item, storage_capacity);
    const std::size_t length = clipped.size();
    if (m_write_pos + length > storage_capacity) { m_write_pos = 0u; }
    const std::size_t write_begin = m_write_pos;
    const std::size_t write_end = write_begin + length;
    while (this->shouldEvictOldest(write_begin, write_end)) { this->popFront(); }
    if (length > 0u) { std::memcpy(m_storage.data() + write_begin, clipped.data(), length); }
    const std::size_t slot_index = (m_head + m_count) % m_slots.size();
    m_slots[slot_index] = Slot {.m_offset = write_begin, .m_length = length};
    ++m_count;
    m_write_pos = write_end % storage_capacity;
}

} // namespace lcf::console::details
