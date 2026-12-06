#include "internal/StyledLineBuffer.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace lcf::console::details {

namespace {

constexpr std::size_t align_up(std::size_t value, std::size_t alignment) noexcept
{
    return (value + alignment - 1u) & ~(alignment - 1u);
}

} // namespace

StorageRequirements StyledLineBuffer::storage_requirements(std::size_t max_lines, std::size_t max_runs, std::size_t text_bytes) noexcept
{
    std::size_t total = 0;
    total = align_up(total, alignof(char)) + text_bytes;
    total = align_up(total, alignof(RunSlot)) + max_runs * sizeof(RunSlot);
    total = align_up(total, alignof(LineSlot)) + max_lines * sizeof(LineSlot);
    return {.m_size_bytes = total, .m_alignment = alignof(LineSlot)};
}

StyledLineBuffer::StyledLineBuffer(std::pmr::memory_resource * resource_p, std::size_t max_lines, std::size_t max_runs, std::size_t text_bytes) :
    m_text_ring(text_bytes, '\0', resource_p),
    m_run_ring(max_runs, RunSlot {}, resource_p),
    m_line_ring(max_lines, LineSlot {}, resource_p)
{}

void StyledLineBuffer::evictOldestLine() noexcept
{
    if (m_line_count == 0u) { return; }
    const LineSlot & oldest = m_line_ring[m_line_head];
    const std::size_t text_cap = m_text_ring.size();
    const std::size_t run_cap = m_run_ring.size();
    m_text_head = (m_text_head + oldest.m_text_reserved) % text_cap;
    m_text_used -= oldest.m_text_reserved;
    m_run_head = (m_run_head + oldest.m_run_count) % run_cap;
    m_run_count -= oldest.m_run_count;
    m_line_head = (m_line_head + 1u) % m_line_ring.size();
    --m_line_count;
    if (m_line_count == 0u) {
        m_text_head = 0;
        m_text_tail = 0;
        m_text_used = 0;
        m_run_head = 0;
        m_run_count = 0;
        m_active_line_open = false;
        m_carriage_return_pending = false;
    }
}

LineSlot & StyledLineBuffer::ensureActiveLine(StreamKind stream) noexcept
{
    if (m_active_line_open and m_line_count > 0u) {
        const std::size_t active_idx = (m_line_head + m_line_count - 1u) % m_line_ring.size();
        LineSlot & active = m_line_ring[active_idx];
        if (active.m_run_count == 0u or active.m_stream == stream) {
            active.m_stream = stream;
            return active;
        }
        m_active_line_open = false;
        m_carriage_return_pending = false;
    }
    if (m_line_count == m_line_ring.size()) { this->evictOldestLine(); }
    const std::size_t idx = (m_line_head + m_line_count) % m_line_ring.size();
    const std::size_t next_run = (m_run_head + m_run_count) % m_run_ring.size();
    m_line_ring[idx] = LineSlot {
        .m_sequence = m_total_lines++,
        .m_stream = stream,
        .m_first_run = static_cast<std::uint32_t>(next_run),
        .m_run_count = 0u,
        .m_text_reserved = 0u,
    };
    ++m_line_count;
    m_active_line_open = true;
    m_carriage_return_pending = false;
    return m_line_ring[idx];
}

void StyledLineBuffer::resetActiveLineContent() noexcept
{
    if (not m_active_line_open or m_line_count == 0u) { return; }
    const std::size_t active_idx = (m_line_head + m_line_count - 1u) % m_line_ring.size();
    LineSlot & active = m_line_ring[active_idx];
    m_text_used -= active.m_text_reserved;
    m_text_tail = (m_text_head + m_text_used) % m_text_ring.size();
    m_run_count -= active.m_run_count;
    active.m_first_run = static_cast<std::uint32_t>((m_run_head + m_run_count) % m_run_ring.size());
    active.m_run_count = 0u;
    active.m_text_reserved = 0u;
}

bool StyledLineBuffer::reserveTextSpan(std::size_t len, std::uint32_t & out_offset, std::uint32_t & out_reserved) noexcept
{
    const std::size_t cap = m_text_ring.size();
    if (len == 0u or len > cap) { return false; }

    for (;;) {
        std::size_t offset = m_text_tail;
        std::size_t gap = 0;
        if (m_text_tail + len > cap) {
            gap = cap - m_text_tail;
            offset = 0;
        }
        const std::size_t needed = gap + len;
        if (m_text_used + needed <= cap) {
            m_text_tail = (offset + len) % cap;
            m_text_used += needed;
            out_offset = static_cast<std::uint32_t>(offset);
            out_reserved = static_cast<std::uint32_t>(needed);
            return true;
        }
        if (m_line_count > 1u) {
            this->evictOldestLine();
        } else {
            this->resetActiveLineContent();
            if (m_text_used + len > cap) { return false; }
        }
    }
}

void StyledLineBuffer::appendText(std::string_view text, TextStyle style, StreamKind stream) noexcept
{
    if (text.empty()) { return; }
    const std::size_t max_chunk = std::max<std::size_t>(1u, m_text_ring.size() / 4u);
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t chunk_len = std::min(text.size() - pos, max_chunk);
        const std::string_view chunk = text.substr(pos, chunk_len);
        pos += chunk_len;

        LineSlot * active_p = &this->ensureActiveLine(stream);
        if (m_carriage_return_pending) {
            this->resetActiveLineContent();
            m_carriage_return_pending = false;
        }

        // Fast path: extend trailing run in place if style matches and ring has contiguous room.
        if (active_p->m_run_count > 0u) {
            const std::size_t last_run_idx = (active_p->m_first_run + active_p->m_run_count - 1u) % m_run_ring.size();
            RunSlot & last_run = m_run_ring[last_run_idx];
            const std::size_t run_end = static_cast<std::size_t>(last_run.m_text_offset) + last_run.m_text_length;
            if (last_run.m_style == style and run_end == m_text_tail and m_text_tail + chunk.size() <= m_text_ring.size()) {
                while (m_text_used + chunk.size() > m_text_ring.size() and m_line_count > 1u) {
                    this->evictOldestLine();
                }
                if (m_text_used + chunk.size() <= m_text_ring.size()) {
                    std::memcpy(m_text_ring.data() + m_text_tail, chunk.data(), chunk.size());
                    m_text_tail = (m_text_tail + chunk.size()) % m_text_ring.size();
                    m_text_used += chunk.size();
                    last_run.m_text_length += static_cast<std::uint32_t>(chunk.size());
                    last_run.m_text_reserved += static_cast<std::uint32_t>(chunk.size());
                    active_p->m_text_reserved += static_cast<std::uint32_t>(chunk.size());
                    ++m_revision;
                    continue;
                }
            }
        }

        while (m_run_count >= m_run_ring.size()) {
            if (m_line_count > 1u) {
                this->evictOldestLine();
            } else {
                this->resetActiveLineContent();
                break;
            }
        }
        active_p = &m_line_ring[(m_line_head + m_line_count - 1u) % m_line_ring.size()];

        std::uint32_t offset = 0;
        std::uint32_t reserved = 0;
        if (not this->reserveTextSpan(chunk.size(), offset, reserved)) { continue; }
        active_p = &m_line_ring[(m_line_head + m_line_count - 1u) % m_line_ring.size()];

        std::memcpy(m_text_ring.data() + offset, chunk.data(), chunk.size());
        const std::size_t run_idx = (m_run_head + m_run_count) % m_run_ring.size();
        m_run_ring[run_idx] = RunSlot {
            .m_text_offset = offset,
            .m_text_length = static_cast<std::uint32_t>(chunk.size()),
            .m_text_reserved = reserved,
            .m_style = style,
        };
        ++m_run_count;
        ++active_p->m_run_count;
        active_p->m_text_reserved += reserved;
        ++m_revision;
    }
}

void StyledLineBuffer::newline(StreamKind stream) noexcept
{
    if (not m_active_line_open) { (void)this->ensureActiveLine(stream); }
    m_active_line_open = false;
    m_carriage_return_pending = false;
    ++m_revision;
}

void StyledLineBuffer::carriageReturn() noexcept
{
    if (m_active_line_open) { m_carriage_return_pending = true; }
}

void StyledLineBuffer::clearActiveLine() noexcept
{
    if (m_active_line_open) {
        this->resetActiveLineContent();
        m_carriage_return_pending = false;
        ++m_revision;
    }
}

void StyledLineBuffer::clear() noexcept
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
    ++m_revision;
}

void StyledLineBuffer::visitLines(std::size_t start_index, std::size_t max_count, void * ctx, void(*fn)(void *, const StyledLine &)) const
{
    if (not fn or start_index >= m_line_count or max_count == 0u) { return; }
    const std::size_t end_index = std::min(m_line_count, start_index + max_count);
    const std::size_t line_cap = m_line_ring.size();
    const std::size_t run_cap = m_run_ring.size();
    std::array<StyledRun, 64> stack_runs {};
    std::vector<StyledRun> heap_runs;

    for (std::size_t i = start_index; i < end_index; ++i) {
        const LineSlot & slot = m_line_ring[(m_line_head + i) % line_cap];
        StyledRun * dst = stack_runs.data();
        if (slot.m_run_count > stack_runs.size()) {
            heap_runs.resize(slot.m_run_count);
            dst = heap_runs.data();
        }
        for (std::size_t r = 0; r < slot.m_run_count; ++r) {
            const RunSlot & rs = m_run_ring[(slot.m_first_run + r) % run_cap];
            dst[r] = StyledRun {
                .m_text = std::string_view {m_text_ring.data() + rs.m_text_offset, rs.m_text_length},
                .m_style = rs.m_style,
            };
        }
        const StyledLine view {
            .m_sequence = slot.m_sequence,
            .m_stream = slot.m_stream,
            .m_runs = std::span<const StyledRun> {dst, slot.m_run_count},
        };
        fn(ctx, view);
    }
}

std::string StyledLineBuffer::copyLineText(std::size_t index) const
{
    std::string out;
    if (index >= m_line_count) { return out; }
    const LineSlot & slot = m_line_ring[(m_line_head + index) % m_line_ring.size()];
    const std::size_t run_cap = m_run_ring.size();
    std::size_t total_len = 0;
    for (std::size_t r = 0; r < slot.m_run_count; ++r) {
        total_len += m_run_ring[(slot.m_first_run + r) % run_cap].m_text_length;
    }
    out.reserve(total_len);
    for (std::size_t r = 0; r < slot.m_run_count; ++r) {
        const RunSlot & rs = m_run_ring[(slot.m_first_run + r) % run_cap];
        out.append(m_text_ring.data() + rs.m_text_offset, rs.m_text_length);
    }
    return out;
}

} // namespace lcf::console::details
