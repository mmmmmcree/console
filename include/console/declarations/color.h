#pragma once

#include <console/config/macros.h>
#include <console/declarations/enums.h>

#include <array>
#include <cstdint>
#include <optional>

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

[[nodiscard]] constexpr Rgb xterm_color_to_rgb(std::uint8_t index) noexcept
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

struct Color
{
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

} // namespace lcf::console
