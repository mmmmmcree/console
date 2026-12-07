#include "internal/AnsiStreamParser.h"

#include "internal/StyledLineBuffer.h"

#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace lcf::console::details {

namespace {

static_assert(std::to_underlying(AnsiParserMode::eGround) == 0u and std::to_underlying(AnsiParserMode::eOsc) == 1u);

constexpr std::size_t k_no_span = std::string_view::npos;

constexpr std::array<TextStyleFlags, 10> k_sgr_set_flags {{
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

constexpr std::array<TextStyleFlags, 10> k_sgr_clear_flags {{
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
    if (end_pos > span_start) {
        buffer.appendText(bytes.substr(span_start, end_pos - span_start), style, stream);
    }
    span_start = k_no_span;
}

void push_csi_param(CsiAccumulator & csi) noexcept
{
    if (csi.m_count < csi.m_params.size()) {
        csi.m_params[csi.m_count++] = csi.m_current;
    }
    csi.m_current = 0;
    csi.m_has_current = false;
}

void apply_extended_color(std::span<const std::uint16_t> params, std::size_t & idx, Color & target) noexcept
{
    if (idx >= params.size()) { return; }
    const std::uint16_t mode = params[idx++];
    if (mode == 5u and idx < params.size()) {
        target = Color::indexed(static_cast<std::uint8_t>(std::min<std::uint16_t>(params[idx++], 255u)));
        return;
    }
    if (mode == 2u and idx + 2u < params.size()) {
        const auto r = static_cast<std::uint8_t>(std::min<std::uint16_t>(params[idx++], 255u));
        const auto g = static_cast<std::uint8_t>(std::min<std::uint16_t>(params[idx++], 255u));
        const auto b = static_cast<std::uint8_t>(std::min<std::uint16_t>(params[idx++], 255u));
        target = Color::rgb(r, g, b);
    }
}

void apply_sgr(TextStyle & style, std::span<const std::uint16_t> params) noexcept
{
    if (params.empty()) {
        style = {};
        return;
    }

    for (std::size_t idx = 0; idx < params.size(); ) {
        const unsigned p = params[idx++];
        if (p == 0u) {
            style = {};
            continue;
        }
        if (p <= 9u) {
            style.m_flags |= k_sgr_set_flags[p];
            continue;
        }
        if (p - 20u <= 9u) {
            style.m_flags &= ~k_sgr_clear_flags[p - 20u];
            continue;
        }

        const bool is_std_color = (p - 30u) < 20u;
        const bool is_bright_color = (p - 90u) < 20u;
        if (not is_std_color and not is_bright_color) { continue; }

        const unsigned offset = p - (30u + static_cast<unsigned>(is_bright_color) * 60u);
        const unsigned channel = offset / 10u; // 0 = foreground, 1 = background
        const unsigned code = offset % 10u;
        const std::array<Color *, 2> channels {&style.m_foreground, &style.m_background};
        Color & target = *channels[channel];
        if (code < 8u) {
            target = Color::indexed(static_cast<std::uint8_t>(code | (static_cast<unsigned>(is_bright_color) << 3u)));
        } else if (not is_bright_color and code == 8u) {
            apply_extended_color(params, idx, target);
        } else if (not is_bright_color and code == 9u) {
            target = Color::default_color();
        }
    }
}

void dispatch_csi(char final_byte, const CsiAccumulator & csi, TextStyle & style, StyledLineBuffer & buffer) noexcept
{
    if (csi.m_private) { return; }
    switch (final_byte) {
        case 'm': { apply_sgr(style, {csi.m_params.data(), csi.m_count}); } break;
        case 'J': {
            if ((csi.m_params[0] & ~1u) == 2u) { buffer.clear(); } // mode 2 or 3
        } break;
        case 'K': {
            if ((csi.m_params[0] & ~2u) == 0u) { buffer.clearActiveLine(); } // mode 0 or 2
        } break;
        default: break;
    }
}

void step_ground(
    AnsiParserState & state, std::size_t & span_start, std::size_t idx,
    std::string_view bytes, StreamKind stream, StyledLineBuffer & buffer) noexcept
{
    const char ch = bytes[idx];
    if (static_cast<unsigned char>(ch) >= 0x20u) {
        if (span_start == k_no_span) { span_start = idx; }
        return;
    }
    flush_pending_text(span_start, idx, bytes, state.m_style, stream, buffer);
    switch (ch) {
        case '\x1B': { state.m_mode = AnsiParserMode::eEscape; } break;
        case '\n': { buffer.newline(stream); } break;
        case '\r': { buffer.carriageReturn(); } break;
        case '\t': { buffer.appendText("    ", state.m_style, stream); } break;
        default: break;
    }
}

void step_escape(AnsiParserState & state, char ch) noexcept
{
    if (ch == '[') {
        state.m_mode = AnsiParserMode::eCsi;
        state.m_csi = {};
        return;
    }
    // 1 = eOsc on ']', 0 = eGround otherwise.
    state.m_mode = static_cast<AnsiParserMode>(ch == ']');
}

void step_csi(AnsiParserState & state, char ch, StyledLineBuffer & buffer) noexcept
{
    const auto uc = static_cast<unsigned char>(ch);
    if (const auto digit = static_cast<unsigned char>(uc - '0'); digit <= 9u) {
        state.m_csi.m_current = static_cast<std::uint16_t>(
            std::min<unsigned>(65535u, state.m_csi.m_current * 10u + digit));
        state.m_csi.m_has_current = true;
        return;
    }
    if ((uc & 0xFEu) == 0x3Au) { // ':' or ';'
        push_csi_param(state.m_csi);
        return;
    }
    if ((uc & 0xFCu) == 0x3Cu) { // '<', '=', '>', '?'
        state.m_csi.m_private = true;
        return;
    }
    if (static_cast<unsigned char>(uc - 0x40u) <= 0x3Eu) { // 0x40..0x7E final byte
        if (state.m_csi.m_has_current or state.m_csi.m_count > 0u) {
            push_csi_param(state.m_csi);
        }
        dispatch_csi(ch, state.m_csi, state.m_style, buffer);
        state.m_mode = AnsiParserMode::eGround;
    }
}

void step_osc(AnsiParserState & state, char ch) noexcept
{
    if (ch == '\x07') { state.m_mode = AnsiParserMode::eGround; }
    else if (ch == '\x1B') { state.m_mode = AnsiParserMode::eOscEscape; }
}

void step_osc_escape(AnsiParserState & state, char ch) noexcept
{
    // 0 = eGround on ST ('\\'), 1 = eOsc otherwise.
    state.m_mode = static_cast<AnsiParserMode>(ch != '\\');
}

} // namespace

void AnsiStreamParser::feed(std::string_view bytes, StreamKind stream, StyledLineBuffer & buffer) noexcept
{
    std::size_t span_start = k_no_span;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        switch (m_state.m_mode) {
            case AnsiParserMode::eGround: { step_ground(m_state, span_start, i, bytes, stream, buffer); } break;
            case AnsiParserMode::eEscape: { step_escape(m_state, bytes[i]); } break;
            case AnsiParserMode::eCsi: { step_csi(m_state, bytes[i], buffer); } break;
            case AnsiParserMode::eOsc: { step_osc(m_state, bytes[i]); } break;
            case AnsiParserMode::eOscEscape: { step_osc_escape(m_state, bytes[i]); } break;
        }
    }
    flush_pending_text(span_start, bytes.size(), bytes, m_state.m_style, stream, buffer);
}

} // namespace lcf::console::details
