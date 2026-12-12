#include "internal/StyledLineBuffer.h"

#include <algorithm>
#include <cstring>
#include <ranges>

namespace lcf::console::details {

namespace {

[[nodiscard]] constexpr std::size_t ring_index(std::size_t base, std::size_t offset, std::size_t capacity) noexcept
{
    return (base + offset) % capacity;
}

template <typename Slot>
[[nodiscard]] auto ring_view(const std::pmr::vector<Slot> & ring, std::size_t first, std::size_t count) noexcept
{
    return std::views::iota(std::size_t {0u}, count) |
        std::views::transform([&ring, first](std::size_t offset) noexcept -> const Slot & {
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
    if (not m_active_line_open) { (void)this->ensureActiveLine(stream_kind); }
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
    buffers.m_runs.clear();
    buffers.m_lines.clear();
    if (m_line_count == 0u) { return; }
    buffers.m_text.reserve(m_text_used);
    buffers.m_runs.reserve(m_run_count);
    buffers.m_lines.reserve(m_line_count);
    for (const LineSlot & slot : ring_view(m_line_ring, m_line_head, m_line_count)) {
        const std::span<const StyledRun> line_runs = this->copyLineRuns(slot, buffers);
        buffers.m_lines.push_back(StyledLine {
            .m_sequence = slot.m_sequence,
            .m_stream_kind = slot.m_stream_kind,
            .m_runs = line_runs,
        });
    }
}

std::optional<std::string> StyledLineBuffer::copyLineText(std::size_t index) const
{
    if (index >= m_line_count) { return std::nullopt; }
    const LineSlot & slot = m_line_ring[ring_index(m_line_head, index, m_line_ring.size())];
    const auto runs = ring_view(m_run_ring, slot.m_first_run, slot.m_run_count);
    const std::size_t total_length = std::ranges::fold_left(runs, std::size_t {0u},
        [](std::size_t acc, const RunSlot & run_slot) noexcept { return acc + run_slot.m_text_length; });
    std::string out;
    out.reserve(total_length);
    for (const RunSlot & run_slot : runs) {
        out.append(m_text_ring.data() + run_slot.m_text_offset, run_slot.m_text_length);
    }
    return out;
}

void StyledLineBuffer::resetCursors() noexcept
{
    m_text_head = 0;
    m_text_tail = 0;
    m_text_used = 0;
    m_run_head = 0;
    m_run_count = 0;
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
    m_run_head = ring_index(m_run_head, oldest.m_run_count, m_run_ring.size());
    m_run_count -= oldest.m_run_count;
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
    m_run_count -= active.m_run_count;
    active.m_first_run = static_cast<std::uint32_t>(ring_index(m_run_head, m_run_count, m_run_ring.size()));
    active.m_run_count = 0u;
    active.m_text_reserved = 0u;
}

StyledLineBuffer::LineSlot & StyledLineBuffer::ensureActiveLine(StreamKind stream_kind) noexcept
{
    if (m_active_line_open) {
        LineSlot & active = this->activeLine();
        if (active.m_run_count == 0u) { active.m_stream_kind = stream_kind; }
        if (active.m_stream_kind == stream_kind) { return active; }
    }
    if (m_line_count == m_line_ring.size()) { this->evictOldestLine(); }
    const std::size_t line_index = ring_index(m_line_head, m_line_count, m_line_ring.size());
    const std::size_t next_run = ring_index(m_run_head, m_run_count, m_run_ring.size());
    m_line_ring[line_index] = LineSlot {
        .m_sequence = m_total_lines++,
        .m_stream_kind = stream_kind,
        .m_first_run = static_cast<std::uint32_t>(next_run),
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
        const bool wraps = m_text_tail + length > text_capacity;
        const std::size_t offset = wraps ? 0u : m_text_tail;
        const std::size_t gap = wraps ? (text_capacity - m_text_tail) : 0u;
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

bool StyledLineBuffer::tryExtendTrailingRun(LineSlot & active, std::string_view chunk, TextStyle style) noexcept
{
    if (active.m_run_count == 0u) { return false; }
    const std::size_t text_capacity = m_text_ring.size();
    const std::size_t last_run_index = ring_index(active.m_first_run, active.m_run_count - 1u, m_run_ring.size());
    RunSlot & last_run = m_run_ring[last_run_index];
    const std::size_t run_end = static_cast<std::size_t>(last_run.m_text_offset) + last_run.m_text_length;
    if (last_run.m_style != style or run_end != m_text_tail or m_text_tail + chunk.size() > text_capacity) { return false; }
    while (m_text_used + chunk.size() > text_capacity and m_line_count > 1u) { this->evictOldestLine(); }
    if (m_text_used + chunk.size() > text_capacity) { return false; }
    std::memcpy(m_text_ring.data() + m_text_tail, chunk.data(), chunk.size());
    m_text_tail = ring_index(m_text_tail, chunk.size(), text_capacity);
    m_text_used += chunk.size();
    const auto delta = static_cast<std::uint32_t>(chunk.size());
    last_run.m_text_length += delta;
    active.m_text_reserved += delta;
    ++m_revision;
    return true;
}

void StyledLineBuffer::ensureRunCapacity() noexcept
{
    while (m_run_count >= m_run_ring.size() and m_line_count > 1u) { this->evictOldestLine(); }
    if (m_run_count >= m_run_ring.size()) { this->resetActiveLineContent(); }
}

void StyledLineBuffer::appendChunk(std::string_view chunk, TextStyle style, StreamKind stream_kind) noexcept
{
    LineSlot & active = this->ensureActiveLine(stream_kind);
    if (m_carriage_return_pending) {
        this->resetActiveLineContent();
        m_carriage_return_pending = false;
    }
    if (this->tryExtendTrailingRun(active, chunk, style)) { return; }
    this->ensureRunCapacity();
    const std::optional<TextSpanAllocation> span = this->reserveTextSpan(chunk.size());
    if (not span.has_value()) { return; }
    std::memcpy(m_text_ring.data() + span->m_offset, chunk.data(), chunk.size());
    const std::size_t run_index = ring_index(m_run_head, m_run_count, m_run_ring.size());
    m_run_ring[run_index] = RunSlot {
        .m_text_offset = span->m_offset,
        .m_text_length = static_cast<std::uint32_t>(chunk.size()),
        .m_style = style,
    };
    ++m_run_count;
    ++active.m_run_count;
    active.m_text_reserved += span->m_reserved;
    ++m_revision;
}

std::string_view StyledLineBuffer::copyRunText(const RunSlot & run_slot, std::pmr::vector<char> & text_out) const
{
    if (run_slot.m_text_length == 0u) { return {}; }
    const std::size_t text_offset = text_out.size();
    text_out.resize(text_offset + run_slot.m_text_length);
    std::memcpy(text_out.data() + text_offset, m_text_ring.data() + run_slot.m_text_offset, run_slot.m_text_length);
    return {text_out.data() + text_offset, run_slot.m_text_length};
}

std::span<const StyledRun> StyledLineBuffer::copyLineRuns(const LineSlot & slot, SnapshotBuffers & buffers) const
{
    const std::size_t first_run = buffers.m_runs.size();
    for (const RunSlot & run_slot : ring_view(m_run_ring, slot.m_first_run, slot.m_run_count)) {
        const std::string_view text_sv = this->copyRunText(run_slot, buffers.m_text);
        buffers.m_runs.push_back(StyledRun {.m_text = text_sv, .m_style = run_slot.m_style});
    }
    if (slot.m_run_count == 0u) { return {}; }
    return {buffers.m_runs.data() + first_run, slot.m_run_count};
}

} // namespace lcf::console::details
