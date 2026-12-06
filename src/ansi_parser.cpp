#include "internal/AnsiStreamParser.h"

#include "internal/StyledLineBuffer.h"

#include <algorithm>

namespace lcf::console::details {

void AnsiStreamParser::feed(std::string_view bytes, StreamKind stream, StyledLineBuffer & buffer) noexcept
{
    std::size_t text_start = 0;
    bool has_text = false;
    const auto flush_text = [&](std::size_t end_pos) noexcept {
        if (has_text and end_pos > text_start) {
            buffer.appendText(bytes.substr(text_start, end_pos - text_start), m_style, stream);
        }
        has_text = false;
    };

    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const char ch = bytes[i];
        const auto uc = static_cast<unsigned char>(ch);
        switch (m_state) {
            case State::eGround: {
                if (ch == '\x1B') {
                    flush_text(i);
                    m_state = State::eEscape;
                } else if (ch == '\n') {
                    flush_text(i);
                    buffer.newline(stream);
                } else if (ch == '\r') {
                    flush_text(i);
                    buffer.carriageReturn();
                } else if (ch == '\t') {
                    flush_text(i);
                    buffer.appendText("    ", m_style, stream);
                } else if (uc >= 0x20u or uc >= 0x80u) {
                    if (not has_text) {
                        text_start = i;
                        has_text = true;
                    }
                } else {
                    flush_text(i);
                }
            } break;
            case State::eEscape: {
                if (ch == '[') {
                    m_state = State::eCsi;
                    m_param_count = 0;
                    m_current_param = -1;
                    m_csi_private = false;
                } else if (ch == ']') {
                    m_state = State::eOsc;
                } else {
                    m_state = State::eGround;
                }
            } break;
            case State::eCsi: {
                if (ch >= '0' and ch <= '9') {
                    const int digit = ch - '0';
                    m_current_param = (m_current_param < 0) ? digit : std::min(65535, m_current_param * 10 + digit);
                } else if (ch == ';' or ch == ':') {
                    if (m_param_count < m_params.size()) {
                        m_params[m_param_count++] = (m_current_param < 0) ? 0 : m_current_param;
                    }
                    m_current_param = -1;
                } else if (ch == '?' or ch == '>' or ch == '<' or ch == '=') {
                    m_csi_private = true;
                } else if (uc >= 0x40u and uc <= 0x7Eu) {
                    if (m_current_param >= 0 or m_param_count > 0u) {
                        if (m_param_count < m_params.size()) {
                            m_params[m_param_count++] = (m_current_param < 0) ? 0 : m_current_param;
                        }
                    }
                    this->handleCsi(ch, buffer);
                    m_state = State::eGround;
                }
            } break;
            case State::eOsc: {
                if (ch == '\x07') { m_state = State::eGround; }
                else if (ch == '\x1B') { m_state = State::eOscEscape; }
            } break;
            case State::eOscEscape: {
                m_state = (ch == '\\') ? State::eGround : State::eOsc;
            } break;
        }
    }
    flush_text(bytes.size());
}

void AnsiStreamParser::handleCsi(char final_byte, StyledLineBuffer & buffer) noexcept
{
    if (m_csi_private) { return; }
    switch (final_byte) {
        case 'm': { this->handleSgr(); } break;
        case 'J': {
            const int mode = (m_param_count > 0u) ? m_params[0] : 0;
            if (mode == 2 or mode == 3) { buffer.clear(); }
        } break;
        case 'K': {
            const int mode = (m_param_count > 0u) ? m_params[0] : 0;
            if (mode == 0 or mode == 2) { buffer.clearActiveLine(); }
        } break;
        default: break;
    }
}

void AnsiStreamParser::handleSgr() noexcept
{
    if (m_param_count == 0u) {
        m_style = {};
        return;
    }
    std::size_t i = 0;
    while (i < m_param_count) {
        const int p = m_params[i++];
        if (p == 0) {
            m_style = {};
        } else if (p == 1) {
            m_style.m_flags |= TextStyleFlags::eBold;
        } else if (p == 2) {
            m_style.m_flags |= TextStyleFlags::eDim;
        } else if (p == 3) {
            m_style.m_flags |= TextStyleFlags::eItalic;
        } else if (p == 4) {
            m_style.m_flags |= TextStyleFlags::eUnderline;
        } else if (p == 7) {
            m_style.m_flags |= TextStyleFlags::eInverse;
        } else if (p == 9) {
            m_style.m_flags |= TextStyleFlags::eStrikethrough;
        } else if (p == 22) {
            m_style.m_flags &= ~(TextStyleFlags::eBold | TextStyleFlags::eDim);
        } else if (p == 23) {
            m_style.m_flags &= ~TextStyleFlags::eItalic;
        } else if (p == 24) {
            m_style.m_flags &= ~TextStyleFlags::eUnderline;
        } else if (p == 27) {
            m_style.m_flags &= ~TextStyleFlags::eInverse;
        } else if (p == 29) {
            m_style.m_flags &= ~TextStyleFlags::eStrikethrough;
        } else if (p >= 30 and p <= 37) {
            m_style.m_foreground = Color::indexed(static_cast<std::uint8_t>(p - 30));
        } else if (p == 39) {
            m_style.m_foreground = Color::default_color();
        } else if (p >= 40 and p <= 47) {
            m_style.m_background = Color::indexed(static_cast<std::uint8_t>(p - 40));
        } else if (p == 49) {
            m_style.m_background = Color::default_color();
        } else if (p >= 90 and p <= 97) {
            m_style.m_foreground = Color::indexed(static_cast<std::uint8_t>(8 + (p - 90)));
        } else if (p >= 100 and p <= 107) {
            m_style.m_background = Color::indexed(static_cast<std::uint8_t>(8 + (p - 100)));
        } else if ((p == 38 or p == 48) and i < m_param_count) {
            const bool is_fg = (p == 38);
            const int mode = m_params[i++];
            if (mode == 5 and i < m_param_count) {
                const auto idx = static_cast<std::uint8_t>(std::clamp(m_params[i++], 0, 255));
                const Color c = Color::indexed(idx);
                if (is_fg) { m_style.m_foreground = c; }
                else { m_style.m_background = c; }
            } else if (mode == 2 and i + 2u < m_param_count) {
                const auto r = static_cast<std::uint8_t>(std::clamp(m_params[i++], 0, 255));
                const auto g = static_cast<std::uint8_t>(std::clamp(m_params[i++], 0, 255));
                const auto b = static_cast<std::uint8_t>(std::clamp(m_params[i++], 0, 255));
                const Color c = Color::rgb(r, g, b);
                if (is_fg) { m_style.m_foreground = c; }
                else { m_style.m_background = c; }
            }
        }
    }
}

} // namespace lcf::console::details
