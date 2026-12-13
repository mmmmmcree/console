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
#include <system_error>
#include <utility>
#include <vector>

LCF_CONSOLE_EXPORT
namespace lcf::console {

namespace details { struct ConsoleImpl; }

// Caller-owned read-only snapshot buffer of styled console lines.
// Pass to Console::readLines(buffer) to refresh; no lock is held after readLines() returns.
class ReadBuffer
{
    friend struct details::ConsoleImpl;
public:
    using value_type = StyledLine;
    using const_iterator = const StyledLine *;
    using iterator = const_iterator;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;
    using reverse_iterator = const_reverse_iterator;
public:
    ~ReadBuffer() noexcept = default;
    ReadBuffer() noexcept : ReadBuffer(*std::pmr::get_default_resource()) {}
    explicit ReadBuffer(std::pmr::memory_resource & resource) noexcept :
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
public:
    [[nodiscard]] LCF_CONSOLE_API std::error_code reserve(ReadBufferCapacity capacity) noexcept;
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
    [[nodiscard]] std::pmr::memory_resource & getMemoryResource() const noexcept { return *m_resource_p; }
    [[nodiscard]] std::uint64_t getRevision() const noexcept { return m_revision; }
    [[nodiscard]] std::uint64_t getTotalLineCount() const noexcept { return m_total_line_count; }
    [[nodiscard]] std::span<const StyledLine> getLines() const noexcept { return m_lines; }
    [[nodiscard]] const StyledLine * data() const noexcept { return m_lines.data(); }
    [[nodiscard]] std::size_t size() const noexcept { return m_lines.size(); }
    [[nodiscard]] bool empty() const noexcept { return m_lines.empty(); }
    [[nodiscard]] const StyledLine & operator[](std::size_t index) const noexcept { return m_lines[index]; }
    [[nodiscard]] const StyledLine & front() const noexcept { return m_lines.front(); }
    [[nodiscard]] const StyledLine & back() const noexcept { return m_lines.back(); }
    [[nodiscard]] const_iterator begin() const noexcept { return m_lines.data(); }
    [[nodiscard]] const_iterator end() const noexcept { return m_lines.data() + m_lines.size(); }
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
    std::uint64_t m_total_line_count = 0;
    std::pmr::vector<char> m_text;
    std::pmr::vector<StyledRun> m_runs;
    std::pmr::vector<StyledLine> m_lines;
};

} // namespace lcf::console
