#pragma once

#include <console/config/defaults.h>
#include <console/config/macros.h>
#include <console/declarations/concepts.h>
#include <console/declarations/enums.h>
#include <console/declarations/structs.h>
#include <console/export.h>
#include <console/utils/AnyWakeableRef.h>

#include <array>
#include <concepts>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

LCF_CONSOLE_EXPORT
namespace lcf::console {

class ConsoleOptions
{
    using Self = ConsoleOptions;
public:
    ~ConsoleOptions() noexcept = default;
    ConsoleOptions() noexcept = default;
    ConsoleOptions(const ConsoleOptions &) = default;
    ConsoleOptions(ConsoleOptions &&) noexcept = default;
    ConsoleOptions & operator=(const ConsoleOptions &) = default;
    ConsoleOptions & operator=(ConsoleOptions &&) noexcept = default;
public:
    constexpr Self & setMaxLines(std::size_t max_lines) noexcept { m_max_lines = max_lines; return *this; }
    constexpr Self & setTextBufferBytes(std::size_t bytes) noexcept { m_text_buffer_bytes = bytes; return *this; }
    constexpr Self & setMaxRuns(std::size_t max_runs) noexcept { m_max_runs = max_runs; return *this; }
    constexpr Self & setHistoryCapacity(std::size_t capacity) noexcept { m_history_capacity = capacity; return *this; }
    constexpr Self & setMaxInputBytes(std::size_t bytes) noexcept { m_max_input_bytes = bytes; return *this; }
    constexpr Self & setSubmittedQueueCapacity(std::size_t capacity) noexcept { m_submitted_queue_capacity = capacity; return *this; }
    Self & setInputPrompt(std::string_view prompt) { m_input_prompt.assign(prompt); return *this; }
    constexpr Self & addFlags(ConsoleFlags flags) noexcept { m_flags |= flags; return *this; }
    Self & setWakeTarget(WakeTargetKind kind, AnyWakeableRef wake_target) noexcept
    {
        m_wake_targets[std::to_underlying(kind)] = wake_target;
        return *this;
    }
    template <wakeable_c Target>
    requires (not std::same_as<std::remove_cv_t<Target>, AnyWakeableRef>) and (not std::is_const_v<Target>)
    Self & setWakeTarget(WakeTargetKind kind, Target & wake_target) noexcept { return this->setWakeTarget(kind, AnyWakeableRef {wake_target}); }
    template <WakeTargetKind kind>
    Self & setWakeTarget(AnyWakeableRef wake_target) noexcept
    {
        std::get<std::to_underlying(kind)>(m_wake_targets) = wake_target;
        return *this;
    }
    template <WakeTargetKind kind, wakeable_c Target>
    requires (not std::same_as<std::remove_cv_t<Target>, AnyWakeableRef>) and (not std::is_const_v<Target>)
    Self & setWakeTarget(Target & wake_target) noexcept { return this->setWakeTarget<kind>(AnyWakeableRef {wake_target}); }
    Self & setMemoryResource(std::pmr::memory_resource & resource) noexcept { m_memory_resource_p = std::addressof(resource); return *this; }
public:
    LCF_CONSOLE_API StorageRequirements getStorageRequirements() const noexcept;
    constexpr std::size_t getMaxLines() const noexcept { return m_max_lines; }
    constexpr std::size_t getTextBufferBytes() const noexcept { return m_text_buffer_bytes; }
    constexpr std::size_t getMaxRuns() const noexcept { return m_max_runs; }
    constexpr std::size_t getHistoryCapacity() const noexcept { return m_history_capacity; }
    constexpr std::size_t getMaxInputBytes() const noexcept { return m_max_input_bytes; }
    constexpr std::size_t getSubmittedQueueCapacity() const noexcept { return m_submitted_queue_capacity; }
    std::string_view getInputPrompt() const noexcept { return m_input_prompt; }
    constexpr ConsoleFlags getFlags() const noexcept { return m_flags; }
    template <WakeTargetKind kind>
    AnyWakeableRef getWakeTarget() const noexcept { return std::get<std::to_underlying(kind)>(m_wake_targets); }
    AnyWakeableRef getWakeTarget(WakeTargetKind kind) const noexcept { return m_wake_targets[std::to_underlying(kind)]; }
    std::pmr::memory_resource & getMemoryResource() const noexcept { return *m_memory_resource_p; }
private:
    std::size_t m_max_lines = config::k_default_max_lines;
    std::size_t m_text_buffer_bytes = config::k_default_text_buffer_bytes;
    std::size_t m_max_runs = config::k_default_max_runs;
    std::size_t m_history_capacity = config::k_default_history_capacity;
    std::size_t m_max_input_bytes = config::k_default_max_input_bytes;
    std::size_t m_submitted_queue_capacity = config::k_default_submitted_queue_capacity;
    std::string m_input_prompt {config::k_default_input_prompt};
    ConsoleFlags m_flags = config::k_default_console_flags;
    std::array<AnyWakeableRef, 2> m_wake_targets {};
    std::pmr::memory_resource * m_memory_resource_p = std::pmr::get_default_resource();
};

} // namespace lcf::console
