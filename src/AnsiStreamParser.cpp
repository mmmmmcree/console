#include "internal/AnsiStreamParser.h"

#include "internal/StyledLineBuffer.h"

#include <console/utils/color.h>

#include <algorithm>
#include <array>
#include <span>

namespace lcf::console::details {

namespace stdr = std::ranges;

namespace {

constexpr unsigned k_csi_param_max = 65535u;
constexpr unsigned char k_ascii_printable_min = 0x20u;
constexpr unsigned char k_csi_final_min = 0x40u;
constexpr unsigned char k_csi_final_max = 0x7Eu;
constexpr unsigned k_csi_erase_to_eol = 0u;
constexpr unsigned k_csi_erase_line = 2u;
constexpr unsigned k_csi_erase_screen = 2u;
constexpr unsigned k_csi_erase_scrollback = 3u;
constexpr std::string_view k_tab_expansion = "    ";

constexpr unsigned k_sgr_reset = 0u;
constexpr unsigned k_sgr_set_max = 9u;
constexpr unsigned k_sgr_clear_base = 20u;
constexpr unsigned k_sgr_clear_max = 29u;
constexpr unsigned k_sgr_fg_base = 30u;
constexpr unsigned k_sgr_fg_max = 39u;
constexpr unsigned k_sgr_bg_base = 40u;
constexpr unsigned k_sgr_bg_max = 49u;
constexpr unsigned k_sgr_bright_fg_base = 90u;
constexpr unsigned k_sgr_bright_fg_max = 97u;
constexpr unsigned k_sgr_bright_bg_base = 100u;
constexpr unsigned k_sgr_bright_bg_max = 107u;
constexpr unsigned k_sgr_color_palette_count = 8u;
constexpr unsigned k_sgr_color_extended = 8u;
constexpr unsigned k_sgr_color_default = 9u;
constexpr unsigned k_sgr_ext_mode_indexed = 5u;
constexpr unsigned k_sgr_ext_mode_rgb = 2u;
constexpr unsigned k_ansi_bright_color_offset = 8u;
constexpr std::uint16_t k_max_color_channel = 255u;

constexpr std::array<TextStyleFlags, k_sgr_set_max + 1u> k_sgr_set_flags {{
    TextStyleFlags::eNone,
    TextStyleFlags::eBold,
    TextStyleFlags::eDim,
    TextStyleFlags::eItalic,
    TextStyleFlags::eUnderline,
    TextStyleFlags::eNone,
    TextStyleFlags::eNone,
    TextStyleFlags::eInverse,
    TextStyleFlags::eNone,
    TextStyleFlags::eStrikethrough,
}};

constexpr std::array<TextStyleFlags, k_sgr_clear_max - k_sgr_clear_base + 1u> k_sgr_clear_flags {{
    TextStyleFlags::eNone,
    TextStyleFlags::eNone,
    TextStyleFlags::eBold | TextStyleFlags::eDim,
    TextStyleFlags::eItalic,
    TextStyleFlags::eUnderline,
    TextStyleFlags::eNone,
    TextStyleFlags::eNone,
    TextStyleFlags::eInverse,
    TextStyleFlags::eNone,
    TextStyleFlags::eStrikethrough,
}};

[[nodiscard]] AnsiMode consume_csi_byte(CsiAccumulator & csi, char ch, TextStyle & style, StyledLineBuffer & buffer) noexcept;
void apply_sgr(TextStyle & style, std::span<const std::uint16_t> remaining) noexcept;
void apply_sgr_code(TextStyle & style, unsigned code, std::span<const std::uint16_t> & remaining) noexcept;
void apply_standard_color(Color & target, std::span<const std::uint16_t> & remaining, unsigned slot) noexcept;
void apply_extended_color(std::span<const std::uint16_t> & remaining, Color & target) noexcept;

} // namespace

void AnsiStreamParser::feed(std::string_view bytes, StreamKind stream_kind, StyledLineBuffer & buffer) noexcept
{
    using enum AnsiMode;
    while (not bytes.empty()) {
        if (m_mode == eGround) {
            const auto control_it = stdr::find_if(bytes, [](char ch) noexcept {
                return static_cast<unsigned char>(ch) < k_ascii_printable_min;
            });
            if (const std::string_view printable {bytes.begin(), control_it}; not printable.empty()) {
                buffer.appendText(printable, m_style, stream_kind);
                bytes.remove_prefix(printable.size());
            }
            if (bytes.empty()) { break; }
        }
        const char ch = bytes.front();
        bytes.remove_prefix(1u);
        switch (m_mode) {
            case eGround: {
                if (ch == '\x1B') { m_mode = eEscape; }
                else if (ch == '\n') { buffer.newline(stream_kind); }
                else if (ch == '\r') { buffer.carriageReturn(); }
                else if (ch == '\t') { buffer.appendText(k_tab_expansion, m_style, stream_kind); }
            } break;
            case eEscape: {
                if (ch == '[') { m_csi = {}; m_mode = eCsi; }
                else if (ch == ']') { m_mode = eOsc; }
                else { m_mode = eGround; }
            } break;
            case eCsi: { m_mode = consume_csi_byte(m_csi, ch, m_style, buffer); } break;
            case eOsc: {
                if (ch == '\x07') { m_mode = eGround; }
                else if (ch == '\x1B') { m_mode = eOscEscape; }
            } break;
            case eOscEscape: {
                if (ch == '\\') { m_mode = eGround; }
                else { m_mode = eOsc; }
            } break;
        }
    }
}

namespace {

AnsiMode consume_csi_byte(CsiAccumulator & csi, char ch, TextStyle & style, StyledLineBuffer & buffer) noexcept
{
    // Each omitted parameter defaults to zero. Ignore digits beyond the fixed array.
    if (ch >= '0' and ch <= '9') {
        if (csi.m_param_index < csi.m_params.size()) {
            auto & value = csi.m_params[csi.m_param_index];
            const auto digit = static_cast<unsigned>(ch - '0');
            value = static_cast<std::uint16_t>(std::min(k_csi_param_max, value * 10u + digit));
        }
        return AnsiMode::eCsi;
    }
    if (ch == ';' or ch == ':') {
        if (csi.m_param_index < csi.m_params.size()) { ++csi.m_param_index; }
        return AnsiMode::eCsi;
    }
    if (ch == '<' or ch == '=' or ch == '>' or ch == '?') { csi.m_private = true; return AnsiMode::eCsi; }
    const auto byte = static_cast<unsigned char>(ch);
    if (byte < k_csi_final_min or byte > k_csi_final_max) { return AnsiMode::eCsi; }
    if (csi.m_private) { return AnsiMode::eGround; }

    const unsigned erase_mode = csi.m_params.front();
    switch (ch) {
        case 'm': {
            const auto count = std::min(csi.m_param_index + 1u, csi.m_params.size());
            apply_sgr(style, std::span {csi.m_params}.first(count));
        } break;
        case 'J': {
            if (erase_mode == k_csi_erase_screen or erase_mode == k_csi_erase_scrollback) { buffer.clear(); }
        } break;
        case 'K': {
            if (erase_mode == k_csi_erase_to_eol or erase_mode == k_csi_erase_line) { buffer.clearActiveLine(); }
        } break;
        default: break;
    }
    return AnsiMode::eGround;
}

[[nodiscard]] constexpr std::uint16_t pop_param(std::span<const std::uint16_t> & remaining) noexcept
{
    const std::uint16_t value = remaining.front();
    remaining = remaining.subspan(1u);
    return value;
}

void apply_sgr_code(TextStyle & style, unsigned code, std::span<const std::uint16_t> & remaining) noexcept
{
    if (code == k_sgr_reset) { style = {}; return; }
    if (code <= k_sgr_set_max) { style.m_flags |= k_sgr_set_flags[code]; return; }
    if (code >= k_sgr_clear_base and code <= k_sgr_clear_max) { style.m_flags &= ~k_sgr_clear_flags[code - k_sgr_clear_base]; return; }
    if (code >= k_sgr_fg_base and code <= k_sgr_fg_max) { apply_standard_color(style.m_foreground, remaining, code - k_sgr_fg_base); return; }
    if (code >= k_sgr_bg_base and code <= k_sgr_bg_max) { apply_standard_color(style.m_background, remaining, code - k_sgr_bg_base); return; }
    if (code >= k_sgr_bright_fg_base and code <= k_sgr_bright_fg_max) {
        style.m_foreground = make_indexed_color(static_cast<std::uint8_t>(k_ansi_bright_color_offset + (code - k_sgr_bright_fg_base)));
        return;
    }
    if (code >= k_sgr_bright_bg_base and code <= k_sgr_bright_bg_max) {
        style.m_background = make_indexed_color(static_cast<std::uint8_t>(k_ansi_bright_color_offset + (code - k_sgr_bright_bg_base)));
    }
}

void apply_sgr(TextStyle & style, std::span<const std::uint16_t> remaining) noexcept
{
    while (not remaining.empty()) { apply_sgr_code(style, pop_param(remaining), remaining); }
}

void apply_standard_color(Color & target, std::span<const std::uint16_t> & remaining, unsigned slot) noexcept
{
    if (slot < k_sgr_color_palette_count) { target = make_indexed_color(static_cast<std::uint8_t>(slot)); return; }
    if (slot == k_sgr_color_extended) { apply_extended_color(remaining, target); return; }
    if (slot == k_sgr_color_default) { target = Color {}; }
}

[[nodiscard]] constexpr std::uint8_t clamp_color_channel(std::uint16_t value) noexcept
{
    return static_cast<std::uint8_t>(std::min(value, k_max_color_channel));
}

void apply_extended_color(std::span<const std::uint16_t> & remaining, Color & target) noexcept
{
    if (remaining.empty()) { return; }
    switch (pop_param(remaining)) {
        case k_sgr_ext_mode_indexed: {
            if (not remaining.empty()) { target = make_indexed_color(clamp_color_channel(pop_param(remaining))); }
        } break;
        case k_sgr_ext_mode_rgb: {
            if (remaining.size() < 3u) { return; }
            const std::uint8_t r = clamp_color_channel(remaining[0]);
            const std::uint8_t g = clamp_color_channel(remaining[1]);
            const std::uint8_t b = clamp_color_channel(remaining[2]);
            remaining = remaining.subspan(3u);
            target = make_rgb_color(r, g, b);
        } break;
        default: break;
    }
}

} // namespace

} // namespace lcf::console::details
