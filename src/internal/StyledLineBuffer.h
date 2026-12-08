#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <memory_resource>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lcf::console::details {

struct RunSlot
{
    std::uint32_t m_text_offset = 0;
    std::uint32_t m_text_length = 0;
    std::uint32_t m_text_reserved = 0; // Includes any wrap-around padding gap before m_text_offset.
    TextStyle m_style {};
};

struct LineSlot
{
    std::uint64_t m_sequence = 0;
    StreamKind m_stream = StreamKind::eStdout;
    std::uint32_t m_first_run = 0;
    std::uint32_t m_run_count = 0;
    std::uint32_t m_text_reserved = 0;
};

struct StyledLineBufferSpec
{
    std::size_t m_max_lines = 0;
    std::size_t m_max_runs = 0;
    std::size_t m_text_bytes = 0;
};

struct SnapshotBuffers
{
    std::pmr::vector<char> & m_text;
    std::pmr::vector<StyledRun> & m_runs;
    std::pmr::vector<StyledLine> & m_lines;
};

struct StyledLineRingState
{
    void resetCursors() noexcept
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

    std::pmr::vector<char> m_text_ring;
    std::pmr::vector<RunSlot> m_run_ring;
    std::pmr::vector<LineSlot> m_line_ring;
    std::size_t m_text_head = 0;
    std::size_t m_text_tail = 0;
    std::size_t m_text_used = 0;
    std::size_t m_run_head = 0;
    std::size_t m_run_count = 0;
    std::size_t m_line_head = 0;
    std::size_t m_line_count = 0;
    std::uint64_t m_total_lines = 0;
    std::uint64_t m_revision = 0;
    bool m_active_line_open = false;
    bool m_carriage_return_pending = false;
};

namespace line_buffer_details {

constexpr std::size_t k_max_chunk_divisor = 4u;

struct TextSpanAllocation
{
    std::uint32_t m_offset = 0;
    std::uint32_t m_reserved = 0;
};

constexpr std::size_t ring_index(std::size_t base, std::size_t offset, std::size_t capacity) noexcept
{
    return (base + offset) % capacity;
}

inline auto line_slots_view(const StyledLineRingState & state) noexcept
{
    const std::size_t line_head = state.m_line_head;
    const std::size_t line_capacity = state.m_line_ring.size();
    const LineSlot * line_data = state.m_line_ring.data();
    return std::views::iota(std::size_t {0u}, state.m_line_count) |
        std::views::transform([line_data, line_head, line_capacity](std::size_t offset) noexcept -> const LineSlot & {
            return line_data[ring_index(line_head, offset, line_capacity)];
        });
}

inline auto line_runs_view(const StyledLineRingState & state, const LineSlot & slot) noexcept
{
    const std::size_t first_run = slot.m_first_run;
    const std::size_t run_capacity = state.m_run_ring.size();
    const RunSlot * run_data = state.m_run_ring.data();
    return std::views::iota(std::size_t {0u}, static_cast<std::size_t>(slot.m_run_count)) |
        std::views::transform([run_data, first_run, run_capacity](std::size_t offset) noexcept -> const RunSlot & {
            return run_data[ring_index(first_run, offset, run_capacity)];
        });
}

inline LineSlot & active_line(StyledLineRingState & state) noexcept
{
    return state.m_line_ring[ring_index(state.m_line_head, state.m_line_count - 1u, state.m_line_ring.size())];
}

inline void evict_oldest_line(StyledLineRingState & state) noexcept
{
    if (state.m_line_count == 0u) { return; }
    const LineSlot & oldest = state.m_line_ring[state.m_line_head];
    state.m_text_head = ring_index(state.m_text_head, oldest.m_text_reserved, state.m_text_ring.size());
    state.m_text_used -= oldest.m_text_reserved;
    state.m_run_head = ring_index(state.m_run_head, oldest.m_run_count, state.m_run_ring.size());
    state.m_run_count -= oldest.m_run_count;
    state.m_line_head = ring_index(state.m_line_head, 1u, state.m_line_ring.size());
    --state.m_line_count;
    if (state.m_line_count == 0u) { state.resetCursors(); }
}

inline void reset_active_line_content(StyledLineRingState & state) noexcept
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

inline LineSlot * try_reuse_active_line(StyledLineRingState & state, StreamKind stream) noexcept
{
    if (not state.m_active_line_open or state.m_line_count == 0u) { return nullptr; }
    LineSlot & active = active_line(state);
    if (active.m_run_count == 0u or active.m_stream == stream) {
        active.m_stream = stream;
        return &active;
    }
    state.m_active_line_open = false;
    state.m_carriage_return_pending = false;
    return nullptr;
}

inline LineSlot & ensure_active_line(StyledLineRingState & state, StreamKind stream) noexcept
{
    if (LineSlot * reused = try_reuse_active_line(state, stream)) { return *reused; }
    if (state.m_line_count == state.m_line_ring.size()) { evict_oldest_line(state); }
    const std::size_t line_index = ring_index(state.m_line_head, state.m_line_count, state.m_line_ring.size());
    const std::size_t next_run = ring_index(state.m_run_head, state.m_run_count, state.m_run_ring.size());
    state.m_line_ring[line_index] = LineSlot {
        .m_sequence = state.m_total_lines++,
        .m_stream = stream,
        .m_first_run = static_cast<std::uint32_t>(next_run),
        .m_run_count = 0u,
        .m_text_reserved = 0u,
    };
    ++state.m_line_count;
    ++state.m_revision;
    state.m_active_line_open = true;
    state.m_carriage_return_pending = false;
    return state.m_line_ring[line_index];
}

inline std::optional<TextSpanAllocation> reserve_text_span(StyledLineRingState & state, std::size_t length) noexcept
{
    const std::size_t text_capacity = state.m_text_ring.size();
    if (length == 0u or length > text_capacity) { return std::nullopt; }

    while (true) {
        const bool wraps = state.m_text_tail + length > text_capacity;
        const std::size_t offset = wraps ? 0u : state.m_text_tail;
        const std::size_t gap = wraps ? (text_capacity - state.m_text_tail) : 0u;
        const std::size_t needed = gap + length;
        if (state.m_text_used + needed <= text_capacity) {
            state.m_text_tail = (offset + length) % text_capacity;
            state.m_text_used += needed;
            return TextSpanAllocation {
                .m_offset = static_cast<std::uint32_t>(offset),
                .m_reserved = static_cast<std::uint32_t>(needed),
            };
        }
        if (state.m_line_count > 1u) { evict_oldest_line(state); continue; }
        reset_active_line_content(state);
        if (state.m_text_used == 0u) {
            state.m_text_head = 0u;
            state.m_text_tail = 0u;
        }
        if (state.m_text_used + length > text_capacity) { return std::nullopt; }
    }
}

inline bool try_extend_trailing_run(StyledLineRingState & state, LineSlot & active, std::string_view chunk, TextStyle style) noexcept
{
    if (active.m_run_count == 0u) { return false; }
    const std::size_t text_capacity = state.m_text_ring.size();
    const std::size_t last_run_index = ring_index(active.m_first_run, active.m_run_count - 1u, state.m_run_ring.size());
    RunSlot & last_run = state.m_run_ring[last_run_index];
    const std::size_t run_end = static_cast<std::size_t>(last_run.m_text_offset) + last_run.m_text_length;
    if (last_run.m_style != style or run_end != state.m_text_tail or state.m_text_tail + chunk.size() > text_capacity) { return false; }
    while (state.m_text_used + chunk.size() > text_capacity and state.m_line_count > 1u) { evict_oldest_line(state); }
    if (state.m_text_used + chunk.size() > text_capacity) { return false; }
    std::memcpy(state.m_text_ring.data() + state.m_text_tail, chunk.data(), chunk.size());
    state.m_text_tail = ring_index(state.m_text_tail, chunk.size(), text_capacity);
    state.m_text_used += chunk.size();
    const auto delta = static_cast<std::uint32_t>(chunk.size());
    last_run.m_text_length += delta;
    last_run.m_text_reserved += delta;
    active.m_text_reserved += delta;
    ++state.m_revision;
    return true;
}

inline void ensure_run_capacity(StyledLineRingState & state) noexcept
{
    while (state.m_run_count >= state.m_run_ring.size() and state.m_line_count > 1u) { evict_oldest_line(state); }
    if (state.m_run_count >= state.m_run_ring.size()) { reset_active_line_content(state); }
}

inline void append_chunk(StyledLineRingState & state, std::string_view chunk, TextStyle style, StreamKind stream) noexcept
{
    LineSlot & active = ensure_active_line(state, stream);
    if (state.m_carriage_return_pending) {
        reset_active_line_content(state);
        state.m_carriage_return_pending = false;
    }
    if (try_extend_trailing_run(state, active, chunk, style)) { return; }
    ensure_run_capacity(state);
    const std::optional<TextSpanAllocation> span = reserve_text_span(state, chunk.size());
    if (not span.has_value()) { return; }
    LineSlot & current = active_line(state);
    std::memcpy(state.m_text_ring.data() + span->m_offset, chunk.data(), chunk.size());
    const std::size_t run_index = ring_index(state.m_run_head, state.m_run_count, state.m_run_ring.size());
    state.m_run_ring[run_index] = RunSlot {
        .m_text_offset = span->m_offset,
        .m_text_length = static_cast<std::uint32_t>(chunk.size()),
        .m_text_reserved = span->m_reserved,
        .m_style = style,
    };
    ++state.m_run_count;
    ++current.m_run_count;
    current.m_text_reserved += span->m_reserved;
    ++state.m_revision;
}

inline std::string_view copy_run_text(const StyledLineRingState & state, const RunSlot & run_slot, std::pmr::vector<char> & text_out)
{
    if (run_slot.m_text_length == 0u) { return {}; }
    const std::size_t text_offset = text_out.size();
    text_out.resize(text_offset + run_slot.m_text_length);
    std::memcpy(text_out.data() + text_offset, state.m_text_ring.data() + run_slot.m_text_offset, run_slot.m_text_length);
    return {text_out.data() + text_offset, run_slot.m_text_length};
}

inline std::span<const StyledRun> copy_line_runs(
    const StyledLineRingState & state, const LineSlot & slot, SnapshotBuffers & buffers)
{
    const std::size_t first_run = buffers.m_runs.size();
    for (const RunSlot & run_slot : line_runs_view(state, slot)) {
        const std::string_view text_sv = copy_run_text(state, run_slot, buffers.m_text);
        buffers.m_runs.push_back(StyledRun {.m_text = text_sv, .m_style = run_slot.m_style});
    }
    if (slot.m_run_count == 0u) { return {}; }
    return {buffers.m_runs.data() + first_run, slot.m_run_count};
}

} // namespace line_buffer_details

class StyledLineBuffer
{
public:
    [[nodiscard]] static StorageRequirements storage_requirements(StyledLineBufferSpec spec) noexcept
    {
        return StorageRequirements::for_type<char>(spec.m_text_bytes) +
            StorageRequirements::for_type<RunSlot>(spec.m_max_runs) +
            StorageRequirements::for_type<LineSlot>(spec.m_max_lines);
    }
public:
    StyledLineBuffer(std::pmr::memory_resource & resource, StyledLineBufferSpec spec) :
        m_state {
            .m_text_ring = std::pmr::vector<char>(spec.m_text_bytes, '\0', std::addressof(resource)),
            .m_run_ring = std::pmr::vector<RunSlot>(spec.m_max_runs, RunSlot {}, std::addressof(resource)),
            .m_line_ring = std::pmr::vector<LineSlot>(spec.m_max_lines, LineSlot {}, std::addressof(resource)),
        }
    {}
public:
    void appendText(std::string_view text, TextStyle style, StreamKind stream) noexcept
    {
        if (text.empty()) { return; }
        const std::size_t max_chunk = std::max<std::size_t>(1u, m_state.m_text_ring.size() / line_buffer_details::k_max_chunk_divisor);
        while (not text.empty()) {
            const std::size_t chunk_length = std::min(text.size(), max_chunk);
            line_buffer_details::append_chunk(m_state, text.substr(0u, chunk_length), style, stream);
            text.remove_prefix(chunk_length);
        }
    }
    void newline(StreamKind stream) noexcept
    {
        if (not m_state.m_active_line_open) { (void)line_buffer_details::ensure_active_line(m_state, stream); }
        m_state.m_active_line_open = false;
        m_state.m_carriage_return_pending = false;
        ++m_state.m_revision;
    }
    void carriageReturn() noexcept
    {
        if (m_state.m_active_line_open) { m_state.m_carriage_return_pending = true; }
    }
    void clearActiveLine() noexcept
    {
        if (not m_state.m_active_line_open) { return; }
        line_buffer_details::reset_active_line_content(m_state);
        m_state.m_carriage_return_pending = false;
        ++m_state.m_revision;
    }
    void clear() noexcept
    {
        m_state.resetCursors();
        ++m_state.m_revision;
    }
    [[nodiscard]] std::uint64_t getRevision() const noexcept { return m_state.m_revision; }
    [[nodiscard]] std::size_t getLineCount() const noexcept { return m_state.m_line_count; }
    [[nodiscard]] std::uint64_t getTotalLineCount() const noexcept { return m_state.m_total_lines; }
    void copySnapshot(SnapshotBuffers buffers) const
    {
        buffers.m_text.clear();
        buffers.m_runs.clear();
        buffers.m_lines.clear();
        if (m_state.m_line_count == 0u) { return; }
        buffers.m_text.reserve(m_state.m_text_used);
        buffers.m_runs.reserve(m_state.m_run_count);
        buffers.m_lines.reserve(m_state.m_line_count);
        for (const LineSlot & slot : line_buffer_details::line_slots_view(m_state)) {
            const std::span<const StyledRun> line_runs = line_buffer_details::copy_line_runs(m_state, slot, buffers);
            buffers.m_lines.push_back(StyledLine {
                .m_sequence = slot.m_sequence,
                .m_stream = slot.m_stream,
                .m_runs = line_runs,
            });
        }
    }
    [[nodiscard]] std::optional<std::string> copyLineText(std::size_t index) const
    {
        if (index >= m_state.m_line_count) { return std::nullopt; }
        const LineSlot & slot = m_state.m_line_ring[line_buffer_details::ring_index(m_state.m_line_head, index, m_state.m_line_ring.size())];
        const auto runs = line_buffer_details::line_runs_view(m_state, slot);
        const std::size_t total_length = std::ranges::fold_left(runs, std::size_t {0u},
            [](std::size_t acc, const RunSlot & run_slot) noexcept { return acc + run_slot.m_text_length; });
        std::string out;
        out.reserve(total_length);
        for (const RunSlot & run_slot : runs) {
            out.append(m_state.m_text_ring.data() + run_slot.m_text_offset, run_slot.m_text_length);
        }
        return out;
    }
private:
    StyledLineRingState m_state;
};

} // namespace lcf::console::details
