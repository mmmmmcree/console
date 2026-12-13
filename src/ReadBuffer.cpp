#include <console/ReadBuffer.h>

#include <console/error.h>
#include <console/utils/storage.h>

#include <memory>
#include <utility>

namespace lcf::console {

ReadBuffer & ReadBuffer::operator=(ReadBuffer && other) noexcept
{
    if (this == &other) { return *this; }
    // Reconstruct vectors in place to adopt other's memory_resource without copying or invalidating spans.
    std::destroy_at(&m_lines);
    std::destroy_at(&m_segments);
    std::destroy_at(&m_text);
    m_resource_p = other.m_resource_p;
    m_source_id = std::exchange(other.m_source_id, 0u);
    m_revision = std::exchange(other.m_revision, 0u);
    m_total_line_count = std::exchange(other.m_total_line_count, 0u);
    std::construct_at(&m_text, std::move(other.m_text));
    std::construct_at(&m_segments, std::move(other.m_segments));
    std::construct_at(&m_lines, std::move(other.m_lines));
    return *this;
}

std::error_code ReadBuffer::reserve(ReadBufferCapacity capacity) noexcept
{
    try {
        // Rebind each layer before the next allocation can throw.
        if (capacity.getTextBufferBytes() > m_text.capacity()) {
            m_text.reserve(capacity.getTextBufferBytes());
            std::span<const char> remaining_text {m_text};
            for (TextSegment & segment : m_segments) {
                segment.m_text = std::string_view {remaining_text.first(segment.m_text.size())};
                remaining_text = remaining_text.subspan(segment.m_text.size());
            }
        }
        if (capacity.getMaxSegments() > m_segments.capacity()) {
            m_segments.reserve(capacity.getMaxSegments());
            std::span<const TextSegment> remaining_segments {m_segments};
            for (StyledLine & line : m_lines) {
                line.m_segments = remaining_segments.first(line.m_segments.size());
                remaining_segments = remaining_segments.subspan(line.m_segments.size());
            }
        }
        m_lines.reserve(capacity.getMaxLines());
    } catch (...) {
        return make_error_code(errc::allocation_failed);
    }
    return {};
}

template <>
StorageRequirements storage_requirements_of<ReadBuffer>(ReadBufferCapacity capacity) noexcept
{
    return details::container_overhead(3u) + storage_requirements_of<char>(capacity.getTextBufferBytes()) +
        storage_requirements_of<TextSegment>(capacity.getMaxSegments()) + storage_requirements_of<StyledLine>(capacity.getMaxLines());
}

} // namespace lcf::console
