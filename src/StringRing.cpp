#include "internal/StringRing.h"

#include "internal/utf8.h"

#include <algorithm>
#include <memory>
#include <ranges>
#include <span>

namespace lcf::console::details {

namespace stdr = std::ranges;
namespace stdv = std::views;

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

void StringRing::copySnapshot(std::pmr::vector<char> & text_out, std::pmr::vector<std::string_view> & entries_out) const
{
    text_out.clear();
    entries_out.clear();
    if (m_count == 0u or m_slots.empty()) { return; }
    const auto slots = stdv::iota(std::size_t {0u}, m_count) |
        stdv::transform([this](std::size_t offset) noexcept -> const Slot & {
            return m_slots[(m_head + offset) % m_slots.size()];
        });
    const std::size_t total_text_bytes = stdr::fold_left(slots, std::size_t {0u}, [](std::size_t total, const Slot & slot) noexcept {
        return total + slot.m_length;
    });
    text_out.reserve(total_text_bytes);
    entries_out.reserve(m_count);
    for (const Slot & slot : slots) {
        if (slot.m_length == 0u) {
            entries_out.emplace_back();
            continue;
        }
        const auto text = std::span {m_storage}.subspan(slot.m_offset, slot.m_length);
        const auto inserted = text_out.insert_range(text_out.end(), text);
        entries_out.emplace_back(std::to_address(inserted), text.size());
    }
}

} // namespace lcf::console::details
