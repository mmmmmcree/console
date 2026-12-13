#pragma once

#include <console/declarations/enums.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <optional>
#include <span>
#include <string_view>

namespace lcf::console::details {

struct IoRedirectCallbacks
{
    using output_fn_t = void(*)(void *, StreamKind, std::string_view) noexcept;
    using host_input_fn_t = void(*)(void *, std::string_view) noexcept;

    void emitOutput(StreamKind stream_kind, std::string_view chunk) const noexcept
    { if (m_on_output) { m_on_output(m_context_p, stream_kind, chunk); } }

    void emitHostInput(std::string_view line) const noexcept
    { if (m_on_host_input) { m_on_host_input(m_context_p, line); } }

    void * m_context_p = nullptr;
    output_fn_t m_on_output = nullptr;
    host_input_fn_t m_on_host_input = nullptr;
};

inline constexpr std::size_t k_output_channel_count = 2u;
inline constexpr std::size_t k_stdout_channel_index = 0u;
inline constexpr std::size_t k_pending_stdin_line_capacity = 4096u;

struct OutputChannelSpec
{
    std::size_t m_index = 0;
    StandardStreamFlags m_stream_flag = StandardStreamFlags::eNone;
    StreamKind m_stream_kind = StreamKind::eStdout;
};

inline constexpr std::array<OutputChannelSpec, k_output_channel_count> k_output_channel_specs {{
    {.m_index = 0u, .m_stream_flag = StandardStreamFlags::eStdout, .m_stream_kind = StreamKind::eStdout},
    {.m_index = 1u, .m_stream_flag = StandardStreamFlags::eStderr, .m_stream_kind = StreamKind::eStderr},
}};

struct PendingLineBuffer
{
    [[nodiscard]] std::string_view view() const noexcept { return std::string_view {std::span {m_data}.first(m_length)}; }
    [[nodiscard]] bool isEmpty() const noexcept { return m_length == 0u; }
    void clear() noexcept { m_length = 0u; }
    bool append(std::string_view bytes) noexcept
    {
        if (bytes.size() > m_data.size() - m_length) { return false; }
        std::ranges::copy(bytes, std::span {m_data}.subspan(m_length, bytes.size()).begin());
        m_length += bytes.size();
        return true;
    }
    bool pushBack(char ch) noexcept
    {
        if (m_length >= m_data.size()) { return false; }
        m_data[m_length++] = ch;
        return true;
    }
    void popBack() noexcept { if (m_length > 0u) { --m_length; } }
    void truncate(std::size_t new_length) noexcept { m_length = std::min(m_length, new_length); }

    std::array<char, k_pending_stdin_line_capacity> m_data {};
    std::size_t m_length = 0;
};

inline void flush_standard_output_streams() noexcept
{
    try { std::cout.flush(); } catch (...) {}
    try { std::cerr.flush(); } catch (...) {}
    std::fflush(stdout);
    std::fflush(stderr);
}

// Redirected pipes default to full buffering in C stdio; disable buffering so writes enter pipes immediately.
inline void disable_standard_output_buffering(std::size_t channel_index) noexcept
{
    const std::array<std::FILE *, k_output_channel_count> streams {stdout, stderr};
    (void)std::setvbuf(streams[channel_index], nullptr, _IONBF, 0);
}

template <std::integral TimeoutRep>
[[nodiscard]] TimeoutRep compute_wait_timeout_ms(
    std::optional<std::chrono::steady_clock::time_point> deadline,
    TimeoutRep infinite_value,
    std::int64_t max_finite_ms) noexcept
{
    if (not deadline.has_value()) { return infinite_value; }
    const auto now = std::chrono::steady_clock::now();
    if (*deadline <= now) { return static_cast<TimeoutRep>(0); }
    const std::int64_t remaining_ms = std::chrono::ceil<std::chrono::milliseconds>(*deadline - now).count();
    return static_cast<TimeoutRep>(std::min(remaining_ms, max_finite_ms));
}

} // namespace lcf::console::details
