#include "internal/StyledLineBuffer.h"

#include <algorithm>
#include <memory>
#include <ranges>

namespace lcf::console::details {

namespace stdr = std::ranges;
namespace stdv = std::views;

namespace {

constexpr std::size_t ring_index(std::size_t base, std::size_t offset, std::size_t capacity) noexcept
{
    return (base + offset) % capacity;
}

template <typename Slot>
auto ring_view(const std::pmr::vector<Slot> & ring, std::size_t first, std::size_t count) noexcept
{
    return stdv::iota(std::size_t {0u}, count) |
        stdv::transform([&ring, first](std::size_t offset) noexcept -> const Slot & {
            return ring[ring_index(first, offset, ring.size())];
        });
}

} // namespace

void StyledLineBuffer::appendText(std::string_view text, TextStyle style, StreamKind stream_kind) noexcept
{
    const std::size_t max_chunk = std::max<std::size_t>(1u, m_text_ring.size() / k_max_chunk_divisor);
    while (not text.empty()) {
        const std::size_t chunk_length = std::min(text.size(), max_chunk);
        this->appendChunk(text.substr(0u, chunk_length), style, stream_kind);
        text.remove_prefix(chunk_length);
    }
}

void StyledLineBuffer::newline(StreamKind stream_kind) noexcept
{
    if (not m_active_line_open) { this->ensureActiveLine(stream_kind); }
    m_active_line_open = false;
    m_carriage_return_pending = false;
    ++m_revision;
}

void StyledLineBuffer::clearActiveLine() noexcept
{
    if (not m_active_line_open) { return; }
    this->resetActiveLineContent();
    m_carriage_return_pending = false;
    ++m_revision;
}

void StyledLineBuffer::clear() noexcept
{
    this->resetCursors();
    ++m_revision;
}

void StyledLineBuffer::copySnapshot(SnapshotBuffers buffers) const
{
    buffers.m_text.clear();
    buffers.m_segments.clear();
    buffers.m_lines.clear();
    if (m_line_count == 0u) { return; }
    buffers.m_text.reserve(m_text_used);
    buffers.m_segments.reserve(m_segment_count);
    buffers.m_lines.reserve(m_line_count);
    for (const LineSlot & slot : ring_view(m_line_ring, m_line_head, m_line_count)) {
        const std::span<const TextSegment> line_segments = this->copyLineSegments(slot, buffers);
        buffers.m_lines.push_back(StyledLine {
            .m_sequence = slot.m_sequence,
            .m_stream_kind = slot.m_stream_kind,
            .m_segments = line_segments,
        });
    }
}

void StyledLineBuffer::resetCursors() noexcept
{
    m_text_head = 0;
    m_text_tail = 0;
    m_text_used = 0;
    m_segment_head = 0;
    m_segment_count = 0;
    m_line_head = 0;
    m_line_count = 0;
    m_active_line_open = false;
    m_carriage_return_pending = false;
}

StyledLineBuffer::LineSlot & StyledLineBuffer::activeLine() noexcept
{
    return m_line_ring[ring_index(m_line_head, m_line_count - 1u, m_line_ring.size())];
}

void StyledLineBuffer::evictOldestLine() noexcept
{
    if (m_line_count == 0u) { return; }
    const LineSlot & oldest = m_line_ring[m_line_head];
    m_text_head = ring_index(m_text_head, oldest.m_text_reserved, m_text_ring.size());
    m_text_used -= oldest.m_text_reserved;
    m_segment_head = ring_index(m_segment_head, oldest.m_segment_count, m_segment_ring.size());
    m_segment_count -= oldest.m_segment_count;
    m_line_head = ring_index(m_line_head, 1u, m_line_ring.size());
    --m_line_count;
    if (m_line_count == 0u) { this->resetCursors(); }
}

void StyledLineBuffer::resetActiveLineContent() noexcept
{
    if (not m_active_line_open or m_line_count == 0u) { return; }
    LineSlot & active = this->activeLine();
    m_text_used -= active.m_text_reserved;
    m_text_tail = ring_index(m_text_head, m_text_used, m_text_ring.size());
    m_segment_count -= active.m_segment_count;
    active.m_first_segment = static_cast<std::uint32_t>(ring_index(m_segment_head, m_segment_count, m_segment_ring.size()));
    active.m_segment_count = 0u;
    active.m_text_reserved = 0u;
}

StyledLineBuffer::LineSlot & StyledLineBuffer::ensureActiveLine(StreamKind stream_kind) noexcept
{
    if (m_active_line_open) {
        LineSlot & active = this->activeLine();
        if (active.m_segment_count == 0u) { active.m_stream_kind = stream_kind; }
        if (active.m_stream_kind == stream_kind) { return active; }
    }
    if (m_line_count == m_line_ring.size()) { this->evictOldestLine(); }
    const std::size_t line_index = ring_index(m_line_head, m_line_count, m_line_ring.size());
    const std::size_t next_segment = ring_index(m_segment_head, m_segment_count, m_segment_ring.size());
    m_line_ring[line_index] = LineSlot {
        .m_sequence = m_total_lines++,
        .m_stream_kind = stream_kind,
        .m_first_segment = static_cast<std::uint32_t>(next_segment),
    };
    ++m_line_count;
    ++m_revision;
    m_active_line_open = true;
    m_carriage_return_pending = false;
    return m_line_ring[line_index];
}

std::optional<StyledLineBuffer::TextSpanAllocation> StyledLineBuffer::reserveTextSpan(std::size_t length) noexcept
{
    const std::size_t text_capacity = m_text_ring.size();
    if (length == 0u or length > text_capacity) { return std::nullopt; }
    while (true) {
        const auto wraps = static_cast<std::size_t>(m_text_tail + length > text_capacity);
        const std::size_t offset = (1u - wraps) * m_text_tail;
        const std::size_t gap = wraps * (text_capacity - m_text_tail);
        const std::size_t needed = gap + length;
        if (m_text_used + needed <= text_capacity) {
            m_text_tail = (offset + length) % text_capacity;
            m_text_used += needed;
            return TextSpanAllocation {
                .m_offset = static_cast<std::uint32_t>(offset),
                .m_reserved = static_cast<std::uint32_t>(needed),
            };
        }
        if (m_line_count > 1u) { this->evictOldestLine(); continue; }
        this->resetActiveLineContent();
        if (m_text_used == 0u) {
            m_text_head = 0u;
            m_text_tail = 0u;
        }
        if (m_text_used + length > text_capacity) { return std::nullopt; }
    }
}

bool StyledLineBuffer::tryExtendTrailingSegment(LineSlot & active, std::string_view chunk, TextStyle style) noexcept
{
    if (active.m_segment_count == 0u) { return false; }
    const std::size_t text_capacity = m_text_ring.size();
    const std::size_t last_segment_index = ring_index(active.m_first_segment, active.m_segment_count - 1u, m_segment_ring.size());
    SegmentSlot & last_segment = m_segment_ring[last_segment_index];
    const std::size_t segment_end = static_cast<std::size_t>(last_segment.m_text_offset) + last_segment.m_text_length;
    if (last_segment.m_style != style or segment_end != m_text_tail or m_text_tail + chunk.size() > text_capacity) { return false; }
    while (m_text_used + chunk.size() > text_capacity and m_line_count > 1u) { this->evictOldestLine(); }
    if (m_text_used + chunk.size() > text_capacity) { return false; }
    stdr::copy(chunk, std::span {m_text_ring}.subspan(m_text_tail, chunk.size()).begin());
    m_text_tail = ring_index(m_text_tail, chunk.size(), text_capacity);
    m_text_used += chunk.size();
    const auto delta = static_cast<std::uint32_t>(chunk.size());
    last_segment.m_text_length += delta;
    active.m_text_reserved += delta;
    ++m_revision;
    return true;
}

void StyledLineBuffer::ensureSegmentCapacity() noexcept
{
    while (m_segment_count >= m_segment_ring.size() and m_line_count > 1u) { this->evictOldestLine(); }
    if (m_segment_count >= m_segment_ring.size()) { this->resetActiveLineContent(); }
}

void StyledLineBuffer::appendChunk(std::string_view chunk, TextStyle style, StreamKind stream_kind) noexcept
{
    LineSlot & active = this->ensureActiveLine(stream_kind);
    if (m_carriage_return_pending) {
        this->resetActiveLineContent();
        m_carriage_return_pending = false;
    }
    if (this->tryExtendTrailingSegment(active, chunk, style)) { return; }
    this->ensureSegmentCapacity();
    const std::optional<TextSpanAllocation> span = this->reserveTextSpan(chunk.size());
    if (not span.has_value()) { return; }
    stdr::copy(chunk, std::span {m_text_ring}.subspan(span->m_offset, chunk.size()).begin());
    const std::size_t segment_index = ring_index(m_segment_head, m_segment_count, m_segment_ring.size());
    m_segment_ring[segment_index] = SegmentSlot {
        .m_text_offset = span->m_offset,
        .m_text_length = static_cast<std::uint32_t>(chunk.size()),
        .m_style = style,
    };
    ++m_segment_count;
    ++active.m_segment_count;
    active.m_text_reserved += span->m_reserved;
    ++m_revision;
}

std::string_view StyledLineBuffer::copySegmentText(const SegmentSlot & segment_slot, std::pmr::vector<char> & text_out) const
{
    if (segment_slot.m_text_length == 0u) { return {}; }
    const auto text = std::span {m_text_ring}.subspan(segment_slot.m_text_offset, segment_slot.m_text_length);
    const auto inserted = text_out.insert_range(text_out.end(), text);
    return {std::to_address(inserted), text.size()};
}

std::span<const TextSegment> StyledLineBuffer::copyLineSegments(const LineSlot & slot, SnapshotBuffers & buffers) const
{
    const std::size_t first_segment = buffers.m_segments.size();
    for (const SegmentSlot & segment_slot : ring_view(m_segment_ring, slot.m_first_segment, slot.m_segment_count)) {
        const std::string_view text_sv = this->copySegmentText(segment_slot, buffers.m_text);
        buffers.m_segments.push_back(TextSegment {.m_text = text_sv, .m_style = segment_slot.m_style});
    }
    if (slot.m_segment_count == 0u) { return {}; }
    return std::span<const TextSegment> {buffers.m_segments}.subspan(first_segment, slot.m_segment_count);
}

} // namespace lcf::console::details
