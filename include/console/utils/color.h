#pragma once

#include <console/declarations/color.h>
#include <console/config/macros.h>

#include <cstdint>

LCF_CONSOLE_EXPORT
namespace lcf::console {

[[nodiscard]] constexpr Color make_indexed_color(std::uint8_t index) noexcept { return {.m_kind = ColorKind::eIndexed, .m_index = index}; }
[[nodiscard]] constexpr Color make_rgb_color(Rgb value) noexcept { return {.m_kind = ColorKind::eRgb, .m_rgb = value}; }
[[nodiscard]] constexpr Color make_rgb_color(std::uint8_t r, std::uint8_t g, std::uint8_t b) noexcept { return make_rgb_color({r, g, b}); }

} // namespace lcf::console
