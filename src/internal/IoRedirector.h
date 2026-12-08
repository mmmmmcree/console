#pragma once

#include <console/declarations/enums.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <system_error>

namespace lcf::console::details {

struct IoRedirectCallbacks
{
    void emitOutput(StreamKind stream, std::string_view chunk) const noexcept
    { if (m_on_output) { m_on_output(stream, chunk); } }

    void emitParentStdin(std::string_view line) const noexcept
    { if (m_on_parent_stdin) { m_on_parent_stdin(line); } }

    std::move_only_function<void(StreamKind, std::string_view) const noexcept> m_on_output {};
    std::move_only_function<void(std::string_view) const noexcept> m_on_parent_stdin {};
};

// Zero-thread externally driven OS stream redirector and wakeup primitive.
// Implemented per platform without virtual dispatch via private PlatformState composition.
class IoRedirector
{
public:
    using clock_t = std::chrono::steady_clock;
public:
    IoRedirector();
    ~IoRedirector() noexcept;
    IoRedirector(const IoRedirector &) = delete;
    IoRedirector & operator=(const IoRedirector &) = delete;
public:
    [[nodiscard]] std::error_code attach(StandardStreamFlags streams, ConsoleFlags behavior_flags, IoRedirectCallbacks callbacks) noexcept;
    void detach() noexcept;
    [[nodiscard]] bool isAttached() const noexcept { return m_attached.load(std::memory_order_acquire); }
    void setMirrorToOriginal(bool enabled) noexcept { m_mirror.store(enabled, std::memory_order_release); }
    void setForwardParentStdin(bool enabled) noexcept { m_forward_parent_stdin.store(enabled, std::memory_order_release); }
    [[nodiscard]] std::error_code writeStdin(std::string_view utf8_bytes) noexcept;

    [[nodiscard]] bool pollOne() noexcept;
    [[nodiscard]] bool hasPending() const noexcept;
    [[nodiscard]] std::error_code waitUntil(clock_t::time_point deadline) noexcept;
    void wake() noexcept;
    [[nodiscard]] bool consumeWakeFlag() noexcept;
private:
    struct PlatformState;
    [[nodiscard]] bool isForwardingParentStdin() const noexcept
    { return m_parent_stdin_available and m_forward_parent_stdin.load(std::memory_order_acquire); }
private:
    IoRedirectCallbacks m_callbacks {};
    std::atomic<bool> m_attached {false};
    std::atomic<bool> m_mirror {false};
    std::atomic<bool> m_forward_parent_stdin {false};
    std::atomic<bool> m_wake_flag {false};
    StandardStreamFlags m_active_streams = StandardStreamFlags::eNone;
    bool m_parent_stdin_available = false;
    std::mutex m_stdin_mutex {};
    std::unique_ptr<PlatformState> m_platform_up {};
};

} // namespace lcf::console::details
