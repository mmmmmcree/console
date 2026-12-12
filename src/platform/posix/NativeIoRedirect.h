#pragma once

#include "platform/io_redirect_common.h"

#include <console/declarations/enums.h>
#include <console/utils/enum_flags.h>

#include <poll.h>

#include <array>
#include <cstddef>
#include <span>

namespace lcf::console::details {

inline constexpr std::size_t k_max_poll_fds = k_output_channel_count + 2u;

struct PosixOutputChannel
{
    void close() noexcept;

    int m_orig_fd = -1;
    int m_read_fd = -1;
    bool m_eof = false;
};

struct PosixStdinChannel
{
    int m_orig_fd = -1;
    int m_write_fd = -1;
    bool m_original_available = false;
    PendingLineBuffer m_pending_line {};
};

class PosixWakePipe
{
public:
    PosixWakePipe() noexcept { this->init(); }
    ~PosixWakePipe() noexcept { this->close(); }
    PosixWakePipe(const PosixWakePipe &) = delete;
    PosixWakePipe & operator=(const PosixWakePipe &) = delete;
public:
    void signal() const noexcept;
    void drain() const noexcept;
    [[nodiscard]] int getReadFd() const noexcept { return m_read_fd; }
private:
    void init() noexcept;
    void close() noexcept;
private:
    int m_read_fd = -1;
    int m_write_fd = -1;
};

struct NativeIoRedirect
{
    [[nodiscard]] bool canForwardOriginalStdin(ConsoleFlags console_flags) const noexcept
    { return has_flags(console_flags, ConsoleFlags::eForwardOriginalStdin) and m_stdin.m_original_available and m_stdin.m_orig_fd >= 0; }
    [[nodiscard]] bool readOutputPipe(
        PosixOutputChannel & channel, StreamKind stream_kind,
        const IoRedirectCallbacks & callbacks, bool mirror_original) noexcept;
    [[nodiscard]] bool readOriginalStdin(const IoRedirectCallbacks & callbacks) noexcept;
    [[nodiscard]] nfds_t collectPollFds(
        std::span<pollfd, k_max_poll_fds> poll_fds, bool include_wake, ConsoleFlags console_flags) const noexcept;
    std::array<PosixOutputChannel, k_output_channel_count> m_outputs {};
    PosixStdinChannel m_stdin {};
    PosixWakePipe m_wake_pipe {};
};

} // namespace lcf::console::details
