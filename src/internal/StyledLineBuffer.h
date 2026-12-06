#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include <cstddef>
#include <cstdint>
#include <memory_resource>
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

class StyledLineBuffer
{
public:
    static StorageRequirements storage_requirements(std::size_t max_lines, std::size_t max_runs, std::size_t text_bytes) noexcept;
public:
    StyledLineBuffer(std::pmr::memory_resource * resource_p, std::size_t max_lines, std::size_t max_runs, std::size_t text_bytes);
public:
    void appendText(std::string_view text, TextStyle style, StreamKind stream) noexcept;
    void newline(StreamKind stream) noexcept;
    void carriageReturn() noexcept;
    void clearActiveLine() noexcept;
    void clear() noexcept;

    std::uint64_t getRevision() const noexcept { return m_revision; }
    std::size_t getLineCount() const noexcept { return m_line_count; }
    std::uint64_t getTotalLineCount() const noexcept { return m_total_lines; }
    void visitLines(std::size_t start_index, std::size_t max_count, void * ctx, void(*fn)(void *, const StyledLine &)) const;
    std::string copyLineText(std::size_t index) const;
private:
    LineSlot & ensureActiveLine(StreamKind stream) noexcept;
    void evictOldestLine() noexcept;
    void resetActiveLineContent() noexcept;
    bool reserveTextSpan(std::size_t len, std::uint32_t & out_offset, std::uint32_t & out_reserved) noexcept;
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
