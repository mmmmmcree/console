#pragma once

#include <console/config/macros.h>

#include <concepts>

LCF_CONSOLE_EXPORT
namespace lcf::console {

template <typename T>
concept wakeable_c = requires(T & target) {
    { target.wake() } noexcept -> std::same_as<void>;
};

} // namespace lcf::console
