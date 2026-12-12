#pragma once

#include <console/config/defaults.h>
#include <console/config/macros.h>
#include <console/declarations/enums.h>
#include <console/utils/AnyWakeableRef.h>

#include <array>
#include <cassert>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>
#include <utility>

LCF_CONSOLE_EXPORT
namespace lcf::console {

class ConsoleOptions
{
    using Self = ConsoleOptions;
    static constexpr std::size_t k_wake_target_count = 2u;
public:
    constexpr ~ConsoleOptions() noexcept = default;
    constexpr ConsoleOptions() noexcept = default;
    constexpr ConsoleOptions(const ConsoleOptions &) = default;
    constexpr ConsoleOptions(ConsoleOptions &&) noexcept = default;
    constexpr ConsoleOptions & operator=(const ConsoleOptions &) = default;
    constexpr ConsoleOptions & operator=(ConsoleOptions &&) noexcept = default;
public:
    constexpr Self & setMaxLines(std::size_t max_lines) noexcept { m_max_lines = max_lines; return *this; }
    constexpr Self & setTextBufferBytes(std::size_t bytes) noexcept { m_text_buffer_bytes = bytes; return *this; }
    constexpr Self & setMaxRuns(std::size_t max_runs) noexcept { m_max_runs = max_runs; return *this; }
    constexpr Self & setHistoryCapacity(std::size_t capacity) noexcept { m_history_capacity = capacity; return *this; }
    constexpr Self & setMaxInputBytes(std::size_t bytes) noexcept { m_max_input_bytes = bytes; return *this; }
    constexpr Self & setSubmittedQueueCapacity(std::size_t capacity) noexcept { m_submitted_queue_capacity = capacity; return *this; }
    constexpr Self & setInputPrompt(std::string_view prompt) { m_input_prompt.assign(prompt); return *this; }
    constexpr Self & addRedirectStreams(StandardStreamFlags standard_stream_flags) noexcept { m_redirect_stream_flags |= standard_stream_flags; return *this; }
    constexpr Self & addFlags(ConsoleFlags flags) noexcept { m_flags |= flags; return *this; }
    constexpr Self & setWakeTarget(WakeTargetKind wake_target_kind, AnyWakeableRef wake_target) noexcept
    {
        const std::size_t index = std::to_underlying(wake_target_kind);
        assert(index < m_wake_targets.size());
        m_wake_targets[index] = wake_target;
        return *this;
    }
    template <WakeTargetKind wake_target_kind>
    constexpr Self & setWakeTarget(AnyWakeableRef wake_target) noexcept
    {
        std::get<std::to_underlying(wake_target_kind)>(m_wake_targets) = wake_target;
        return *this;
    }
    constexpr Self & setMemoryResource(std::pmr::memory_resource & resource) noexcept { m_memory_resource_p = std::addressof(resource); return *this; }
public:
    [[nodiscard]] constexpr std::size_t getMaxLines() const noexcept { return m_max_lines; }
    [[nodiscard]] constexpr std::size_t getTextBufferBytes() const noexcept { return m_text_buffer_bytes; }
    [[nodiscard]] constexpr std::size_t getMaxRuns() const noexcept { return m_max_runs; }
    [[nodiscard]] constexpr std::size_t getHistoryCapacity() const noexcept { return m_history_capacity; }
    [[nodiscard]] constexpr std::size_t getMaxInputBytes() const noexcept { return m_max_input_bytes; }
    [[nodiscard]] constexpr std::size_t getSubmittedQueueCapacity() const noexcept { return m_submitted_queue_capacity; }
    [[nodiscard]] constexpr std::string_view getInputPrompt() const noexcept { return m_input_prompt; }
    [[nodiscard]] constexpr StandardStreamFlags getRedirectStreams() const noexcept { return m_redirect_stream_flags; }
    [[nodiscard]] constexpr ConsoleFlags getFlags() const noexcept { return m_flags; }
    template <WakeTargetKind wake_target_kind>
    [[nodiscard]] constexpr AnyWakeableRef getWakeTarget() const noexcept { return std::get<std::to_underlying(wake_target_kind)>(m_wake_targets); }
    [[nodiscard]] constexpr AnyWakeableRef getWakeTarget(WakeTargetKind wake_target_kind) const noexcept
    {
        const std::size_t index = std::to_underlying(wake_target_kind);
        assert(index < m_wake_targets.size());
        return m_wake_targets[index];
    }
    [[nodiscard]] std::pmr::memory_resource & getMemoryResource() const noexcept
    { return m_memory_resource_p ? *m_memory_resource_p : *std::pmr::get_default_resource(); }
private:
    std::size_t m_max_lines = config::k_default_max_lines;
    std::size_t m_text_buffer_bytes = config::k_default_text_buffer_bytes;
    std::size_t m_max_runs = config::k_default_max_runs;
    std::size_t m_history_capacity = config::k_default_history_capacity;
    std::size_t m_max_input_bytes = config::k_default_max_input_bytes;
    std::size_t m_submitted_queue_capacity = config::k_default_submitted_queue_capacity;
    std::string m_input_prompt {config::k_default_input_prompt};
    StandardStreamFlags m_redirect_stream_flags = config::k_default_redirect_streams;
    ConsoleFlags m_flags = config::k_default_console_flags;
    std::array<AnyWakeableRef, k_wake_target_count> m_wake_targets {};
    std::pmr::memory_resource * m_memory_resource_p = nullptr;
};

} // namespace lcf::console
