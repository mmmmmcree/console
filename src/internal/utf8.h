#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace lcf::console::details {

constexpr unsigned char k_utf8_cont_mask = 0xC0u;
constexpr unsigned char k_utf8_cont_prefix = 0x80u;
constexpr unsigned char k_utf8_2byte_prefix = 0xC0u;
constexpr unsigned char k_utf8_3byte_prefix = 0xE0u;
constexpr unsigned char k_utf8_4byte_prefix = 0xF0u;
constexpr char32_t k_utf8_payload_mask = 0x3Fu;
constexpr unsigned k_utf8_payload_bits = 6u;
constexpr char32_t k_utf8_1byte_max = 0x7Fu;
constexpr char32_t k_utf8_2byte_max = 0x7FFu;
constexpr char32_t k_utf8_3byte_max = 0xFFFFu;
constexpr char32_t k_unicode_max = 0x10FFFFu;

constexpr bool is_utf8_continuation(char ch) noexcept
{
    return (static_cast<unsigned char>(ch) & k_utf8_cont_mask) == k_utf8_cont_prefix;
}

constexpr char make_utf8_cont_byte(char32_t codepoint, unsigned shift_bits) noexcept
{
    return static_cast<char>(k_utf8_cont_prefix | ((codepoint >> shift_bits) & k_utf8_payload_mask));
}

constexpr std::string_view truncate_utf8(std::string_view text, std::size_t max_bytes) noexcept
{
    std::size_t length = std::min(text.size(), max_bytes);
    while (length > 0u and length < text.size() and is_utf8_continuation(text[length])) { --length; }
    return text.substr(0u, length);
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

inline void encode_codepoint_utf8(char32_t codepoint, std::string & out)
{
    if (codepoint <= k_utf8_1byte_max) { out.push_back(static_cast<char>(codepoint)); return; }
    if (codepoint > k_unicode_max) { return; }
    if (codepoint <= k_utf8_2byte_max) {
        const std::array<char, 2> encoded {
            static_cast<char>(k_utf8_2byte_prefix | (codepoint >> k_utf8_payload_bits)),
            make_utf8_cont_byte(codepoint, 0u),
        };
        out.append(encoded.data(), encoded.size());
        return;
    }
    if (codepoint <= k_utf8_3byte_max) {
        const std::array<char, 3> encoded {
            static_cast<char>(k_utf8_3byte_prefix | (codepoint >> (2u * k_utf8_payload_bits))),
            make_utf8_cont_byte(codepoint, k_utf8_payload_bits),
            make_utf8_cont_byte(codepoint, 0u),
        };
        out.append(encoded.data(), encoded.size());
        return;
    }
    const std::array<char, 4> encoded {
        static_cast<char>(k_utf8_4byte_prefix | (codepoint >> (3u * k_utf8_payload_bits))),
        make_utf8_cont_byte(codepoint, 2u * k_utf8_payload_bits),
        make_utf8_cont_byte(codepoint, k_utf8_payload_bits),
        make_utf8_cont_byte(codepoint, 0u),
    };
    out.append(encoded.data(), encoded.size());
}

} // namespace lcf::console::details
