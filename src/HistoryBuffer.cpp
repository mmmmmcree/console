#include <console/HistoryBuffer.h>

#include <console/error.h>
#include <console/utils/storage.h>

#include <memory>
#include <span>
#include <string_view>
#include <utility>

namespace lcf::console {

HistoryBuffer & HistoryBuffer::operator=(HistoryBuffer && other) noexcept
{
    if (this == &other) { return *this; }
    // Reconstruct vectors in place to adopt other's memory_resource without copying or invalidating views.
    std::destroy_at(&m_entries);
    std::destroy_at(&m_text);
    m_resource_p = other.m_resource_p;
    m_source_id = std::exchange(other.m_source_id, 0u);
    m_revision = std::exchange(other.m_revision, 0u);
    std::construct_at(&m_text, std::move(other.m_text));
    std::construct_at(&m_entries, std::move(other.m_entries));
    return *this;
}

std::error_code HistoryBuffer::reserve(HistoryBufferCapacity capacity) noexcept
{
    try {
        if (capacity.getTextBufferBytes() > m_text.capacity()) {
            m_text.reserve(capacity.getTextBufferBytes());
            std::span<const char> remaining_text {m_text};
            for (std::string_view & entry : m_entries) {
                entry = std::string_view {remaining_text.first(entry.size())};
                remaining_text = remaining_text.subspan(entry.size());
            }
        }
        m_entries.reserve(capacity.getMaxEntries());
    } catch (...) {
        return make_error_code(errc::allocation_failed);
    }
    return {};
}

template <>
StorageRequirements storage_requirements_of<HistoryBuffer>(HistoryBufferCapacity capacity) noexcept
{
    return details::container_overhead(2u) + storage_requirements_of<char>(capacity.getTextBufferBytes()) +
        storage_requirements_of<std::string_view>(capacity.getMaxEntries());
}

} // namespace lcf::console
