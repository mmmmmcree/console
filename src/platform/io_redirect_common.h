#pragma once

#include "internal/IoRedirector.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iostream>

namespace lcf::console::details {

inline constexpr std::size_t k_output_channel_count = 2u;
inline constexpr std::size_t k_stdout_channel_index = 0u;

struct OutputChannelSpec
{
    std::size_t m_index = 0;
    ConsoleFlags m_flag = ConsoleFlags::eNone;
    StreamKind m_stream = StreamKind::eStdout;
};

inline constexpr std::array<OutputChannelSpec, k_output_channel_count> k_output_channel_specs {{
    {.m_index = 0u, .m_flag = ConsoleFlags::eRedirectStdout, .m_stream = StreamKind::eStdout},
    {.m_index = 1u, .m_flag = ConsoleFlags::eRedirectStderr, .m_stream = StreamKind::eStderr},
}};

inline void flush_standard_output_streams() noexcept
{
    std::cout.flush();
    std::cerr.flush();
    std::fflush(stdout);
    std::fflush(stderr);
}

inline FILE * standard_output_c_stream(std::size_t channel_index) noexcept
{
    const std::array<FILE *, k_output_channel_count> streams {stdout, stderr};
    return streams[channel_index];
}

template <typename Rep>
Rep compute_wait_timeout_ms(
    IoRedirector::clock_t::time_point deadline,
    Rep infinite_value,
    std::int64_t max_finite_ms) noexcept
{
    if (deadline == IoRedirector::clock_t::time_point::max()) { return infinite_value; }
    const auto now = IoRedirector::clock_t::now();
    if (deadline <= now) { return static_cast<Rep>(0); }
    const std::int64_t remaining_ms = std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count();
    return static_cast<Rep>(std::min(remaining_ms, max_finite_ms));
}

} // namespace lcf::console::details
