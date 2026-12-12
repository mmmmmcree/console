#pragma once

#include <console/utils/storage.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <optional>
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
    };
public:
    [[nodiscard]] static StorageRequirements getStorageRequirements(std::size_t capacity, std::size_t max_entry_bytes) noexcept
    {
        if (capacity == 0u) { return {}; }
        return storage_requirements_for<char>(computeStorageBytes(capacity, max_entry_bytes)) +
            storage_requirements_for<Slot>(capacity);
    }
public:
    StringRing(std::pmr::memory_resource & resource, std::size_t capacity, std::size_t max_entry_bytes) :
        m_storage(computeStorageBytes(capacity, max_entry_bytes), '\0', std::addressof(resource)),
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
        m_head = (m_head + 1u) % m_slots.size();
        --m_count;
    }
    [[nodiscard]] std::optional<std::string_view> at(std::size_t index) const noexcept
    {
        if (index >= m_count or m_slots.empty()) { return std::nullopt; }
        const Slot & slot = m_slots[(m_head + index) % m_slots.size()];
        return std::string_view {m_storage.data() + slot.m_offset, slot.m_length};
    }
    [[nodiscard]] std::size_t size() const noexcept { return m_count; }
    [[nodiscard]] bool empty() const noexcept { return m_count == 0u; }
    [[nodiscard]] std::size_t getStorageCapacityBytes() const noexcept { return m_storage.size(); }
private:
    [[nodiscard]] static constexpr std::size_t computeStorageBytes(std::size_t capacity, std::size_t max_entry_bytes) noexcept
    {
        if (capacity == 0u) { return 0u; }
        const std::size_t per_entry = std::clamp<std::size_t>(
            max_entry_bytes / k_entry_avg_divisor, k_min_entry_avg_bytes, k_max_entry_avg_bytes);
        return std::max<std::size_t>(max_entry_bytes, capacity * per_entry);
    }
    [[nodiscard]] static constexpr bool isSlotOverlapping(const Slot & slot, std::size_t begin, std::size_t end) noexcept
    {
        return (begin < end) and (slot.m_offset < end) and (slot.m_offset + slot.m_length > begin);
    }
    [[nodiscard]] bool shouldEvictOldest(std::size_t write_begin, std::size_t write_end) const noexcept
    {
        if (m_count == 0u) { return false; }
        if (m_count >= m_slots.size()) { return true; }
        return isSlotOverlapping(m_slots[m_head], write_begin, write_end);
    }
private:
    std::pmr::vector<char> m_storage;
    std::pmr::vector<Slot> m_slots;
    std::size_t m_head = 0;
    std::size_t m_count = 0;
    std::size_t m_write_pos = 0;
};

} // namespace lcf::console::details
