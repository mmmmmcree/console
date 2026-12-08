#include "internal/AnsiStreamParser.h"

#include "internal/StyledLineBuffer.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <span>

namespace lcf::console::details {

namespace {

constexpr std::size_t k_no_span = std::string_view::npos;

void flush_pending_text(
    std::size_t & span_start, std::size_t end_pos, std::string_view bytes,
    const TextStyle & style, StreamKind stream, StyledLineBuffer & buffer) noexcept;
void step_ground(
    AnsiParserState & state, std::size_t & span_start, std::size_t index,
    std::string_view bytes, StreamKind stream, StyledLineBuffer & buffer) noexcept;
void step_escape(AnsiParserState & state, char ch) noexcept;
void step_csi(AnsiParserState & state, char ch, StyledLineBuffer & buffer) noexcept;
void step_osc(AnsiParserState & state, char ch) noexcept;
void step_osc_escape(AnsiParserState & state, char ch) noexcept;

} // namespace

void AnsiStreamParser::feed(std::string_view bytes, StreamKind stream, StyledLineBuffer & buffer) noexcept
{
    std::size_t span_start = k_no_span;
    for (const auto [index, ch] : std::views::enumerate(bytes)) {
        switch (m_state.m_mode) {
            case AnsiParserMode::eGround: { step_ground(m_state, span_start, static_cast<std::size_t>(index), bytes, stream, buffer); } break;
            case AnsiParserMode::eEscape: { step_escape(m_state, ch); } break;
            case AnsiParserMode::eCsi: { step_csi(m_state, ch, buffer); } break;
            case AnsiParserMode::eOsc: { step_osc(m_state, ch); } break;
            case AnsiParserMode::eOscEscape: { step_osc_escape(m_state, ch); } break;
        }
    }
    flush_pending_text(span_start, bytes.size(), bytes, m_state.m_style, stream, buffer);
}

namespace {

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

void flush_pending_text(
    std::size_t & span_start, std::size_t end_pos, std::string_view bytes,
    const TextStyle & style, StreamKind stream, StyledLineBuffer & buffer) noexcept
{
    if (span_start == k_no_span) { return; }
    if (end_pos > span_start) { buffer.appendText(bytes.substr(span_start, end_pos - span_start), style, stream); }
    span_start = k_no_span;
}

std::uint8_t clamp_color_channel(std::uint16_t value) noexcept
{
    return static_cast<std::uint8_t>(std::min(value, k_max_color_channel));
}

std::uint16_t pop_param(std::span<const std::uint16_t> & remaining) noexcept
{
    const std::uint16_t value = remaining.front();
    remaining = remaining.subspan(1u);
    return value;
}

void apply_extended_color(std::span<const std::uint16_t> & remaining, Color & target) noexcept
{
    if (remaining.empty()) { return; }
    switch (pop_param(remaining)) {
        case k_sgr_ext_mode_indexed: {
            if (not remaining.empty()) { target = Color::indexed(clamp_color_channel(pop_param(remaining))); }
        } break;
        case k_sgr_ext_mode_rgb: {
            if (remaining.size() < 3u) { return; }
            const std::uint8_t r = clamp_color_channel(remaining[0]);
            const std::uint8_t g = clamp_color_channel(remaining[1]);
            const std::uint8_t b = clamp_color_channel(remaining[2]);
            remaining = remaining.subspan(3u);
            target = Color::rgb(r, g, b);
        } break;
        default: break;
    }
}

void apply_standard_color(Color & target, std::span<const std::uint16_t> & remaining, unsigned slot) noexcept
{
    if (slot < k_sgr_color_palette_count) { target = Color::indexed(static_cast<std::uint8_t>(slot)); return; }
    if (slot == k_sgr_color_extended) { apply_extended_color(remaining, target); return; }
    if (slot == k_sgr_color_default) { target = Color::default_color(); }
}

void apply_sgr_code(TextStyle & style, unsigned code, std::span<const std::uint16_t> & remaining) noexcept
{
    if (code == k_sgr_reset) { style = {}; return; }
    if (code <= k_sgr_set_max) { style.m_flags |= k_sgr_set_flags[code]; return; }
    if (code >= k_sgr_clear_base and code <= k_sgr_clear_max) { style.m_flags &= ~k_sgr_clear_flags[code - k_sgr_clear_base]; return; }
    if (code >= k_sgr_fg_base and code <= k_sgr_fg_max) { apply_standard_color(style.m_foreground, remaining, code - k_sgr_fg_base); return; }
    if (code >= k_sgr_bg_base and code <= k_sgr_bg_max) { apply_standard_color(style.m_background, remaining, code - k_sgr_bg_base); return; }
    if (code >= k_sgr_bright_fg_base and code <= k_sgr_bright_fg_max) {
        style.m_foreground = Color::indexed(static_cast<std::uint8_t>(k_ansi_bright_color_offset + (code - k_sgr_bright_fg_base)));
        return;
    }
    if (code >= k_sgr_bright_bg_base and code <= k_sgr_bright_bg_max) {
        style.m_background = Color::indexed(static_cast<std::uint8_t>(k_ansi_bright_color_offset + (code - k_sgr_bright_bg_base)));
    }
}

void apply_sgr(TextStyle & style, std::span<const std::uint16_t> remaining) noexcept
{
    if (remaining.empty()) { style = {}; return; }
    while (not remaining.empty()) { apply_sgr_code(style, pop_param(remaining), remaining); }
}

void dispatch_csi(char final_byte, const CsiAccumulator & csi, TextStyle & style, StyledLineBuffer & buffer) noexcept
{
    if (csi.isPrivate()) { return; }
    const unsigned mode = csi.paramOr(0u, 0u);
    switch (final_byte) {
        case 'm': { apply_sgr(style, csi.params()); } break;
        case 'J': {
            if (mode == k_csi_erase_screen or mode == k_csi_erase_scrollback) { buffer.clear(); }
        } break;
        case 'K': {
            if (mode == k_csi_erase_to_eol or mode == k_csi_erase_line) { buffer.clearActiveLine(); }
        } break;
        default: break;
    }
}

void step_ground(
    AnsiParserState & state, std::size_t & span_start, std::size_t index,
    std::string_view bytes, StreamKind stream, StyledLineBuffer & buffer) noexcept
{
    const char ch = bytes[index];
    if (static_cast<unsigned char>(ch) >= k_ascii_printable_min) {
        if (span_start == k_no_span) { span_start = index; }
        return;
    }
    flush_pending_text(span_start, index, bytes, state.m_style, stream, buffer);
    switch (ch) {
        case '\x1B': { state.m_mode = AnsiParserMode::eEscape; } break;
        case '\n': { buffer.newline(stream); } break;
        case '\r': { buffer.carriageReturn(); } break;
        case '\t': { buffer.appendText(k_tab_expansion, state.m_style, stream); } break;
        default: break;
    }
}

void step_escape(AnsiParserState & state, char ch) noexcept
{
    switch (ch) {
        case '[': {
            state.m_mode = AnsiParserMode::eCsi;
            state.m_csi.reset();
        } break;
        case ']': { state.m_mode = AnsiParserMode::eOsc; } break;
        default: { state.m_mode = AnsiParserMode::eGround; } break;
    }
}

void step_csi(AnsiParserState & state, char ch, StyledLineBuffer & buffer) noexcept
{
    CsiAccumulator & csi = state.m_csi;
    if (ch >= '0' and ch <= '9') { csi.appendDigit(static_cast<unsigned>(ch - '0')); return; }
    if (ch == ';' or ch == ':') { csi.pushParam(); return; }
    if (ch == '<' or ch == '=' or ch == '>' or ch == '?') { csi.markPrivate(); return; }
    const auto byte = static_cast<unsigned char>(ch);
    if (byte < k_csi_final_min or byte > k_csi_final_max) { return; }
    csi.finalize();
    dispatch_csi(ch, csi, state.m_style, buffer);
    state.m_mode = AnsiParserMode::eGround;
}

void step_osc(AnsiParserState & state, char ch) noexcept
{
    switch (ch) {
        case '\x07': { state.m_mode = AnsiParserMode::eGround; } break;
        case '\x1B': { state.m_mode = AnsiParserMode::eOscEscape; } break;
        default: break;
    }
}

void step_osc_escape(AnsiParserState & state, char ch) noexcept
{
    state.m_mode = (ch == '\\') ? AnsiParserMode::eGround : AnsiParserMode::eOsc;
}

} // namespace

} // namespace lcf::console::details
