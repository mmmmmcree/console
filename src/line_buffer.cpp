#include "internal/StyledLineBuffer.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace lcf::console::details {

namespace {

constexpr std::size_t ring_index(std::size_t base, std::size_t offset, std::size_t cap) noexcept
{
    return (base + offset) % cap;
}

LineSlot & active_line(StyledLineRingState & state) noexcept
{
    return state.m_line_ring[ring_index(state.m_line_head, state.m_line_count - 1u, state.m_line_ring.size())];
}

void evict_oldest_line(StyledLineRingState & state) noexcept
{
    if (state.m_line_count == 0u) { return; }
    const LineSlot & oldest = state.m_line_ring[state.m_line_head];
    state.m_text_head = ring_index(state.m_text_head, oldest.m_text_reserved, state.m_text_ring.size());
    state.m_text_used -= oldest.m_text_reserved;
    state.m_run_head = ring_index(state.m_run_head, oldest.m_run_count, state.m_run_ring.size());
    state.m_run_count -= oldest.m_run_count;
    state.m_line_head = ring_index(state.m_line_head, 1u, state.m_line_ring.size());
    --state.m_line_count;
    if (state.m_line_count == 0u) {
        state.m_text_head = 0;
        state.m_text_tail = 0;
        state.m_text_used = 0;
        state.m_run_head = 0;
        state.m_run_count = 0;
        state.m_active_line_open = false;
        state.m_carriage_return_pending = false;
    }
}

void reset_active_line_content(StyledLineRingState & state) noexcept
{
    if (not state.m_active_line_open or state.m_line_count == 0u) { return; }
    LineSlot & active = active_line(state);
    state.m_text_used -= active.m_text_reserved;
    state.m_text_tail = ring_index(state.m_text_head, state.m_text_used, state.m_text_ring.size());
    state.m_run_count -= active.m_run_count;
    active.m_first_run = static_cast<std::uint32_t>(ring_index(state.m_run_head, state.m_run_count, state.m_run_ring.size()));
    active.m_run_count = 0u;
    active.m_text_reserved = 0u;
}

LineSlot & ensure_active_line(StyledLineRingState & state, StreamKind stream) noexcept
{
    if (state.m_active_line_open and state.m_line_count > 0u) {
        LineSlot & active = active_line(state);
        if (active.m_run_count == 0u or active.m_stream == stream) {
            active.m_stream = stream;
            return active;
        }
        state.m_active_line_open = false;
        state.m_carriage_return_pending = false;
    }
    if (state.m_line_count == state.m_line_ring.size()) { evict_oldest_line(state); }
    const std::size_t idx = ring_index(state.m_line_head, state.m_line_count, state.m_line_ring.size());
    const std::size_t next_run = ring_index(state.m_run_head, state.m_run_count, state.m_run_ring.size());
    state.m_line_ring[idx] = LineSlot {
        .m_sequence = state.m_total_lines++,
        .m_stream = stream,
        .m_first_run = static_cast<std::uint32_t>(next_run),
        .m_run_count = 0u,
        .m_text_reserved = 0u,
    };
    ++state.m_line_count;
    state.m_active_line_open = true;
    state.m_carriage_return_pending = false;
    return state.m_line_ring[idx];
}

bool reserve_text_span(StyledLineRingState & state, std::size_t len, std::uint32_t & out_offset, std::uint32_t & out_reserved) noexcept
{
    const std::size_t cap = state.m_text_ring.size();
    if (len == 0u or len > cap) { return false; }

    for (;;) {
        const bool wraps = state.m_text_tail + len > cap;
        const std::size_t offset = wraps ? 0u : state.m_text_tail;
        const std::size_t gap = wraps ? (cap - state.m_text_tail) : 0u;
        const std::size_t needed = gap + len;
        if (state.m_text_used + needed <= cap) {
            state.m_text_tail = (offset + len) % cap;
            state.m_text_used += needed;
            out_offset = static_cast<std::uint32_t>(offset);
            out_reserved = static_cast<std::uint32_t>(needed);
            return true;
        }
        if (state.m_line_count > 1u) {
            evict_oldest_line(state);
        } else {
            reset_active_line_content(state);
            if (state.m_text_used == 0u) {
                state.m_text_head = 0u;
                state.m_text_tail = 0u;
            }
            if (state.m_text_used + len > cap) { return false; }
        }
    }
}

bool try_extend_trailing_run(StyledLineRingState & state, LineSlot & active, std::string_view chunk, TextStyle style) noexcept
{
    if (active.m_run_count == 0u) { return false; }
    const std::size_t text_cap = state.m_text_ring.size();
    const std::size_t last_run_idx = ring_index(active.m_first_run, active.m_run_count - 1u, state.m_run_ring.size());
    RunSlot & last_run = state.m_run_ring[last_run_idx];
    const std::size_t run_end = static_cast<std::size_t>(last_run.m_text_offset) + last_run.m_text_length;
    if (last_run.m_style != style or run_end != state.m_text_tail or state.m_text_tail + chunk.size() > text_cap) {
        return false;
    }

    while (state.m_text_used + chunk.size() > text_cap and state.m_line_count > 1u) {
        evict_oldest_line(state);
    }
    if (state.m_text_used + chunk.size() > text_cap) { return false; }

    std::memcpy(state.m_text_ring.data() + state.m_text_tail, chunk.data(), chunk.size());
    state.m_text_tail = ring_index(state.m_text_tail, chunk.size(), text_cap);
    state.m_text_used += chunk.size();
    const auto delta = static_cast<std::uint32_t>(chunk.size());
    last_run.m_text_length += delta;
    last_run.m_text_reserved += delta;
    active.m_text_reserved += delta;
    ++state.m_revision;
    return true;
}

void ensure_run_capacity(StyledLineRingState & state) noexcept
{
    while (state.m_run_count >= state.m_run_ring.size()) {
        if (state.m_line_count > 1u) {
            evict_oldest_line(state);
        } else {
            reset_active_line_content(state);
            break;
        }
    }
}

void append_chunk(StyledLineRingState & state, std::string_view chunk, TextStyle style, StreamKind stream) noexcept
{
    LineSlot & active = ensure_active_line(state, stream);
    if (state.m_carriage_return_pending) {
        reset_active_line_content(state);
        state.m_carriage_return_pending = false;
    }
    if (try_extend_trailing_run(state, active, chunk, style)) { return; }

    ensure_run_capacity(state);
    std::uint32_t offset = 0;
    std::uint32_t reserved = 0;
    if (not reserve_text_span(state, chunk.size(), offset, reserved)) { return; }

    LineSlot & current = active_line(state);
    std::memcpy(state.m_text_ring.data() + offset, chunk.data(), chunk.size());
    const std::size_t run_idx = ring_index(state.m_run_head, state.m_run_count, state.m_run_ring.size());
    state.m_run_ring[run_idx] = RunSlot {
        .m_text_offset = offset,
        .m_text_length = static_cast<std::uint32_t>(chunk.size()),
        .m_text_reserved = reserved,
        .m_style = style,
    };
    ++state.m_run_count;
    ++current.m_run_count;
    current.m_text_reserved += reserved;
    ++state.m_revision;
}

void materialize_runs(const StyledLineRingState & state, const LineSlot & slot, StyledRun * dst) noexcept
{
    const std::size_t run_cap = state.m_run_ring.size();
    for (std::size_t r = 0; r < slot.m_run_count; ++r) {
        const RunSlot & rs = state.m_run_ring[ring_index(slot.m_first_run, r, run_cap)];
        dst[r] = StyledRun {
            .m_text = std::string_view {state.m_text_ring.data() + rs.m_text_offset, rs.m_text_length},
            .m_style = rs.m_style,
        };
    }
}

} // namespace

StorageRequirements StyledLineBuffer::storage_requirements(std::size_t max_lines, std::size_t max_runs, std::size_t text_bytes) noexcept
{
    return StorageRequirements::for_type<char>(text_bytes)
        + StorageRequirements::for_type<RunSlot>(max_runs)
        + StorageRequirements::for_type<LineSlot>(max_lines);
}

StyledLineBuffer::StyledLineBuffer(std::pmr::memory_resource * resource_p, std::size_t max_lines, std::size_t max_runs, std::size_t text_bytes) :
    m_state {
        .m_text_ring = std::pmr::vector<char>(text_bytes, '\0', resource_p),
        .m_run_ring = std::pmr::vector<RunSlot>(max_runs, RunSlot {}, resource_p),
        .m_line_ring = std::pmr::vector<LineSlot>(max_lines, LineSlot {}, resource_p),
    }
{}

void StyledLineBuffer::appendText(std::string_view text, TextStyle style, StreamKind stream) noexcept
{
    if (text.empty()) { return; }
    const std::size_t max_chunk = std::max<std::size_t>(1u, m_state.m_text_ring.size() / 4u);
    for (std::size_t pos = 0; pos < text.size(); ) {
        const std::size_t chunk_len = std::min(text.size() - pos, max_chunk);
        append_chunk(m_state, text.substr(pos, chunk_len), style, stream);
        pos += chunk_len;
    }
}

void StyledLineBuffer::newline(StreamKind stream) noexcept
{
    if (not m_state.m_active_line_open) { (void)ensure_active_line(m_state, stream); }
    m_state.m_active_line_open = false;
    m_state.m_carriage_return_pending = false;
    ++m_state.m_revision;
}

void StyledLineBuffer::carriageReturn() noexcept
{
    if (m_state.m_active_line_open) { m_state.m_carriage_return_pending = true; }
}

void StyledLineBuffer::clearActiveLine() noexcept
{
    if (not m_state.m_active_line_open) { return; }
    reset_active_line_content(m_state);
    m_state.m_carriage_return_pending = false;
    ++m_state.m_revision;
}

void StyledLineBuffer::clear() noexcept
{
    m_state.m_text_head = 0;
    m_state.m_text_tail = 0;
    m_state.m_text_used = 0;
    m_state.m_run_head = 0;
    m_state.m_run_count = 0;
    m_state.m_line_head = 0;
    m_state.m_line_count = 0;
    m_state.m_active_line_open = false;
    m_state.m_carriage_return_pending = false;
    ++m_state.m_revision;
}

void StyledLineBuffer::visitLines(std::size_t start_index, std::size_t max_count, void * ctx, void(*fn)(void *, const StyledLine &)) const
{
    if (not fn or start_index >= m_state.m_line_count or max_count == 0u) { return; }
    const std::size_t end_index = std::min(m_state.m_line_count, start_index + max_count);
    const std::size_t line_cap = m_state.m_line_ring.size();
    std::array<StyledRun, 64> stack_runs {};
    std::vector<StyledRun> heap_runs;

    for (std::size_t i = start_index; i < end_index; ++i) {
        const LineSlot & slot = m_state.m_line_ring[ring_index(m_state.m_line_head, i, line_cap)];
        StyledRun * dst = stack_runs.data();
        if (slot.m_run_count > stack_runs.size()) {
            heap_runs.resize(slot.m_run_count);
            dst = heap_runs.data();
        }
        materialize_runs(m_state, slot, dst);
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
    if (index >= m_state.m_line_count) { return out; }
    const LineSlot & slot = m_state.m_line_ring[ring_index(m_state.m_line_head, index, m_state.m_line_ring.size())];
    const std::size_t run_cap = m_state.m_run_ring.size();
    std::size_t total_len = 0;
    for (std::size_t r = 0; r < slot.m_run_count; ++r) {
        total_len += m_state.m_run_ring[ring_index(slot.m_first_run, r, run_cap)].m_text_length;
    }
    out.reserve(total_len);
    for (std::size_t r = 0; r < slot.m_run_count; ++r) {
        const RunSlot & rs = m_state.m_run_ring[ring_index(slot.m_first_run, r, run_cap)];
        out.append(m_state.m_text_ring.data() + rs.m_text_offset, rs.m_text_length);
    }
    return out;
}

} // namespace lcf::console::details
