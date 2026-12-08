#include "internal/StringRing.h"

#include "internal/utf8.h"

#include <algorithm>
#include <cstring>

namespace lcf::console::details {

namespace {

constexpr std::size_t compute_storage_bytes(std::size_t capacity, std::size_t max_entry_bytes) noexcept
{
    if (capacity == 0u) { return 0u; }
    const std::size_t per_entry = std::clamp<std::size_t>(max_entry_bytes / 4u, 64u, 256u);
    return std::max<std::size_t>(max_entry_bytes, capacity * per_entry);
}

constexpr bool is_slot_overlapping(const StringRingSlot & slot, std::size_t begin, std::size_t end) noexcept
{
    return (begin < end) and (slot.m_offset < end) and (slot.m_offset + slot.m_length > begin);
}

void evict_for_write(StringRingState & state, std::size_t write_begin, std::size_t write_end) noexcept
{
    const std::size_t slot_cap = state.m_slots.size();
    while (state.m_count > 0u) {
        const StringRingSlot & oldest = state.m_slots[state.m_head];
        if (state.m_count < slot_cap and not is_slot_overlapping(oldest, write_begin, write_end)) { break; }
        state.m_head = (state.m_head + 1u) % slot_cap;
        --state.m_count;
    }
}

} // namespace

StorageRequirements StringRing::storage_requirements(std::size_t capacity, std::size_t max_entry_bytes) noexcept
{
    if (capacity == 0u) { return {}; }
    return StorageRequirements::for_type<char>(compute_storage_bytes(capacity, max_entry_bytes))
        + StorageRequirements::for_type<StringRingSlot>(capacity);
}

StringRing::StringRing(std::pmr::memory_resource * resource_p, std::size_t capacity, std::size_t max_entry_bytes) :
    m_state {
        .m_storage = std::pmr::vector<char>(compute_storage_bytes(capacity, max_entry_bytes), '\0', resource_p),
        .m_slots = std::pmr::vector<StringRingSlot>(capacity, StringRingSlot {}, resource_p),
    }
{}

void StringRing::push(std::string_view item) noexcept
{
    if (m_state.m_slots.empty() or m_state.m_storage.empty()) { return; }

    const std::size_t storage_cap = m_state.m_storage.size();
    const std::string_view clipped = truncate_utf8(item, storage_cap);
    const std::size_t len = clipped.size();
    if (m_state.m_write_pos + len > storage_cap) { m_state.m_write_pos = 0u; }

    const std::size_t write_begin = m_state.m_write_pos;
    const std::size_t write_end = write_begin + len;
    evict_for_write(m_state, write_begin, write_end);

    if (len > 0u) { std::memcpy(m_state.m_storage.data() + write_begin, clipped.data(), len); }
    const std::size_t slot_idx = (m_state.m_head + m_state.m_count) % m_state.m_slots.size();
    m_state.m_slots[slot_idx] = StringRingSlot {.m_offset = write_begin, .m_length = len};
    ++m_state.m_count;
    m_state.m_write_pos = write_end % storage_cap;
}

bool StringRing::tryPop(std::string & out) noexcept
{
    if (m_state.m_count == 0u) { return false; }
    const StringRingSlot & slot = m_state.m_slots[m_state.m_head];
    try {
        out.assign(m_state.m_storage.data() + slot.m_offset, slot.m_length);
    } catch (...) {
        return false;
    }
    m_state.m_head = (m_state.m_head + 1u) % m_state.m_slots.size();
    --m_state.m_count;
    return true;
}

std::string_view StringRing::at(std::size_t index) const noexcept
{
    if (index >= m_state.m_count or m_state.m_slots.empty()) { return {}; }
    const StringRingSlot & slot = m_state.m_slots[(m_state.m_head + index) % m_state.m_slots.size()];
    return {m_state.m_storage.data() + slot.m_offset, slot.m_length};
}

std::string_view StringRing::back() const noexcept
{
    if (m_state.m_count == 0u) { return {}; }
    return this->at(m_state.m_count - 1u);
}

} // namespace lcf::console::details
