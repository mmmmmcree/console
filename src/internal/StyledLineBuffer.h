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
        TextStyle m_style {};
    };

    struct LineSlot
    {
        std::uint64_t m_sequence = 0;
        StreamKind m_stream_kind = StreamKind::eStdout;
        std::uint32_t m_first_run = 0;
        std::uint32_t m_run_count = 0;
        std::uint32_t m_text_reserved = 0; // Includes padding when text wraps around the ring.
    };

    struct TextSpanAllocation
    {
        std::uint32_t m_offset = 0;
        std::uint32_t m_reserved = 0;
    };
public:
    [[nodiscard]] static StorageRequirements getStorageRequirements(StyledLineBufferSpec spec) noexcept
    {
        return container_overhead(3u) + storage_requirements_for<char>(spec.m_text_bytes) +
            storage_requirements_for<RunSlot>(spec.m_max_runs) +
            storage_requirements_for<LineSlot>(spec.m_max_lines);
    }
public:
    StyledLineBuffer(std::pmr::memory_resource & resource, StyledLineBufferSpec spec) :
        m_text_ring(spec.m_text_bytes, '\0', std::addressof(resource)),
        m_run_ring(spec.m_max_runs, RunSlot {}, std::addressof(resource)),
        m_line_ring(spec.m_max_lines, LineSlot {}, std::addressof(resource))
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
    [[nodiscard]] std::uint64_t getRevision() const noexcept { return m_revision; }
    [[nodiscard]] std::size_t getLineCount() const noexcept { return m_line_count; }
    [[nodiscard]] std::uint64_t getTotalLineCount() const noexcept { return m_total_lines; }
    void copySnapshot(SnapshotBuffers buffers) const;
    [[nodiscard]] std::optional<std::string> copyLineText(std::size_t index) const;
private:
    void resetCursors() noexcept;
    [[nodiscard]] LineSlot & activeLine() noexcept;
    void evictOldestLine() noexcept;
    void resetActiveLineContent() noexcept;
    [[nodiscard]] LineSlot & ensureActiveLine(StreamKind stream_kind) noexcept;
    [[nodiscard]] std::optional<TextSpanAllocation> reserveTextSpan(std::size_t length) noexcept;
    [[nodiscard]] bool tryExtendTrailingRun(LineSlot & active, std::string_view chunk, TextStyle style) noexcept;
    void ensureRunCapacity() noexcept;
    void appendChunk(std::string_view chunk, TextStyle style, StreamKind stream_kind) noexcept;
    [[nodiscard]] std::string_view copyRunText(const RunSlot & run_slot, std::pmr::vector<char> & text_out) const;
    [[nodiscard]] std::span<const StyledRun> copyLineRuns(const LineSlot & slot, SnapshotBuffers & buffers) const;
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

} // namespace lcf::console::details
