#pragma once

#include <console/declarations/structs.h>

#include "internal/utf8.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <memory_resource>
#include <optional>
#include <string_view>
#include <vector>

namespace lcf::console::details {

struct StringRingSlot
{
    std::size_t m_offset = 0;
    std::size_t m_length = 0;
};

struct StringRingState
{
    std::pmr::vector<char> m_storage;
    std::pmr::vector<StringRingSlot> m_slots;
    std::size_t m_head = 0;
    std::size_t m_count = 0;
    std::size_t m_write_pos = 0;
};

namespace string_ring_details {

constexpr std::size_t k_entry_avg_divisor = 4u;
constexpr std::size_t k_min_entry_avg_bytes = 64u;
constexpr std::size_t k_max_entry_avg_bytes = 256u;

constexpr std::size_t compute_storage_bytes(std::size_t capacity, std::size_t max_entry_bytes) noexcept
{
    if (capacity == 0u) { return 0u; }
    const std::size_t per_entry = std::clamp<std::size_t>(
        max_entry_bytes / k_entry_avg_divisor, k_min_entry_avg_bytes, k_max_entry_avg_bytes);
    return std::max<std::size_t>(max_entry_bytes, capacity * per_entry);
}

constexpr bool is_slot_overlapping(const StringRingSlot & slot, std::size_t begin, std::size_t end) noexcept
{
    return (begin < end) and (slot.m_offset < end) and (slot.m_offset + slot.m_length > begin);
}

inline bool should_evict_oldest(const StringRingState & state, std::size_t write_begin, std::size_t write_end) noexcept
{
    if (state.m_count == 0u) { return false; }
    if (state.m_count >= state.m_slots.size()) { return true; }
    return is_slot_overlapping(state.m_slots[state.m_head], write_begin, write_end);
}

inline void evict_for_write(StringRingState & state, std::size_t write_begin, std::size_t write_end) noexcept
{
    auto & [storage, slots, head, count, write_pos] = state;
    while (should_evict_oldest(state, write_begin, write_end)) {
        head = (head + 1u) % slots.size();
        --count;
    }
}

} // namespace string_ring_details

class StringRing
{
public:
    static StorageRequirements storage_requirements(std::size_t capacity, std::size_t max_entry_bytes) noexcept
    {
        if (capacity == 0u) { return {}; }
        return StorageRequirements::for_type<char>(string_ring_details::compute_storage_bytes(capacity, max_entry_bytes)) +
            StorageRequirements::for_type<StringRingSlot>(capacity);
    }
public:
    StringRing(std::pmr::memory_resource & resource, std::size_t capacity, std::size_t max_entry_bytes) :
        m_state {
            .m_storage = std::pmr::vector<char>(string_ring_details::compute_storage_bytes(capacity, max_entry_bytes), '\0', std::addressof(resource)),
            .m_slots = std::pmr::vector<StringRingSlot>(capacity, StringRingSlot {}, std::addressof(resource)),
        }
    {}
public:
    void push(std::string_view item) noexcept
    {
        auto & [storage, slots, head, count, write_pos] = m_state;
        if (slots.empty() or storage.empty()) { return; }
        const std::size_t storage_capacity = storage.size();
        const std::string_view clipped = truncate_utf8(item, storage_capacity);
        const std::size_t length = clipped.size();
        if (write_pos + length > storage_capacity) { write_pos = 0u; }
        const std::size_t write_begin = write_pos;
        const std::size_t write_end = write_begin + length;
        string_ring_details::evict_for_write(m_state, write_begin, write_end);
        if (length > 0u) { std::memcpy(storage.data() + write_begin, clipped.data(), length); }
        const std::size_t slot_index = (head + count) % slots.size();
        slots[slot_index] = StringRingSlot {.m_offset = write_begin, .m_length = length};
        ++count;
        write_pos = write_end % storage_capacity;
    }
    [[nodiscard]] std::optional<std::string_view> front() const noexcept
    {
        return this->at(0u);
    }
    [[nodiscard]] std::optional<std::string_view> back() const noexcept
    {
        if (m_state.m_count == 0u) { return std::nullopt; }
        return this->at(m_state.m_count - 1u);
    }
    void popFront() noexcept
    {
        auto & [storage, slots, head, count, write_pos] = m_state;
        if (count == 0u) { return; }
        head = (head + 1u) % slots.size();
        --count;
    }
    [[nodiscard]] std::optional<std::string_view> at(std::size_t index) const noexcept
    {
        const auto & [storage, slots, head, count, write_pos] = m_state;
        if (index >= count or slots.empty()) { return std::nullopt; }
        const StringRingSlot & slot = slots[(head + index) % slots.size()];
        return std::string_view {storage.data() + slot.m_offset, slot.m_length};
    }
    [[nodiscard]] std::size_t size() const noexcept { return m_state.m_count; }
    [[nodiscard]] bool isEmpty() const noexcept { return m_state.m_count == 0u; }
    [[nodiscard]] std::size_t getStorageBytes() const noexcept { return m_state.m_storage.size(); }
private:
    StringRingState m_state;
};

} // namespace lcf::console::details
