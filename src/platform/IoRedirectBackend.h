#pragma once

#include "NativeIoRedirect.h"
#include "platform/io_redirect_common.h"

#include <console/declarations/enums.h>

#include <chrono>
#include <cstddef>
#include <expected>
#include <mutex>
#include <optional>
#include <string_view>
#include <system_error>

namespace lcf::console::details {

class IoRedirectBackend
{
public:
    using clock_t = std::chrono::steady_clock;
    IoRedirectBackend() noexcept;
    ~IoRedirectBackend() noexcept;
    IoRedirectBackend(const IoRedirectBackend &) = delete;
    IoRedirectBackend & operator=(const IoRedirectBackend &) = delete;
public:
    [[nodiscard]] std::error_code attachOutput(std::size_t channel_index) noexcept;
    [[nodiscard]] std::error_code attachStdin() noexcept;
    void detach(
        StandardStreamFlags active_stream_flags, std::mutex & stdin_mutex,
        const IoRedirectCallbacks & callbacks, ConsoleFlags console_flags) noexcept;
    [[nodiscard]] std::error_code writeStdin(std::string_view utf8_bytes) noexcept;
    [[nodiscard]] bool readReadyIo(const IoRedirectCallbacks & callbacks, ConsoleFlags console_flags) noexcept;
    [[nodiscard]] bool hasPendingIo(ConsoleFlags console_flags) const noexcept;
    [[nodiscard]] std::expected<bool, std::error_code> wait(
        std::optional<clock_t::time_point> deadline, ConsoleFlags console_flags) const noexcept;
    void signalWake() const noexcept;
    void resetWake() const noexcept;
private:
    NativeIoRedirect m_native {};
};

} // namespace lcf::console::details
