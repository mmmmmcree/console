#pragma once

#include <console/config/macros.h>
#include <console/declarations/structs.h>

#include <cstddef>

LCF_CONSOLE_EXPORT
namespace lcf::console {

template <typename Value>
[[nodiscard]] constexpr StorageRequirements storage_requirements_for(std::size_t count = 1) noexcept
{
    if (not count) { return {}; }
    return {count > SIZE_MAX / sizeof(Value) ? SIZE_MAX : sizeof(Value) * count, alignof(Value)};
}

namespace details {

[[nodiscard]] constexpr StorageRequirements container_overhead(std::size_t count) noexcept
{
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL != 0
    // MSVC allocates a two-pointer iterator proxy per container, even when empty.
    return storage_requirements_for<void *>(2u * count);
#else
    (void)count;
    return {};
#endif
}

} // namespace details

} // namespace lcf::console
