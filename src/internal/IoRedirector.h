#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string_view>
#include <system_error>

namespace lcf::console::details {

struct IoRedirectCallbacks
{
    void emitOutput(StreamKind stream, std::string_view chunk) const noexcept
    { if (m_on_output) { m_on_output(m_context_p, stream, chunk); } }

    void emitParentStdin(std::string_view line) const noexcept
    { if (m_on_parent_stdin) { m_on_parent_stdin(m_context_p, line); } }

    void * m_context_p = nullptr;
    void(*m_on_output)(void *, StreamKind, std::string_view) noexcept = nullptr;
    void(*m_on_parent_stdin)(void *, std::string_view) noexcept = nullptr;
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
    std::error_code attach(ConsoleFlags flags, IoRedirectCallbacks callbacks) noexcept;
    void detach() noexcept;
    bool isAttached() const noexcept { return m_attached.load(std::memory_order_acquire); }
    void setMirrorToOriginal(bool enabled) noexcept { m_mirror.store(enabled, std::memory_order_release); }
    bool isMirroringOriginal() const noexcept { return m_mirror.load(std::memory_order_acquire); }
    std::error_code writeStdin(std::string_view utf8_bytes) noexcept;

    bool pollOne() noexcept;
    bool hasPending() const noexcept;
    std::error_code waitUntil(clock_t::time_point deadline) noexcept;
    void wake() noexcept;
    bool consumeWakeFlag() noexcept;
private:
    struct PlatformState;
private:
    IoRedirectCallbacks m_callbacks {};
    std::atomic<bool> m_attached {false};
    std::atomic<bool> m_mirror {true};
    std::atomic<bool> m_wake_flag {false};
    ConsoleFlags m_active_flags = ConsoleFlags::eNone;
    bool m_forward_parent_stdin = false;
    std::mutex m_stdin_mutex {};
    std::unique_ptr<PlatformState> m_platform_up {};
};

} // namespace lcf::console::details
