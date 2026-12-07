#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace lcf::console::details {

constexpr bool is_utf8_continuation(char c) noexcept
{
    // Two's complement: UTF-8 continuation bytes 0x80..0xBF map to [-128, -65].
    return static_cast<std::int8_t>(c) < -64;
}

constexpr std::string_view truncate_utf8(std::string_view text, std::size_t max_bytes) noexcept
{
    std::size_t len = std::min(text.size(), max_bytes);
    while (len > 0u and len < text.size() and is_utf8_continuation(text[len])) { --len; }
    return text.substr(0u, len);
}

constexpr std::size_t prev_utf8_index(std::string_view text, std::size_t pos) noexcept
{
    if (pos == 0u) { return 0u; }
    --pos;
    while (pos > 0u and is_utf8_continuation(text[pos])) { --pos; }
    return pos;
}

constexpr std::size_t next_utf8_index(std::string_view text, std::size_t pos) noexcept
{
    if (pos >= text.size()) { return text.size(); }
    ++pos;
    while (pos < text.size() and is_utf8_continuation(text[pos])) { ++pos; }
    return pos;
}

inline void pop_utf8_codepoint(std::string & text) noexcept
{
    if (text.empty()) { return; }
    text.resize(prev_utf8_index(text, text.size()));
}

inline void encode_codepoint_utf8(char32_t cp, std::string & out)
{
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
        return;
    }
    if (cp > 0x10FFFFu) { return; }
    const unsigned cont = 1u + static_cast<unsigned>(cp >= 0x800u) + static_cast<unsigned>(cp >= 0x10000u);
    std::array<char, 4> buf {};
    buf[0] = static_cast<char>((0xFFu & ~(0x7Fu >> cont)) | (cp >> (cont * 6u)));
    for (unsigned i = cont; i > 0u; --i) {
        buf[i] = static_cast<char>(0x80u | (cp & 0x3Fu));
        cp >>= 6u;
    }
    out.append(buf.data(), cont + 1u);
}

} // namespace lcf::console::details
