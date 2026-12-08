#pragma once

#include <console/config/macros.h>
#include <console/declarations/enums.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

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

struct Color
{
    [[nodiscard]] static constexpr Color default_color() noexcept { return {}; }
    [[nodiscard]] static constexpr Color indexed(std::uint8_t index) noexcept { return {.m_kind = ColorKind::eIndexed, .m_index = index}; }
    [[nodiscard]] static constexpr Color rgb(Rgb value) noexcept { return {.m_kind = ColorKind::eRgb, .m_rgb = value}; }
    [[nodiscard]] static constexpr Color rgb(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept { return rgb({r, g, b}); }

    [[nodiscard]] static constexpr Rgb xterm_color_to_rgb(std::uint8_t index) noexcept
    {
        constexpr std::uint8_t k_ansi16_count = 16u;
        constexpr std::uint8_t k_grayscale_start = 232u;
        constexpr std::uint8_t k_grayscale_base = 8u;
        constexpr std::uint8_t k_grayscale_step = 10u;
        constexpr std::uint8_t k_cube_stride = 6u;
        constexpr std::uint8_t k_cube_plane = k_cube_stride * k_cube_stride;
        constexpr std::array<Rgb, k_ansi16_count> k_ansi16 {{
            {12, 12, 12}, {197, 15, 31}, {19, 161, 14}, {193, 156, 0},
            {0, 55, 218}, {136, 23, 152}, {58, 150, 221}, {204, 204, 204},
            {118, 118, 118}, {231, 72, 86}, {22, 198, 12}, {249, 241, 165},
            {59, 120, 255}, {180, 0, 158}, {97, 214, 214}, {242, 242, 242},
        }};
        if (index < k_ansi16_count) { return k_ansi16[index]; }
        if (index >= k_grayscale_start) {
            const auto gray = static_cast<std::uint8_t>(k_grayscale_base + (index - k_grayscale_start) * k_grayscale_step);
            return {gray, gray, gray};
        }
        constexpr std::array<std::uint8_t, k_cube_stride> k_cube {0u, 95u, 135u, 175u, 215u, 255u};
        const auto cube_index = static_cast<std::uint8_t>(index - k_ansi16_count);
        return {k_cube[cube_index / k_cube_plane], k_cube[(cube_index / k_cube_stride) % k_cube_stride], k_cube[cube_index % k_cube_stride]};
    }

    [[nodiscard]] constexpr ColorKind getKind() const noexcept { return m_kind; }
    [[nodiscard]] constexpr bool isDefault() const noexcept { return m_kind == ColorKind::eDefault; }
    [[nodiscard]] constexpr bool isIndexed() const noexcept { return m_kind == ColorKind::eIndexed; }
    [[nodiscard]] constexpr bool isRgb() const noexcept { return m_kind == ColorKind::eRgb; }
    [[nodiscard]] constexpr std::optional<std::uint8_t> getIndex() const noexcept
    { return this->isIndexed() ? std::optional<std::uint8_t> {m_index} : std::nullopt; }
    [[nodiscard]] constexpr std::optional<Rgb> getRgb() const noexcept
    { return this->isRgb() ? std::optional<Rgb> {m_rgb} : std::nullopt; }
    [[nodiscard]] constexpr std::optional<Rgb> toRgb() const noexcept
    {
        switch (m_kind) {
            case ColorKind::eIndexed: { return xterm_color_to_rgb(m_index); }
            case ColorKind::eRgb: { return m_rgb; }
            case ColorKind::eDefault: { return std::nullopt; }
        }
        return std::nullopt;
    }
    [[nodiscard]] constexpr Rgb resolveRgb(Rgb fallback) const noexcept { return this->toRgb().value_or(fallback); }
    [[nodiscard]] constexpr bool operator==(const Color & other) const noexcept
    {
        if (m_kind != other.m_kind) { return false; }
        switch (m_kind) {
            case ColorKind::eDefault: { return true; }
            case ColorKind::eIndexed: { return m_index == other.m_index; }
            case ColorKind::eRgb: { return m_rgb == other.m_rgb; }
        }
        return false;
    }

    ColorKind m_kind = ColorKind::eDefault;
    std::uint8_t m_index = 0;
    Rgb m_rgb {};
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
    [[nodiscard]] constexpr StreamKind getStream() const noexcept { return m_stream; }
    [[nodiscard]] constexpr std::span<const StyledRun> getRuns() const noexcept { return m_runs; }

    std::uint64_t m_sequence = 0;
    StreamKind m_stream = StreamKind::eStdout;
    std::span<const StyledRun> m_runs {};
};

struct InputState
{
    [[nodiscard]] constexpr std::string_view getText() const noexcept { return m_text; }
    [[nodiscard]] constexpr std::size_t getCursorByteOffset() const noexcept { return m_cursor_byte_offset; }
    [[nodiscard]] constexpr std::optional<std::size_t> getHistoryIndex() const noexcept { return m_history_index; }
    [[nodiscard]] constexpr bool operator==(const InputState &) const noexcept = default;

    std::string m_text {};
    std::size_t m_cursor_byte_offset = 0;
    std::optional<std::size_t> m_history_index {};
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
    [[nodiscard]] constexpr bool isStandardStreamsAttached() const noexcept { return m_attached_streams != StandardStreamFlags::eNone; }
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

struct StorageRequirements
{
    template <typename Value>
    [[nodiscard]] static constexpr StorageRequirements for_type(std::size_t count = 1) noexcept
    { return count ? StorageRequirements {sizeof(Value) * count, alignof(Value)} : StorageRequirements {}; }

    constexpr StorageRequirements & operator+=(StorageRequirements right) noexcept
    {
        if (right.m_size_bytes == 0u) { return *this; }
        const std::size_t alignment = std::max<std::size_t>(right.m_alignment, 1u);
        const std::size_t padding = (alignment - m_size_bytes % alignment) % alignment;
        m_size_bytes += padding + right.m_size_bytes;
        m_alignment = std::max(m_alignment, alignment);
        return *this;
    }

    [[nodiscard]] constexpr std::size_t getSizeInBytes() const noexcept { return m_size_bytes; }
    [[nodiscard]] constexpr std::size_t getAlignment() const noexcept { return m_alignment; }
    [[nodiscard]] constexpr bool isEmpty() const noexcept { return m_size_bytes == 0u; }
    [[nodiscard]] constexpr bool operator==(const StorageRequirements &) const noexcept = default;

    std::size_t m_size_bytes = 0;
    std::size_t m_alignment = 1;
};

[[nodiscard]] constexpr StorageRequirements operator+(StorageRequirements left, StorageRequirements right) noexcept { return left += right; }

class StepReport
{
public:
    ~StepReport() noexcept = default;
    StepReport() noexcept = default;
    StepReport(const StepReport &) noexcept = default;
    StepReport(StepReport &&) noexcept = default;
    StepReport & operator=(const StepReport &) noexcept = default;
    StepReport & operator=(StepReport &&) noexcept = default;
public:
    [[nodiscard]] static StepReport make_from_idle() noexcept { return {}; }
    [[nodiscard]] static StepReport make_from_succeeded(std::uint64_t count = 1) noexcept { return {StepStatus::eSucceeded, count, {}}; }
    [[nodiscard]] static StepReport make_from_stopped(std::uint64_t count = 0) noexcept { return {StepStatus::eStopped, count, {}}; }
    [[nodiscard]] static StepReport make_from_error_code(std::error_code ec, std::uint64_t count = 0) noexcept
    {
        if (ec) { return {StepStatus::eFailed, count, ec}; }
        return {count != 0u ? StepStatus::eSucceeded : StepStatus::eIdle, count, ec};
    }
public:
    [[nodiscard]] StepStatus getStatus() const noexcept { return m_status; }
    [[nodiscard]] bool isIdle() const noexcept { return m_status == StepStatus::eIdle; }
    [[nodiscard]] bool isSucceeded() const noexcept { return m_status == StepStatus::eSucceeded; }
    [[nodiscard]] bool isStopped() const noexcept { return m_status == StepStatus::eStopped; }
    [[nodiscard]] bool isFailed() const noexcept { return m_status == StepStatus::eFailed; }
    [[nodiscard]] std::uint64_t getCount() const noexcept { return m_count; }
    [[nodiscard]] std::error_code getErrorCode() const noexcept { return m_error_code; }
    [[nodiscard]] bool operator==(const StepReport &) const noexcept = default;
private:
    StepReport(StepStatus status, std::uint64_t count, std::error_code ec) noexcept :
        m_status(status), m_count(count), m_error_code(ec) {}
private:
    StepStatus m_status = StepStatus::eIdle;
    std::uint64_t m_count = 0;
    std::error_code m_error_code {};
};

} // namespace lcf::console
