#pragma once

#include "platform/IoRedirectBackend.h"
#include "platform/io_redirect_common.h"

#include <console/declarations/enums.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>
#include <system_error>

namespace lcf::console::details {

// Zero-thread externally driven OS stream redirector and wakeup primitive.
class IoRedirector
{
public:
    using clock_t = std::chrono::steady_clock;
public:
    explicit IoRedirector(const std::atomic<std::uint8_t> & console_flags) noexcept : m_console_flags(console_flags) {}
    ~IoRedirector() noexcept { this->detach(); }
    IoRedirector(const IoRedirector &) = delete;
    IoRedirector & operator=(const IoRedirector &) = delete;
public:
    std::error_code attach(StandardStreamFlags standard_stream_flags, IoRedirectCallbacks callbacks) noexcept;
    void detach() noexcept;
    StandardStreamFlags getAttachedStandardStreams() const noexcept { return m_active_stream_flags.load(); }
    bool isAttached() const noexcept { return this->getAttachedStandardStreams() != StandardStreamFlags::eNone; }
    std::error_code writeStdin(std::string_view utf8_bytes, bool append_newline = false) noexcept;
    bool drainReadyIo() noexcept;
    bool canWait() const noexcept;
    std::error_code wait() noexcept;
    std::error_code waitUntil(clock_t::time_point deadline) noexcept;
    void wake() noexcept;
private:
    ConsoleFlags getFlags() const noexcept { return static_cast<ConsoleFlags>(m_console_flags.load()); }
    bool hasPendingIo() const noexcept;
    std::error_code waitImpl(std::optional<clock_t::time_point> deadline) noexcept;
private:
    IoRedirectCallbacks m_callbacks {};
    const std::atomic<std::uint8_t> & m_console_flags;
    std::atomic<StandardStreamFlags> m_active_stream_flags {StandardStreamFlags::eNone};
    std::atomic<bool> m_wake_pending {false};
    std::mutex m_stdin_mutex {};
    IoRedirectBackend m_backend {};
};

} // namespace lcf::console::details
