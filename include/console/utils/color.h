#pragma once

#include <console/config/macros.h>
#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include <array>
#include <cstdint>
#include <optional>

LCF_CONSOLE_EXPORT
namespace lcf::console {

[[nodiscard]] constexpr Color make_indexed_color(std::uint8_t index) noexcept { return {.m_kind = ColorKind::eIndexed, .m_index = index}; }
[[nodiscard]] constexpr Color make_rgb_color(Rgb value) noexcept { return {.m_kind = ColorKind::eRgb, .m_rgb = value}; }
[[nodiscard]] constexpr Color make_rgb_color(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept { return make_rgb_color({r, g, b}); }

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

[[nodiscard]] constexpr std::optional<Rgb> to_rgb(Color color) noexcept
{
    if (const auto index = color.getIndex()) { return xterm_color_to_rgb(*index); }
    return color.getRgb();
}

[[nodiscard]] constexpr Rgb resolve_rgb(Color color, Rgb fallback) noexcept { return to_rgb(color).value_or(fallback); }

} // namespace lcf::console
