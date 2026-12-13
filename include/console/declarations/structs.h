#pragma once

#include <console/config/macros.h>
#include <console/declarations/enums.h>
#include <console/utils/enum_flags.h>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

LCF_CONSOLE_EXPORT
namespace lcf::console {

struct Rgb
{
    [[nodiscard]] constexpr std::uint8_t getR() const noexcept { return m_r; }
    [[nodiscard]] constexpr std::uint8_t getG() const noexcept { return m_g; }
    [[nodiscard]] constexpr std::uint8_t getB() const noexcept { return m_b; }
    [[nodiscard]] constexpr bool operator==(const Rgb &) const noexcept = default;

    std::uint8_t m_r = 0;
    std::uint8_t m_g = 0;
    std::uint8_t m_b = 0;
};

class Color
{
public:
    using value_t = std::variant<std::monostate, IndexedColor, Rgb>;

    static_assert(std::same_as<std::variant_alternative_t<std::to_underlying(ColorKind::eDefault), value_t>, std::monostate>);
    static_assert(std::same_as<std::variant_alternative_t<std::to_underlying(ColorKind::eIndexed), value_t>, IndexedColor>);
    static_assert(std::same_as<std::variant_alternative_t<std::to_underlying(ColorKind::eRgb), value_t>, Rgb>);
public:
    constexpr ~Color() noexcept = default;
    constexpr Color() noexcept = default;
    constexpr Color(const Color &) noexcept = default;
    constexpr Color(Color &&) noexcept = default;
    constexpr Color & operator=(const Color &) noexcept = default;
    constexpr Color & operator=(Color &&) noexcept = default;
    explicit constexpr Color(value_t value) noexcept : m_value(value) {}
    constexpr Color(IndexedColor index) noexcept : m_value(index) {}
    constexpr Color(Rgb rgb) noexcept : m_value(rgb) {}
    constexpr Color(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept : m_value(Rgb {r, g, b}) {}
public:
    [[nodiscard]] constexpr ColorKind getKind() const noexcept { return static_cast<ColorKind>(m_value.index()); }
    [[nodiscard]] constexpr value_t getValue() const noexcept { return m_value; }
    [[nodiscard]] constexpr bool isDefault() const noexcept { return std::holds_alternative<std::monostate>(m_value); }
    [[nodiscard]] constexpr bool isIndexed() const noexcept { return std::holds_alternative<IndexedColor>(m_value); }
    [[nodiscard]] constexpr bool isRgb() const noexcept { return std::holds_alternative<Rgb>(m_value); }
    [[nodiscard]] constexpr std::optional<std::uint8_t> getIndex() const noexcept
    {
        if (const auto * index_p = std::get_if<IndexedColor>(&m_value)) { return std::to_underlying(*index_p); }
        return std::nullopt;
    }
    [[nodiscard]] constexpr std::optional<Rgb> getRgb() const noexcept
    {
        if (const auto * rgb_p = std::get_if<Rgb>(&m_value)) { return *rgb_p; }
        return std::nullopt;
    }
    [[nodiscard]] constexpr bool operator==(const Color &) const noexcept = default;
private:
    value_t m_value {};
};

struct TextStyle
{
    [[nodiscard]] constexpr Color getForeground() const noexcept { return m_foreground; }
    [[nodiscard]] constexpr Color getBackground() const noexcept { return m_background; }
    [[nodiscard]] constexpr TextStyleFlags getFlags() const noexcept { return m_flags; }
    [[nodiscard]] constexpr bool isBold() const noexcept { return has_flags(m_flags, TextStyleFlags::eBold); }
    [[nodiscard]] constexpr bool isDim() const noexcept { return has_flags(m_flags, TextStyleFlags::eDim); }
    [[nodiscard]] constexpr bool isItalic() const noexcept { return has_flags(m_flags, TextStyleFlags::eItalic); }
    [[nodiscard]] constexpr bool isUnderlined() const noexcept { return has_flags(m_flags, TextStyleFlags::eUnderline); }
    [[nodiscard]] constexpr bool isInverse() const noexcept { return has_flags(m_flags, TextStyleFlags::eInverse); }
    [[nodiscard]] constexpr bool isStrikethrough() const noexcept { return has_flags(m_flags, TextStyleFlags::eStrikethrough); }
    [[nodiscard]] constexpr bool operator==(const TextStyle &) const noexcept = default;

    Color m_foreground {};
    Color m_background {};
    TextStyleFlags m_flags = TextStyleFlags::eNone;
};

struct StyledRun
{
    [[nodiscard]] constexpr std::string_view getText() const noexcept { return m_text; }
    [[nodiscard]] constexpr TextStyle getStyle() const noexcept { return m_style; }
    [[nodiscard]] constexpr bool operator==(const StyledRun &) const noexcept = default;

    std::string_view m_text {};
    TextStyle m_style {};
};

struct StyledLine
{
    [[nodiscard]] constexpr std::uint64_t getSequence() const noexcept { return m_sequence; }
    [[nodiscard]] constexpr StreamKind getStreamKind() const noexcept { return m_stream_kind; }
    [[nodiscard]] constexpr std::span<const StyledRun> getRuns() const noexcept { return m_runs; }

    std::uint64_t m_sequence = 0;
    StreamKind m_stream_kind = StreamKind::eStdout;
    std::span<const StyledRun> m_runs {};
};

struct InputState
{
    [[nodiscard]] constexpr std::string_view getPrompt() const noexcept { return m_prompt; }
    [[nodiscard]] constexpr std::string_view getText() const noexcept { return m_text; }
    [[nodiscard]] constexpr std::size_t getCursorByteOffset() const noexcept { return m_cursor_byte_offset; }
    [[nodiscard]] constexpr std::optional<std::size_t> getHistoryIndex() const noexcept { return m_history_index; }
    [[nodiscard]] constexpr bool operator==(const InputState &) const noexcept = default;

    std::string m_prompt {};
    std::string m_text {};
    std::size_t m_cursor_byte_offset = 0;
    std::optional<std::size_t> m_history_index {};
};

struct CompletionContext
{
    [[nodiscard]] constexpr std::string_view getInput() const noexcept { return m_input; }
    [[nodiscard]] constexpr std::size_t getCursorByteOffset() const noexcept { return m_cursor_byte_offset; }
    [[nodiscard]] constexpr bool operator==(const CompletionContext &) const noexcept = default;

    std::string_view m_input {};
    std::size_t m_cursor_byte_offset = 0;
};

struct CompletionCandidate
{
    [[nodiscard]] constexpr std::size_t getReplaceBegin() const noexcept { return m_replace_begin; }
    [[nodiscard]] constexpr std::size_t getReplaceEnd() const noexcept { return m_replace_end; }
    [[nodiscard]] constexpr std::string_view getInsertText() const noexcept { return m_insert_text; }
    [[nodiscard]] constexpr std::string_view getLabel() const noexcept
    {
        if (m_label.empty()) { return m_insert_text; }
        return m_label;
    }
    [[nodiscard]] constexpr std::string_view getDescription() const noexcept { return m_description; }
    [[nodiscard]] constexpr bool operator==(const CompletionCandidate &) const noexcept = default;

    std::size_t m_replace_begin = 0;
    std::size_t m_replace_end = 0;
    std::string m_insert_text {};
    std::string m_label {};
    std::string m_description {};
};

struct CompletionResult
{
    [[nodiscard]] constexpr std::string_view getInlineHint() const noexcept { return m_inline_hint; }
    [[nodiscard]] constexpr std::span<const CompletionCandidate> getCandidates() const noexcept { return m_candidates; }
    [[nodiscard]] constexpr bool isEmpty() const noexcept { return m_inline_hint.empty() and m_candidates.empty(); }
    [[nodiscard]] constexpr bool operator==(const CompletionResult &) const noexcept = default;

    std::string m_inline_hint {};
    std::vector<CompletionCandidate> m_candidates {};
};

struct ConsoleSnapshot
{
    [[nodiscard]] constexpr std::uint64_t getRevision() const noexcept { return m_revision; }
    [[nodiscard]] constexpr std::uint64_t getTotalLineCount() const noexcept { return m_total_line_count; }
    [[nodiscard]] constexpr std::size_t getLineCount() const noexcept { return m_line_count; }
    [[nodiscard]] constexpr std::size_t getHistoryCount() const noexcept { return m_history_count; }
    [[nodiscard]] constexpr std::size_t getPendingSubmittedLineCount() const noexcept { return m_pending_submitted_line_count; }
    [[nodiscard]] constexpr StandardStreamFlags getAttachedStandardStreams() const noexcept { return m_attached_streams; }
    [[nodiscard]] constexpr ConsoleFlags getFlags() const noexcept { return m_flags; }
    [[nodiscard]] constexpr bool isStopRequested() const noexcept { return m_stop_requested; }
    [[nodiscard]] constexpr bool operator==(const ConsoleSnapshot &) const noexcept = default;

    std::uint64_t m_revision = 0;
    std::uint64_t m_total_line_count = 0;
    std::size_t m_line_count = 0;
    std::size_t m_history_count = 0;
    std::size_t m_pending_submitted_line_count = 0;
    StandardStreamFlags m_attached_streams = StandardStreamFlags::eNone;
    ConsoleFlags m_flags = ConsoleFlags::eNone;
    bool m_stop_requested = false;
};

struct ReadBufferCapacity
{
    [[nodiscard]] constexpr std::size_t getMaxLines() const noexcept { return m_max_lines; }
    [[nodiscard]] constexpr std::size_t getMaxRuns() const noexcept { return m_max_runs; }
    [[nodiscard]] constexpr std::size_t getTextBufferBytes() const noexcept { return m_text_buffer_bytes; }
    [[nodiscard]] constexpr bool operator==(const ReadBufferCapacity &) const noexcept = default;

    std::size_t m_max_lines = 0;
    std::size_t m_max_runs = 0;
    std::size_t m_text_buffer_bytes = 0;
};

struct HistoryBufferCapacity
{
    [[nodiscard]] constexpr std::size_t getMaxEntries() const noexcept { return m_max_entries; }
    [[nodiscard]] constexpr std::size_t getTextBufferBytes() const noexcept { return m_text_buffer_bytes; }
    [[nodiscard]] constexpr bool operator==(const HistoryBufferCapacity &) const noexcept = default;

    std::size_t m_max_entries = 0;
    std::size_t m_text_buffer_bytes = 0;
};

struct StorageRequirements
{
    constexpr StorageRequirements & operator+=(StorageRequirements right) noexcept
    {
        if (right.m_size_bytes == 0u) { return *this; }
        const std::size_t alignment = std::max<std::size_t>(right.m_alignment, 1u);
        const std::size_t padding = (alignment - m_size_bytes % alignment) % alignment;
        const std::size_t available = SIZE_MAX - m_size_bytes;
        if (padding > available or right.m_size_bytes > available - padding) { m_size_bytes = SIZE_MAX; }
        else { m_size_bytes += padding + right.m_size_bytes; }
        m_alignment = std::max(m_alignment, alignment);
        return *this;
    }

    [[nodiscard]] constexpr std::size_t getSizeBytes() const noexcept { return m_size_bytes; }
    [[nodiscard]] constexpr std::size_t getAlignment() const noexcept { return m_alignment; }
    [[nodiscard]] constexpr bool isEmpty() const noexcept { return m_size_bytes == 0u; }
    [[nodiscard]] constexpr bool operator==(const StorageRequirements &) const noexcept = default;

    std::size_t m_size_bytes = 0;
    std::size_t m_alignment = 1;
};

} // namespace lcf::console
