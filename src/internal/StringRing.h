#pragma once

#include <console/declarations/structs.h>
#include <console/utils/storage.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace lcf::console::details {

class StringRing
{
    static constexpr std::size_t k_entry_avg_divisor = 4u;
    static constexpr std::size_t k_min_entry_avg_bytes = 64u;
    static constexpr std::size_t k_max_entry_avg_bytes = 256u;
    struct Slot
    {
        std::size_t m_offset = 0;
        std::size_t m_length = 0;
        std::size_t m_reserved = 0;
    };
private:
    [[nodiscard]] static constexpr std::size_t compute_storage_bytes(std::size_t capacity, std::size_t max_entry_bytes) noexcept
    {
        if (capacity == 0u) { return 0u; }
        const std::size_t per_entry = std::clamp<std::size_t>(max_entry_bytes / k_entry_avg_divisor, k_min_entry_avg_bytes, k_max_entry_avg_bytes);
        if (capacity > SIZE_MAX / per_entry) { return SIZE_MAX; }
        return std::max(max_entry_bytes, capacity * per_entry);
    }
public:
    [[nodiscard]] static StorageRequirements getStorageRequirements(std::size_t capacity, std::size_t max_entry_bytes) noexcept
    {
        return container_overhead(2u) + storage_requirements_of<char>(compute_storage_bytes(capacity, max_entry_bytes)) +
            storage_requirements_of<Slot>(capacity);
    }
public:
    StringRing(std::pmr::memory_resource & resource, std::size_t capacity, std::size_t max_entry_bytes) :
        m_storage(compute_storage_bytes(capacity, max_entry_bytes), '\0', std::addressof(resource)),
        m_slots(capacity, Slot {}, std::addressof(resource))
    {}
public:
    void push(std::string_view item) noexcept;
    [[nodiscard]] std::optional<std::string_view> front() const noexcept { return this->at(0u); }
    [[nodiscard]] std::optional<std::string_view> back() const noexcept
    {
        if (m_count == 0u) { return std::nullopt; }
        return this->at(m_count - 1u);
    }
    void popFront() noexcept
    {
        if (m_count == 0u) { return; }
        m_used -= m_slots[m_head].m_reserved;
        m_head = (m_head + 1u) % m_slots.size();
        --m_count;
    }
    [[nodiscard]] std::optional<std::string_view> at(std::size_t index) const noexcept
    {
        if (index >= m_count or m_slots.empty()) { return std::nullopt; }
        const Slot & slot = m_slots[(m_head + index) % m_slots.size()];
        return std::string_view {std::span {m_storage}.subspan(slot.m_offset, slot.m_length)};
    }
    [[nodiscard]] std::size_t size() const noexcept { return m_count; }
    [[nodiscard]] bool empty() const noexcept { return m_count == 0u; }
    [[nodiscard]] std::size_t getStorageCapacityBytes() const noexcept { return m_storage.size(); }
    [[nodiscard]] HistoryBufferCapacity getCapacity() const noexcept
    { return {.m_max_entries = m_slots.size(), .m_text_buffer_bytes = m_storage.size()}; }
    void copySnapshot(std::pmr::vector<char> & text_out, std::pmr::vector<std::string_view> & entries_out) const;
private:
    std::pmr::vector<char> m_storage;
    std::pmr::vector<Slot> m_slots;
    std::size_t m_head = 0;
    std::size_t m_count = 0;
    std::size_t m_write_pos = 0;
    std::size_t m_used = 0;
};

} // namespace lcf::console::details
