#include <console/ReadBuffer.h>

#include <console/Console.h>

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
    m_text.reserve(options.getTextBufferBytes());
    m_runs.reserve(options.getMaxRuns());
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

} // namespace lcf::console
