#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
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

struct Utf8Encoded
{
    [[nodiscard]] constexpr std::string_view view() const noexcept { return std::string_view {std::span {m_bytes}.first(m_length)}; }
    [[nodiscard]] constexpr bool isEmpty() const noexcept { return m_length == 0u; }

    std::array<char, 4> m_bytes {};
    std::uint8_t m_length = 0;
};

[[nodiscard]] constexpr bool is_utf8_continuation(char ch) noexcept
{
    return (static_cast<unsigned char>(ch) & k_utf8_cont_mask) == k_utf8_cont_prefix;
}

[[nodiscard]] constexpr char make_utf8_cont_byte(char32_t codepoint, unsigned shift_bits) noexcept
{
    return static_cast<char>(k_utf8_cont_prefix | ((codepoint >> shift_bits) & k_utf8_payload_mask));
}

[[nodiscard]] constexpr std::string_view truncate_utf8(std::string_view text, std::size_t max_bytes) noexcept
{
    std::size_t length = std::min(text.size(), max_bytes);
    while (length > 0u and length < text.size() and is_utf8_continuation(text[length])) { --length; }
    return text.substr(0u, length);
}

[[nodiscard]] constexpr std::size_t clamp_utf8_index(std::string_view text, std::size_t pos) noexcept
{
    pos = std::min(pos, text.size());
    while (pos > 0u and pos < text.size() and is_utf8_continuation(text[pos])) { --pos; }
    return pos;
}

[[nodiscard]] constexpr std::size_t prev_utf8_index(std::string_view text, std::size_t pos) noexcept
{
    pos = std::min(pos, text.size());
    if (pos == 0u) { return 0u; }
    --pos;
    while (pos > 0u and is_utf8_continuation(text[pos])) { --pos; }
    return pos;
}

[[nodiscard]] constexpr std::size_t next_utf8_index(std::string_view text, std::size_t pos) noexcept
{
    if (pos >= text.size()) { return text.size(); }
    ++pos;
    while (pos < text.size() and is_utf8_continuation(text[pos])) { ++pos; }
    return pos;
}

[[nodiscard]] constexpr bool is_ascii_space(char ch) noexcept
{
    return ch == ' ' or ch == '\t' or ch == '\n' or ch == '\r';
}

[[nodiscard]] constexpr std::size_t prev_word_index(std::string_view text, std::size_t pos) noexcept
{
    pos = clamp_utf8_index(text, pos);
    while (pos > 0u and is_ascii_space(text[pos - 1u])) { --pos; }
    while (pos > 0u and not is_ascii_space(text[pos - 1u])) { pos = prev_utf8_index(text, pos); }
    return pos;
}

[[nodiscard]] constexpr std::size_t next_word_index(std::string_view text, std::size_t pos) noexcept
{
    pos = clamp_utf8_index(text, pos);
    while (pos < text.size() and is_ascii_space(text[pos])) { ++pos; }
    while (pos < text.size() and not is_ascii_space(text[pos])) { pos = next_utf8_index(text, pos); }
    return pos;
}

[[nodiscard]] constexpr Utf8Encoded encode_utf8(char32_t codepoint) noexcept
{
    if (codepoint <= k_utf8_1byte_max) {
        return {.m_bytes = {static_cast<char>(codepoint)}, .m_length = 1u};
    }
    if (codepoint > k_unicode_max) { return {}; }
    if (codepoint <= k_utf8_2byte_max) {
        return {
            .m_bytes = {
                static_cast<char>(k_utf8_2byte_prefix | (codepoint >> k_utf8_payload_bits)),
                make_utf8_cont_byte(codepoint, 0u),
            },
            .m_length = 2u,
        };
    }
    if (codepoint <= k_utf8_3byte_max) {
        return {
            .m_bytes = {
                static_cast<char>(k_utf8_3byte_prefix | (codepoint >> (2u * k_utf8_payload_bits))),
                make_utf8_cont_byte(codepoint, k_utf8_payload_bits),
                make_utf8_cont_byte(codepoint, 0u),
            },
            .m_length = 3u,
        };
    }
    return {
        .m_bytes = {
            static_cast<char>(k_utf8_4byte_prefix | (codepoint >> (3u * k_utf8_payload_bits))),
            make_utf8_cont_byte(codepoint, 2u * k_utf8_payload_bits),
            make_utf8_cont_byte(codepoint, k_utf8_payload_bits),
            make_utf8_cont_byte(codepoint, 0u),
        },
        .m_length = 4u,
    };
}

} // namespace lcf::console::details
