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

class StyledLineBuffer
{
    static constexpr std::size_t k_max_chunk_divisor = 4u;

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

    struct TextSpanAllocation
    {
        std::uint32_t m_offset = 0;
        std::uint32_t m_reserved = 0;
    };
public:
    [[nodiscard]] static StorageRequirements storage_requirements(StyledLineBufferSpec spec) noexcept
    {
        return StorageRequirements::for_type<char>(spec.m_text_bytes) +
            StorageRequirements::for_type<RunSlot>(spec.m_max_runs) +
            StorageRequirements::for_type<LineSlot>(spec.m_max_lines);
    }
public:
    StyledLineBuffer(std::pmr::memory_resource & resource, StyledLineBufferSpec spec) :
        m_text_ring(spec.m_text_bytes, '\0', std::addressof(resource)),
        m_run_ring(spec.m_max_runs, RunSlot {}, std::addressof(resource)),
        m_line_ring(spec.m_max_lines, LineSlot {}, std::addressof(resource))
    {}
public:
    void appendText(std::string_view text, TextStyle style, StreamKind stream) noexcept
    {
        if (text.empty()) { return; }
        const std::size_t max_chunk = std::max<std::size_t>(1u, m_text_ring.size() / k_max_chunk_divisor);
        while (not text.empty()) {
            const std::size_t chunk_length = std::min(text.size(), max_chunk);
            this->appendChunk(text.substr(0u, chunk_length), style, stream);
            text.remove_prefix(chunk_length);
        }
    }
    void newline(StreamKind stream) noexcept
    {
        if (not m_active_line_open) { (void)this->ensureActiveLine(stream); }
        m_active_line_open = false;
        m_carriage_return_pending = false;
        ++m_revision;
    }
    void carriageReturn() noexcept
    {
        if (m_active_line_open) { m_carriage_return_pending = true; }
    }
    void clearActiveLine() noexcept
    {
        if (not m_active_line_open) { return; }
        this->resetActiveLineContent();
        m_carriage_return_pending = false;
        ++m_revision;
    }
    void clear() noexcept
    {
        this->resetCursors();
        ++m_revision;
    }
    [[nodiscard]] std::uint64_t getRevision() const noexcept { return m_revision; }
    [[nodiscard]] std::size_t getLineCount() const noexcept { return m_line_count; }
    [[nodiscard]] std::uint64_t getTotalLineCount() const noexcept { return m_total_lines; }
    inline void copySnapshot(SnapshotBuffers buffers) const;
    [[nodiscard]] inline std::optional<std::string> copyLineText(std::size_t index) const;
private:
    [[nodiscard]] static constexpr std::size_t ring_index(std::size_t base, std::size_t offset, std::size_t capacity) noexcept
    {
        return (base + offset) % capacity;
    }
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
    [[nodiscard]] auto lineSlotsView() const noexcept
    {
        const std::size_t line_head = m_line_head;
        const std::size_t line_capacity = m_line_ring.size();
        const LineSlot * line_data = m_line_ring.data();
        return std::views::iota(std::size_t {0u}, m_line_count) |
            std::views::transform([line_data, line_head, line_capacity](std::size_t offset) noexcept -> const LineSlot & {
                return line_data[ring_index(line_head, offset, line_capacity)];
            });
    }
    [[nodiscard]] auto lineRunsView(const LineSlot & slot) const noexcept
    {
        const std::size_t first_run = slot.m_first_run;
        const std::size_t run_capacity = m_run_ring.size();
        const RunSlot * run_data = m_run_ring.data();
        return std::views::iota(std::size_t {0u}, static_cast<std::size_t>(slot.m_run_count)) |
            std::views::transform([run_data, first_run, run_capacity](std::size_t offset) noexcept -> const RunSlot & {
                return run_data[ring_index(first_run, offset, run_capacity)];
            });
    }
    [[nodiscard]] LineSlot & activeLine() noexcept
    {
        return m_line_ring[ring_index(m_line_head, m_line_count - 1u, m_line_ring.size())];
    }
    void evictOldestLine() noexcept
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
    void resetActiveLineContent() noexcept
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
    [[nodiscard]] LineSlot * tryReuseActiveLine(StreamKind stream) noexcept
    {
        if (not m_active_line_open or m_line_count == 0u) { return nullptr; }
        LineSlot & active = this->activeLine();
        if (active.m_run_count == 0u or active.m_stream == stream) {
            active.m_stream = stream;
            return &active;
        }
        m_active_line_open = false;
        m_carriage_return_pending = false;
        return nullptr;
    }
    [[nodiscard]] LineSlot & ensureActiveLine(StreamKind stream) noexcept
    {
        if (LineSlot * reused = this->tryReuseActiveLine(stream)) { return *reused; }
        if (m_line_count == m_line_ring.size()) { this->evictOldestLine(); }
        const std::size_t line_index = ring_index(m_line_head, m_line_count, m_line_ring.size());
        const std::size_t next_run = ring_index(m_run_head, m_run_count, m_run_ring.size());
        m_line_ring[line_index] = LineSlot {
            .m_sequence = m_total_lines++,
            .m_stream = stream,
            .m_first_run = static_cast<std::uint32_t>(next_run),
            .m_run_count = 0u,
            .m_text_reserved = 0u,
        };
        ++m_line_count;
        ++m_revision;
        m_active_line_open = true;
        m_carriage_return_pending = false;
        return m_line_ring[line_index];
    }
    [[nodiscard]] std::optional<TextSpanAllocation> reserveTextSpan(std::size_t length) noexcept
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
    [[nodiscard]] bool tryExtendTrailingRun(LineSlot & active, std::string_view chunk, TextStyle style) noexcept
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
        last_run.m_text_reserved += delta;
        active.m_text_reserved += delta;
        ++m_revision;
        return true;
    }
    void ensureRunCapacity() noexcept
    {
        while (m_run_count >= m_run_ring.size() and m_line_count > 1u) { this->evictOldestLine(); }
        if (m_run_count >= m_run_ring.size()) { this->resetActiveLineContent(); }
    }
    void appendChunk(std::string_view chunk, TextStyle style, StreamKind stream) noexcept
    {
        LineSlot & active = this->ensureActiveLine(stream);
        if (m_carriage_return_pending) {
            this->resetActiveLineContent();
            m_carriage_return_pending = false;
        }
        if (this->tryExtendTrailingRun(active, chunk, style)) { return; }
        this->ensureRunCapacity();
        const std::optional<TextSpanAllocation> span = this->reserveTextSpan(chunk.size());
        if (not span.has_value()) { return; }
        LineSlot & current = this->activeLine();
        std::memcpy(m_text_ring.data() + span->m_offset, chunk.data(), chunk.size());
        const std::size_t run_index = ring_index(m_run_head, m_run_count, m_run_ring.size());
        m_run_ring[run_index] = RunSlot {
            .m_text_offset = span->m_offset,
            .m_text_length = static_cast<std::uint32_t>(chunk.size()),
            .m_text_reserved = span->m_reserved,
            .m_style = style,
        };
        ++m_run_count;
        ++current.m_run_count;
        current.m_text_reserved += span->m_reserved;
        ++m_revision;
    }
    [[nodiscard]] std::string_view copyRunText(const RunSlot & run_slot, std::pmr::vector<char> & text_out) const
    {
        if (run_slot.m_text_length == 0u) { return {}; }
        const std::size_t text_offset = text_out.size();
        text_out.resize(text_offset + run_slot.m_text_length);
        std::memcpy(text_out.data() + text_offset, m_text_ring.data() + run_slot.m_text_offset, run_slot.m_text_length);
        return {text_out.data() + text_offset, run_slot.m_text_length};
    }
    [[nodiscard]] std::span<const StyledRun> copyLineRuns(const LineSlot & slot, SnapshotBuffers & buffers) const
    {
        const std::size_t first_run = buffers.m_runs.size();
        for (const RunSlot & run_slot : this->lineRunsView(slot)) {
            const std::string_view text_sv = this->copyRunText(run_slot, buffers.m_text);
            buffers.m_runs.push_back(StyledRun {.m_text = text_sv, .m_style = run_slot.m_style});
        }
        if (slot.m_run_count == 0u) { return {}; }
        return {buffers.m_runs.data() + first_run, slot.m_run_count};
    }
private:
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

inline void StyledLineBuffer::copySnapshot(SnapshotBuffers buffers) const
{
    buffers.m_text.clear();
    buffers.m_runs.clear();
    buffers.m_lines.clear();
    if (m_line_count == 0u) { return; }
    buffers.m_text.reserve(m_text_used);
    buffers.m_runs.reserve(m_run_count);
    buffers.m_lines.reserve(m_line_count);
    for (const LineSlot & slot : this->lineSlotsView()) {
        const std::span<const StyledRun> line_runs = this->copyLineRuns(slot, buffers);
        buffers.m_lines.push_back(StyledLine {
            .m_sequence = slot.m_sequence,
            .m_stream = slot.m_stream,
            .m_runs = line_runs,
        });
    }
}

inline std::optional<std::string> StyledLineBuffer::copyLineText(std::size_t index) const
{
    if (index >= m_line_count) { return std::nullopt; }
    const LineSlot & slot = m_line_ring[ring_index(m_line_head, index, m_line_ring.size())];
    const auto runs = this->lineRunsView(slot);
    const std::size_t total_length = std::ranges::fold_left(runs, std::size_t {0u},
        [](std::size_t acc, const RunSlot & run_slot) noexcept { return acc + run_slot.m_text_length; });
    std::string out;
    out.reserve(total_length);
    for (const RunSlot & run_slot : runs) {
        out.append(m_text_ring.data() + run_slot.m_text_offset, run_slot.m_text_length);
    }
    return out;
}

} // namespace lcf::console::details
