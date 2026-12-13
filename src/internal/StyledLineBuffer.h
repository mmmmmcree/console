#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>
#include <console/utils/storage.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace lcf::console::details {

struct SnapshotBuffers
{
    std::pmr::vector<char> & m_text;
    std::pmr::vector<TextSegment> & m_segments;
    std::pmr::vector<StyledLine> & m_lines;
};

class StyledLineBuffer
{
    static constexpr std::size_t k_max_chunk_divisor = 4u;

    struct SegmentSlot
    {
        std::uint32_t m_text_offset = 0;
        std::uint32_t m_text_length = 0;
        TextStyle m_style {};
    };

    struct LineSlot
    {
        std::uint64_t m_sequence = 0;
        StreamKind m_stream_kind = StreamKind::eStdout;
        std::uint32_t m_first_segment = 0;
        std::uint32_t m_segment_count = 0;
        std::uint32_t m_text_reserved = 0; // Includes padding when text wraps around the ring.
    };

    struct TextSpanAllocation
    {
        std::uint32_t m_offset = 0;
        std::uint32_t m_reserved = 0;
    };
public:
    static StorageRequirements getStorageRequirements(ReadBufferCapacity capacity) noexcept
    {
        return container_overhead(3u) + storage_requirements_of<char>(capacity.getTextBufferBytes()) +
            storage_requirements_of<SegmentSlot>(capacity.getMaxSegments()) +
            storage_requirements_of<LineSlot>(capacity.getMaxLines());
    }
public:
    StyledLineBuffer(std::pmr::memory_resource & resource, ReadBufferCapacity capacity) :
        m_text_ring(capacity.getTextBufferBytes(), '\0', std::addressof(resource)),
        m_segment_ring(capacity.getMaxSegments(), SegmentSlot {}, std::addressof(resource)),
        m_line_ring(capacity.getMaxLines(), LineSlot {}, std::addressof(resource))
    {}
public:
    void appendText(std::string_view text, TextStyle style, StreamKind stream_kind) noexcept;
    void newline(StreamKind stream_kind) noexcept;
    void carriageReturn() noexcept
    {
        if (m_active_line_open) { m_carriage_return_pending = true; }
    }
    void clearActiveLine() noexcept;
    void clear() noexcept;
    std::uint64_t getRevision() const noexcept { return m_revision; }
    std::size_t getLineCount() const noexcept { return m_line_count; }
    std::uint64_t getTotalLineCount() const noexcept { return m_total_lines; }
    ReadBufferCapacity getCapacity() const noexcept
    {
        return {
            .m_max_lines = m_line_ring.size(),
            .m_max_segments = m_segment_ring.size(),
            .m_text_buffer_bytes = m_text_ring.size(),
        };
    }
    void copySnapshot(SnapshotBuffers buffers) const;
private:
    void resetCursors() noexcept;
    LineSlot & activeLine() noexcept;
    void evictOldestLine() noexcept;
    void resetActiveLineContent() noexcept;
    LineSlot & ensureActiveLine(StreamKind stream_kind) noexcept;
    std::optional<TextSpanAllocation> reserveTextSpan(std::size_t length) noexcept;
    bool tryExtendTrailingSegment(LineSlot & active, std::string_view chunk, TextStyle style) noexcept;
    void ensureSegmentCapacity() noexcept;
    void appendChunk(std::string_view chunk, TextStyle style, StreamKind stream_kind) noexcept;
    std::string_view copySegmentText(const SegmentSlot & segment_slot, std::pmr::vector<char> & text_out) const;
    std::span<const TextSegment> copyLineSegments(const LineSlot & slot, SnapshotBuffers & buffers) const;
private:
    std::pmr::vector<char> m_text_ring;
    std::pmr::vector<SegmentSlot> m_segment_ring;
    std::pmr::vector<LineSlot> m_line_ring;
    std::size_t m_text_head = 0;
    std::size_t m_text_tail = 0;
    std::size_t m_text_used = 0;
    std::size_t m_segment_head = 0;
    std::size_t m_segment_count = 0;
    std::size_t m_line_head = 0;
    std::size_t m_line_count = 0;
    std::uint64_t m_total_lines = 0;
    std::uint64_t m_revision = 0;
    bool m_active_line_open = false;
    bool m_carriage_return_pending = false;
};

} // namespace lcf::console::details
