#pragma once

#include <console/config/macros.h>
#include <console/declarations/structs.h>
#include <console/export.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <memory_resource>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

LCF_CONSOLE_EXPORT
namespace lcf::console {

namespace details { struct ConsoleImpl; }

// Caller-owned read-only snapshot buffer of input history entries (oldest to newest).
// Pass to Console::readHistory(buffer) to refresh; no lock is held after readHistory() returns.
class HistoryBuffer
{
    friend struct details::ConsoleImpl;
public:
    using value_type = std::string_view;
    using const_iterator = const std::string_view *;
    using iterator = const_iterator;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;
    using reverse_iterator = const_reverse_iterator;
public:
    ~HistoryBuffer() noexcept = default;
    HistoryBuffer() noexcept : HistoryBuffer(*std::pmr::get_default_resource()) {}
    explicit HistoryBuffer(std::pmr::memory_resource & resource) noexcept :
        m_resource_p(std::addressof(resource)),
        m_text(m_resource_p),
        m_entries(m_resource_p) {}
    HistoryBuffer(const HistoryBuffer &) = delete;
    HistoryBuffer & operator=(const HistoryBuffer &) = delete;
    HistoryBuffer(HistoryBuffer && other) noexcept :
        m_resource_p(other.m_resource_p),
        m_source_id(std::exchange(other.m_source_id, 0u)),
        m_revision(std::exchange(other.m_revision, 0u)),
        m_text(std::move(other.m_text)),
        m_entries(std::move(other.m_entries)) {}
    LCF_CONSOLE_API HistoryBuffer & operator=(HistoryBuffer && other) noexcept;
public:
    [[nodiscard]] LCF_CONSOLE_API std::error_code reserve(HistoryBufferCapacity capacity) noexcept;
    void clear() noexcept
    {
        m_source_id = 0u;
        m_revision = 0u;
        m_entries.clear();
        m_text.clear();
    }
public:
    [[nodiscard]] std::pmr::memory_resource & getMemoryResource() const noexcept { return *m_resource_p; }
    [[nodiscard]] std::uint64_t getRevision() const noexcept { return m_revision; }
    [[nodiscard]] std::span<const std::string_view> getEntries() const noexcept { return m_entries; }
    [[nodiscard]] const std::string_view * data() const noexcept { return m_entries.data(); }
    [[nodiscard]] std::size_t size() const noexcept { return m_entries.size(); }
    [[nodiscard]] bool empty() const noexcept { return m_entries.empty(); }
    [[nodiscard]] std::string_view operator[](std::size_t index) const noexcept { return m_entries[index]; }
    [[nodiscard]] std::string_view front() const noexcept { return m_entries.front(); }
    [[nodiscard]] std::string_view back() const noexcept { return m_entries.back(); }
    [[nodiscard]] const_iterator begin() const noexcept { return m_entries.data(); }
    [[nodiscard]] const_iterator end() const noexcept { return m_entries.data() + m_entries.size(); }
    [[nodiscard]] const_iterator cbegin() const noexcept { return this->begin(); }
    [[nodiscard]] const_iterator cend() const noexcept { return this->end(); }
    [[nodiscard]] const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator {this->end()}; }
    [[nodiscard]] const_reverse_iterator rend() const noexcept { return const_reverse_iterator {this->begin()}; }
    [[nodiscard]] const_reverse_iterator crbegin() const noexcept { return this->rbegin(); }
    [[nodiscard]] const_reverse_iterator crend() const noexcept { return this->rend(); }
private:
    std::pmr::memory_resource * m_resource_p = std::pmr::get_default_resource();
    std::uint64_t m_source_id = 0;
    std::uint64_t m_revision = 0;
    std::pmr::vector<char> m_text;
    std::pmr::vector<std::string_view> m_entries;
};

} // namespace lcf::console
