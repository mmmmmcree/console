#pragma once

#include <console/config/macros.h>
#include <console/declarations/structs.h>
#include <console/export.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

LCF_CONSOLE_EXPORT
namespace lcf::console {

class Console;
class ConsoleOptions;
class HistoryBuffer;
class ReadBuffer;

[[nodiscard]] constexpr StorageRequirements operator+(StorageRequirements left, StorageRequirements right) noexcept { return left += right; }

template <typename Value>
requires std::is_object_v<Value> and (not std::same_as<std::remove_cv_t<Value>, Console>) and
    (not std::same_as<std::remove_cv_t<Value>, HistoryBuffer>) and
    (not std::same_as<std::remove_cv_t<Value>, ReadBuffer>)
[[nodiscard]] constexpr StorageRequirements storage_requirements_of(std::size_t count = 1) noexcept
{
    if (not count) { return {}; }
    if (count > SIZE_MAX / sizeof(Value)) { return {SIZE_MAX, alignof(Value)}; }
    return {sizeof(Value) * count, alignof(Value)};
}

template <typename Target>
requires std::same_as<Target, Console>
[[nodiscard]] StorageRequirements storage_requirements_of(const ConsoleOptions & options) noexcept;

template <typename Target>
requires std::same_as<Target, HistoryBuffer>
[[nodiscard]] StorageRequirements storage_requirements_of(HistoryBufferCapacity capacity) noexcept;

template <typename Target>
requires std::same_as<Target, ReadBuffer>
[[nodiscard]] StorageRequirements storage_requirements_of(ReadBufferCapacity capacity) noexcept;

template <>
[[nodiscard]] LCF_CONSOLE_API StorageRequirements storage_requirements_of<Console>(const ConsoleOptions & options) noexcept;

template <>
[[nodiscard]] LCF_CONSOLE_API StorageRequirements storage_requirements_of<HistoryBuffer>(HistoryBufferCapacity capacity) noexcept;

template <>
[[nodiscard]] LCF_CONSOLE_API StorageRequirements storage_requirements_of<ReadBuffer>(ReadBufferCapacity capacity) noexcept;

namespace details {

[[nodiscard]] constexpr StorageRequirements container_overhead(std::size_t count) noexcept
{
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL != 0
    // MSVC allocates a two-pointer iterator proxy per container, even when empty.
    return storage_requirements_of<void *>(2u * count);
#else
    (void)count;
    return {};
#endif
}

} // namespace details

} // namespace lcf::console
