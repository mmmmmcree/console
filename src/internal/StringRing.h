#pragma once

#include <console/declarations/structs.h>

#include <cstddef>
#include <memory_resource>
#include <string>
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

class StringRing
{
public:
    static StorageRequirements storage_requirements(std::size_t capacity, std::size_t max_entry_bytes) noexcept;
public:
    StringRing(std::pmr::memory_resource * resource_p, std::size_t capacity, std::size_t max_entry_bytes);
public:
    void push(std::string_view item) noexcept;
    bool tryPop(std::string & out) noexcept;

    std::string_view at(std::size_t index) const noexcept;
    std::string_view back() const noexcept;
    std::size_t size() const noexcept { return m_state.m_count; }
    bool isEmpty() const noexcept { return m_state.m_count == 0u; }
    std::size_t storageBytes() const noexcept { return m_state.m_storage.size(); }
private:
    StringRingState m_state;
};

} // namespace lcf::console::details
