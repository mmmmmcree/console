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
    constexpr std::uint8_t getR() const noexcept { return m_r; }
    constexpr std::uint8_t getG() const noexcept { return m_g; }
    constexpr std::uint8_t getB() const noexcept { return m_b; }
    constexpr bool operator==(const Rgb &) const noexcept = default;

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
    constexpr ColorKind getKind() const noexcept { return static_cast<ColorKind>(m_value.index()); }
    constexpr value_t getValue() const noexcept { return m_value; }
    constexpr bool isDefault() const noexcept { return std::holds_alternative<std::monostate>(m_value); }
    constexpr bool isIndexed() const noexcept { return std::holds_alternative<IndexedColor>(m_value); }
    constexpr bool isRgb() const noexcept { return std::holds_alternative<Rgb>(m_value); }
    constexpr std::optional<std::uint8_t> getIndex() const noexcept
    {
        if (const auto * index_p = std::get_if<IndexedColor>(&m_value)) { return std::to_underlying(*index_p); }
        return std::nullopt;
    }
    constexpr std::optional<Rgb> getRgb() const noexcept
    {
        if (const auto * rgb_p = std::get_if<Rgb>(&m_value)) { return *rgb_p; }
        return std::nullopt;
    }
    constexpr bool operator==(const Color &) const noexcept = default;
private:
    value_t m_value {};
};

struct TextStyle
{
    constexpr Color getForeground() const noexcept { return m_foreground; }
    constexpr Color getBackground() const noexcept { return m_background; }
    constexpr TextStyleFlags getFlags() const noexcept { return m_flags; }
    constexpr bool isBold() const noexcept { return has_flags(m_flags, TextStyleFlags::eBold); }
    constexpr bool isDim() const noexcept { return has_flags(m_flags, TextStyleFlags::eDim); }
    constexpr bool isItalic() const noexcept { return has_flags(m_flags, TextStyleFlags::eItalic); }
    constexpr bool isUnderlined() const noexcept { return has_flags(m_flags, TextStyleFlags::eUnderline); }
    constexpr bool isInverse() const noexcept { return has_flags(m_flags, TextStyleFlags::eInverse); }
    constexpr bool isStrikethrough() const noexcept { return has_flags(m_flags, TextStyleFlags::eStrikethrough); }
    constexpr bool operator==(const TextStyle &) const noexcept = default;

    Color m_foreground {};
    Color m_background {};
    TextStyleFlags m_flags = TextStyleFlags::eNone;
};

struct TextSegment
{
    constexpr std::string_view getText() const noexcept { return m_text; }
    constexpr TextStyle getStyle() const noexcept { return m_style; }
    constexpr bool operator==(const TextSegment &) const noexcept = default;

    std::string_view m_text {};
    TextStyle m_style {};
};

struct StyledLine
{
    constexpr std::uint64_t getSequence() const noexcept { return m_sequence; }
    constexpr StreamKind getStreamKind() const noexcept { return m_stream_kind; }
    constexpr std::span<const TextSegment> getSegments() const noexcept { return m_segments; }

    std::uint64_t m_sequence = 0;
    StreamKind m_stream_kind = StreamKind::eStdout;
    std::span<const TextSegment> m_segments {};
};

struct InputState
{
    constexpr std::string_view getPrompt() const noexcept { return m_prompt; }
    constexpr std::string_view getText() const noexcept { return m_text; }
    constexpr std::size_t getCursorByteOffset() const noexcept { return m_cursor_byte_offset; }
    constexpr std::optional<std::size_t> getHistoryIndex() const noexcept { return m_history_index; }
    constexpr bool operator==(const InputState &) const noexcept = default;

    std::string m_prompt {};
    std::string m_text {};
    std::size_t m_cursor_byte_offset = 0;
    std::optional<std::size_t> m_history_index {};
};

struct CompletionContext
{
    constexpr std::string_view getInput() const noexcept { return m_input; }
    constexpr std::size_t getCursorByteOffset() const noexcept { return m_cursor_byte_offset; }
    constexpr bool operator==(const CompletionContext &) const noexcept = default;

    std::string_view m_input {};
    std::size_t m_cursor_byte_offset = 0;
};

struct CompletionCandidate
{
    constexpr std::size_t getReplaceBegin() const noexcept { return m_replace_begin; }
    constexpr std::size_t getReplaceEnd() const noexcept { return m_replace_end; }
    constexpr std::string_view getInsertText() const noexcept { return m_insert_text; }
    constexpr std::string_view getLabel() const noexcept
    {
        if (m_label.empty()) { return m_insert_text; }
        return m_label;
    }
    constexpr std::string_view getDescription() const noexcept { return m_description; }
    constexpr bool operator==(const CompletionCandidate &) const noexcept = default;

    std::size_t m_replace_begin = 0;
    std::size_t m_replace_end = 0;
    std::string m_insert_text {};
    std::string m_label {};
    std::string m_description {};
};

struct CompletionResult
{
    constexpr std::string_view getInlineHint() const noexcept { return m_inline_hint; }
    constexpr std::span<const CompletionCandidate> getCandidates() const noexcept { return m_candidates; }
    constexpr bool isEmpty() const noexcept { return m_inline_hint.empty() and m_candidates.empty(); }
    constexpr bool operator==(const CompletionResult &) const noexcept = default;

    std::string m_inline_hint {};
    std::vector<CompletionCandidate> m_candidates {};
};

struct ConsoleSnapshot
{
    constexpr std::uint64_t getRevision() const noexcept { return m_revision; }
    constexpr std::uint64_t getTotalLineCount() const noexcept { return m_total_line_count; }
    constexpr std::size_t getLineCount() const noexcept { return m_line_count; }
    constexpr std::size_t getHistoryCount() const noexcept { return m_history_count; }
    constexpr std::size_t getPendingSubmittedLineCount() const noexcept { return m_pending_submitted_line_count; }
    constexpr StandardStreamFlags getAttachedStandardStreams() const noexcept { return m_attached_streams; }
    constexpr ConsoleFlags getFlags() const noexcept { return m_flags; }
    constexpr bool isStopRequested() const noexcept { return m_stop_requested; }
    constexpr bool operator==(const ConsoleSnapshot &) const noexcept = default;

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
    constexpr std::size_t getMaxLines() const noexcept { return m_max_lines; }
    constexpr std::size_t getMaxSegments() const noexcept { return m_max_segments; }
    constexpr std::size_t getTextBufferBytes() const noexcept { return m_text_buffer_bytes; }
    constexpr bool operator==(const ReadBufferCapacity &) const noexcept = default;

    std::size_t m_max_lines = 0;
    std::size_t m_max_segments = 0;
    std::size_t m_text_buffer_bytes = 0;
};

struct HistoryBufferCapacity
{
    constexpr std::size_t getMaxEntries() const noexcept { return m_max_entries; }
    constexpr std::size_t getTextBufferBytes() const noexcept { return m_text_buffer_bytes; }
    constexpr bool operator==(const HistoryBufferCapacity &) const noexcept = default;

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

    constexpr std::size_t getSizeBytes() const noexcept { return m_size_bytes; }
    constexpr std::size_t getAlignment() const noexcept { return m_alignment; }
    constexpr bool isEmpty() const noexcept { return m_size_bytes == 0u; }
    constexpr bool operator==(const StorageRequirements &) const noexcept = default;

    std::size_t m_size_bytes = 0;
    std::size_t m_alignment = 1;
};

} // namespace lcf::console
