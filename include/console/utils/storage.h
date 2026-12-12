#pragma once

#include <console/config/macros.h>
#include <console/declarations/structs.h>

#include <cstddef>

LCF_CONSOLE_EXPORT
namespace lcf::console {

template <typename Value>
[[nodiscard]] constexpr StorageRequirements storage_requirements_for(std::size_t count = 1) noexcept
{ return count ? StorageRequirements {sizeof(Value) * count, alignof(Value)} : StorageRequirements {}; }

} // namespace lcf::console
