#pragma once

#include <console/config/macros.h>
#include <console/export.h>

#include <system_error>
#include <type_traits>
#include <utility>

LCF_CONSOLE_EXPORT
namespace lcf::console {

enum class errc : int
{
    ok = 0,
    invalid_argument,
    already_attached,
    not_attached,
    io_redirect_failed,
    io_write_failed,
    allocation_failed,
};

[[nodiscard]] LCF_CONSOLE_API const std::error_category & console_category() noexcept;

[[nodiscard]] inline std::error_code make_error_code(errc code) noexcept
{ return {std::to_underlying(code), console_category()}; }

} // namespace lcf::console

template <>
struct std::is_error_code_enum<lcf::console::errc> : std::true_type {};
