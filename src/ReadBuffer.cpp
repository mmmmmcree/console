#include <console/ReadBuffer.h>

#include <console/Console.h>
#include <console/options.h>
#include <console/utils/storage.h>

#include <memory>
#include <utility>

namespace lcf::console {

ReadBuffer & ReadBuffer::operator=(ReadBuffer && other) noexcept
{
    if (this == &other) { return *this; }
    // Reconstruct vectors in place to adopt other's memory_resource without copying or invalidating spans.
    std::destroy_at(&m_lines);
    std::destroy_at(&m_runs);
    std::destroy_at(&m_text);
    m_resource_p = other.m_resource_p;
    m_source_id = std::exchange(other.m_source_id, 0u);
    m_revision = std::exchange(other.m_revision, 0u);
    m_total_line_count = std::exchange(other.m_total_line_count, 0u);
    std::construct_at(&m_text, std::move(other.m_text));
    std::construct_at(&m_runs, std::move(other.m_runs));
    std::construct_at(&m_lines, std::move(other.m_lines));
    return *this;
}

void ReadBuffer::reserve(const ConsoleOptions & options)
{
    // Rebind each layer before the next allocation can throw.
    if (options.getTextBufferBytes() > m_text.capacity()) {
        m_text.reserve(options.getTextBufferBytes());
        std::size_t offset = 0;
        for (StyledRun & run : m_runs) {
            run.m_text = {m_text.data() + offset, run.m_text.size()};
            offset += run.m_text.size();
        }
    }
    if (options.getMaxRuns() > m_runs.capacity()) {
        m_runs.reserve(options.getMaxRuns());
        std::size_t offset = 0;
        for (StyledLine & line : m_lines) {
            line.m_runs = {m_runs.data() + offset, line.m_runs.size()};
            offset += line.m_runs.size();
        }
    }
    m_lines.reserve(options.getMaxLines());
}

bool ReadBuffer::sync(const Console & console)
{
    try { return console.syncReadBuffer(*this); }
    catch (...) {
        this->clear();
        throw;
    }
}

template <>
StorageRequirements storage_requirements_of<ReadBuffer>(const ConsoleOptions & options) noexcept
{
    return details::container_overhead(3u) + storage_requirements_of<char>(options.getTextBufferBytes()) +
        storage_requirements_of<StyledRun>(options.getMaxRuns()) + storage_requirements_of<StyledLine>(options.getMaxLines());
}

} // namespace lcf::console
