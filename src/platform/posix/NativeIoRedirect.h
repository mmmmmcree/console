#pragma once

#include "platform/io_redirect_common.h"

#include <console/declarations/enums.h>
#include <console/utils/UniqueHandle.h>
#include <console/utils/enum_flags.h>

#include <poll.h>
#include <unistd.h>

#include <array>
#include <cstddef>
#include <span>

namespace lcf::console::details {

inline constexpr std::size_t k_max_poll_fds = k_output_channel_count + 2u;

struct PosixFdTraits
{
    static constexpr int invalid() noexcept { return -1; }
    static constexpr bool isValid(int fd) noexcept { return fd >= 0; }
    static void close(int fd) noexcept { (void)::close(fd); }
};

using UniqueFd = UniqueHandle<int, PosixFdTraits>;

struct PosixOutputChannel
{
    void close() noexcept
    {
        m_read_fd.reset();
        m_orig_fd.reset();
        m_eof = false;
    }

    UniqueFd m_orig_fd {};
    UniqueFd m_read_fd {};
    bool m_eof = false;
};

struct PosixStdinChannel
{
    UniqueFd m_orig_fd {};
    UniqueFd m_write_fd {};
    bool m_original_available = false;
    PendingLineBuffer m_pending_line {};
};

class PosixWakePipe
{
public:
    PosixWakePipe() noexcept { this->init(); }
    ~PosixWakePipe() noexcept = default;
    PosixWakePipe(const PosixWakePipe &) = delete;
    PosixWakePipe & operator=(const PosixWakePipe &) = delete;
public:
    void signal() const noexcept;
    void drain() const noexcept;
    int getReadFd() const noexcept { return m_read_fd.get(); }
private:
    void init() noexcept;
private:
    UniqueFd m_read_fd {};
#if !defined(LCF_CONSOLE_HAS_EVENTFD)
    UniqueFd m_write_fd {};
#endif
};

struct NativeIoRedirect
{
    bool canReadHostInput(ConsoleFlags console_flags) const noexcept
    { return not has_flags(console_flags, ConsoleFlags::eNoHostInput) and m_stdin.m_original_available and m_stdin.m_orig_fd.isValid(); }
    bool readOutputPipe(
        PosixOutputChannel & channel, StreamKind stream_kind,
        const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept;
    bool readHostInput(const IoRedirectCallbacks & callbacks) noexcept;
    nfds_t collectPollFds(std::span<pollfd, k_max_poll_fds> poll_fds, bool include_wake, ConsoleFlags console_flags) const noexcept;

    std::array<PosixOutputChannel, k_output_channel_count> m_outputs {};
    PosixStdinChannel m_stdin {};
    PosixWakePipe m_wake_pipe {};
};

} // namespace lcf::console::details
