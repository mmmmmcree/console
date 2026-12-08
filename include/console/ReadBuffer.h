#pragma once

#include <console/config/macros.h>
#include <console/declarations/structs.h>
#include <console/export.h>
#include <console/options.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <span>
#include <utility>
#include <vector>

LCF_CONSOLE_EXPORT
namespace lcf::console {

class Console;

// Caller-owned read-only snapshot buffer of styled console lines.
// Call sync(console) to refresh; no lock is held after sync() returns.
class ReadBuffer
{
public:
    using value_type = StyledLine;
    using const_iterator = const StyledLine *;
    using iterator = const_iterator;
public:
    LCF_CONSOLE_API static StorageRequirements get_storage_requirements(const ConsoleOptions & options) noexcept;
public:
    ~ReadBuffer() noexcept = default;
    explicit ReadBuffer(std::pmr::memory_resource & resource = *std::pmr::get_default_resource()) noexcept :
        m_resource_p(std::addressof(resource)),
        m_text(m_resource_p),
        m_runs(m_resource_p),
        m_lines(m_resource_p) {}
    ReadBuffer(const ReadBuffer &) = delete;
    ReadBuffer & operator=(const ReadBuffer &) = delete;
    ReadBuffer(ReadBuffer && other) noexcept :
        m_resource_p(other.m_resource_p),
        m_source_id(std::exchange(other.m_source_id, 0u)),
        m_revision(std::exchange(other.m_revision, 0u)),
        m_total_line_count(std::exchange(other.m_total_line_count, 0u)),
        m_text(std::move(other.m_text)),
        m_runs(std::move(other.m_runs)),
        m_lines(std::move(other.m_lines)) {}
    LCF_CONSOLE_API ReadBuffer & operator=(ReadBuffer && other) noexcept;
    explicit operator bool() const noexcept { return not this->empty(); }
public:
    LCF_CONSOLE_API void reserve(const ConsoleOptions & options);
    LCF_CONSOLE_API bool sync(const Console & console);
    void clear() noexcept
    {
        m_source_id = 0u;
        m_revision = 0u;
        m_total_line_count = 0u;
        m_lines.clear();
        m_runs.clear();
        m_text.clear();
    }
public:
    std::pmr::memory_resource & getMemoryResource() const noexcept { return *m_resource_p; }
    std::uint64_t getRevision() const noexcept { return m_revision; }
    std::uint64_t getTotalLineCount() const noexcept { return m_total_line_count; }
    std::span<const StyledLine> getLines() const noexcept { return m_lines; }
    const StyledLine * data() const noexcept { return m_lines.data(); }
    std::size_t size() const noexcept { return m_lines.size(); }
    bool empty() const noexcept { return m_lines.empty(); }
    const StyledLine & operator[](std::size_t index) const noexcept { return m_lines[index]; }
    const StyledLine & front() const noexcept { return m_lines.front(); }
    const StyledLine & back() const noexcept { return m_lines.back(); }
    const_iterator begin() const noexcept { return m_lines.data(); }
    const_iterator end() const noexcept { return m_lines.data() + m_lines.size(); }
    const_iterator cbegin() const noexcept { return this->begin(); }
    const_iterator cend() const noexcept { return this->end(); }
private:
    std::pmr::memory_resource * m_resource_p = std::pmr::get_default_resource();
    std::uint64_t m_source_id = 0;
    std::uint64_t m_revision = 0;
    std::uint64_t m_total_line_count = 0;
    std::pmr::vector<char> m_text;
    std::pmr::vector<StyledRun> m_runs;
    std::pmr::vector<StyledLine> m_lines;
};

} // namespace lcf::console
