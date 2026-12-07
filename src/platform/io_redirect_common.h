#pragma once

#include "internal/IoRedirector.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iostream>

namespace lcf::console::details {

inline void flush_standard_output_streams() noexcept
{
    std::cout.flush();
    std::cerr.flush();
    std::fflush(stdout);
    std::fflush(stderr);
}

inline FILE * standard_output_c_stream(std::size_t channel_idx) noexcept
{
    const std::array<FILE *, 2> streams {stdout, stderr};
    return streams[channel_idx];
}

constexpr RedirectMask output_channel_mask(std::size_t channel_idx) noexcept
{
    return static_cast<RedirectMask>(1u << channel_idx);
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
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(deadline - now).count();
    const auto ms = (us + 999) / 1000;
    return static_cast<Rep>(std::min<std::int64_t>(ms, max_finite_ms));
}

} // namespace lcf::console::details
