#include "internal/IoRedirector.h"

#include "platform/io_redirect_common.h"

#include <console/core/error.h>

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#if defined(__linux__)
    #include <sys/eventfd.h>
#endif

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <limits>
#include <mutex>
#include <string>

namespace lcf::console::details {

namespace {

constexpr std::array<int, 2> k_output_fds {STDOUT_FILENO, STDERR_FILENO};

struct PosixOutputChannel
{
    int m_orig_fd = -1;
    int m_read_fd = -1;
    bool m_eof = false;
};

void close_fd(int & fd) noexcept
{
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

void write_all_fd(int fd, std::string_view bytes) noexcept
{
    if (fd < 0 or bytes.empty()) { return; }
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const ssize_t n = ::write(fd, bytes.data() + offset, bytes.size() - offset);
        if (n < 0) {
            if (errno == EINTR) { continue; }
            break;
        }
        if (n == 0) { break; }
        offset += static_cast<std::size_t>(n);
    }
}

void set_cloexec(int fd) noexcept
{
    if (fd < 0) { return; }
    const int flags = ::fcntl(fd, F_GETFD);
    if (flags >= 0) { (void)::fcntl(fd, F_SETFD, flags | FD_CLOEXEC); }
}

void set_nonblock(int fd) noexcept
{
    if (fd < 0) { return; }
    const int flags = ::fcntl(fd, F_GETFL);
    if (flags >= 0) { (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK); }
}

void init_wake_fds(int & read_fd, int & write_fd) noexcept
{
#if defined(__linux__)
    read_fd = ::eventfd(0u, EFD_NONBLOCK | EFD_CLOEXEC);
    write_fd = read_fd;
#else
    int p[2] {-1, -1};
    if (::pipe(p) != 0) { return; }
    set_cloexec(p[0]);
    set_cloexec(p[1]);
    set_nonblock(p[0]);
    set_nonblock(p[1]);
    read_fd = p[0];
    write_fd = p[1];
#endif
}

void signal_wake_fd(int write_fd) noexcept
{
    if (write_fd < 0) { return; }
#if defined(__linux__)
    const std::uint64_t one = 1u;
    const ssize_t n = ::write(write_fd, &one, sizeof(one));
    (void)n;
#else
    const char b = 1;
    const ssize_t n = ::write(write_fd, &b, 1u);
    (void)n;
#endif
}

void drain_wake_fd(int read_fd) noexcept
{
    if (read_fd < 0) { return; }
#if defined(__linux__)
    std::uint64_t val = 0;
    while (::read(read_fd, &val, sizeof(val)) > 0) {}
#else
    std::array<char, 64> drain {};
    while (::read(read_fd, drain.data(), drain.size()) > 0) {}
#endif
}

bool attach_output_channel(std::size_t idx, PosixOutputChannel & channel) noexcept
{
    const int target_fd = k_output_fds[idx];
    const int saved_fd = ::dup(target_fd);
    set_cloexec(saved_fd);
    int p[2] {-1, -1};
    if (::pipe(p) != 0) {
        if (saved_fd >= 0) { ::close(saved_fd); }
        return false;
    }
    set_cloexec(p[0]);
    set_nonblock(p[0]);
    if (::dup2(p[1], target_fd) < 0) {
        ::close(p[0]);
        ::close(p[1]);
        if (saved_fd >= 0) { ::close(saved_fd); }
        return false;
    }
    ::close(p[1]);
    std::setvbuf(standard_output_c_stream(idx), nullptr, _IONBF, 0);
    channel.m_orig_fd = saved_fd;
    channel.m_read_fd = p[0];
    channel.m_eof = false;
    return true;
}

bool attach_stdin_channel(int & orig_fd, int & write_fd, bool forward_requested, bool & forward_enabled) noexcept
{
    const int saved_fd = ::dup(STDIN_FILENO);
    set_cloexec(saved_fd);
    int p[2] {-1, -1};
    if (::pipe(p) != 0) {
        if (saved_fd >= 0) { ::close(saved_fd); }
        return false;
    }
    set_cloexec(p[1]);
    if (::dup2(p[0], STDIN_FILENO) < 0) {
        ::close(p[0]);
        ::close(p[1]);
        if (saved_fd >= 0) { ::close(saved_fd); }
        return false;
    }
    ::close(p[0]);
    std::clearerr(stdin);
    std::cin.clear();
    orig_fd = saved_fd;
    write_fd = p[1];
    forward_enabled = forward_requested and saved_fd >= 0 and ::isatty(saved_fd) == 1;
    if (forward_enabled) { set_nonblock(orig_fd); }
    return true;
}

void restore_target_fd(int orig_fd, int target_fd) noexcept
{
    if (orig_fd >= 0) { (void)::dup2(orig_fd, target_fd); }
    else { (void)::close(target_fd); }
}

bool read_pipe_once(
    PosixOutputChannel & channel, StreamKind stream,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept
{
    if (channel.m_read_fd < 0 or channel.m_eof) { return false; }
    std::array<char, 4096> buf {};
    const ssize_t n = ::read(channel.m_read_fd, buf.data(), buf.size());
    if (n > 0) {
        const std::string_view chunk {buf.data(), static_cast<std::size_t>(n)};
        if (callbacks.m_on_output) { callbacks.m_on_output(callbacks.m_context_p, stream, chunk); }
        if (mirror.load(std::memory_order_acquire)) { write_all_fd(channel.m_orig_fd, chunk); }
        return true;
    }
    if (n == 0) { channel.m_eof = true; }
    return false;
}

bool read_parent_stdin_once(
    int orig_stdin_fd, bool & forward_enabled, std::string & pending_line,
    const IoRedirectCallbacks & callbacks) noexcept
{
    if (orig_stdin_fd < 0) { return false; }
    std::array<char, 256> buf {};
    const ssize_t n = ::read(orig_stdin_fd, buf.data(), buf.size());
    if (n <= 0) {
        if (n == 0) { forward_enabled = false; }
        return false;
    }
    for (ssize_t i = 0; i < n; ++i) {
        const char c = buf[static_cast<std::size_t>(i)];
        if (c == '\n') {
            if (not pending_line.empty() and pending_line.back() == '\r') { pending_line.pop_back(); }
            if (callbacks.m_on_parent_stdin) { callbacks.m_on_parent_stdin(callbacks.m_context_p, pending_line); }
            pending_line.clear();
        } else {
            pending_line.push_back(c);
        }
    }
    return true;
}

class PosixIoRedirector final : public IoRedirector
{
public:
    PosixIoRedirector() noexcept
    {
        init_wake_fds(m_wake_read_fd, m_wake_write_fd);
    }

    ~PosixIoRedirector() noexcept override
    {
        this->detach();
        const bool same_wake_fd = (m_wake_write_fd == m_wake_read_fd);
        close_fd(m_wake_read_fd);
        if (same_wake_fd) { m_wake_write_fd = -1; }
        else { close_fd(m_wake_write_fd); }
    }

    std::error_code attach(ConsoleFlags flags, IoRedirectCallbacks callbacks) noexcept override
    {
        if (m_attached.load(std::memory_order_acquire)) { return make_error_code(errc::already_attached); }
        m_callbacks = callbacks;
        m_mirror.store(has_flags(flags, ConsoleFlags::eMirrorOriginalStreams), std::memory_order_release);
        flush_standard_output_streams();

        for (std::size_t i = 0; i < m_outputs.size(); ++i) {
            const ConsoleFlags bit = output_channel_flag(i);
            if (not has_flags(flags, bit)) { continue; }
            if (not attach_output_channel(i, m_outputs[i])) {
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            m_active_flags |= bit;
        }

        if (has_flags(flags, ConsoleFlags::eRedirectStdin)) {
            const bool forward_req = has_flags(flags, ConsoleFlags::eForwardOriginalStdin);
            if (not attach_stdin_channel(m_orig_stdin_fd, m_stdin_write_fd, forward_req, m_forward_parent_stdin)) {
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            m_active_flags |= ConsoleFlags::eRedirectStdin;
        }

        m_attached.store(true, std::memory_order_release);
        return {};
    }

    void detach() noexcept override
    {
        if (not m_attached.exchange(false, std::memory_order_acq_rel) and m_active_flags == ConsoleFlags::eNone) {
            return;
        }
        flush_standard_output_streams();
        m_forward_parent_stdin = false;

        for (std::size_t i = 0; i < m_outputs.size(); ++i) {
            if (not has_flags(m_active_flags, output_channel_flag(i))) { continue; }
            restore_target_fd(m_outputs[i].m_orig_fd, k_output_fds[i]);
        }
        if (has_flags(m_active_flags, ConsoleFlags::eRedirectStdin)) {
            {
                std::scoped_lock lock {m_stdin_mutex};
                close_fd(m_stdin_write_fd);
            }
            restore_target_fd(m_orig_stdin_fd, STDIN_FILENO);
        }
        m_active_flags = ConsoleFlags::eNone;

        // Drain any remaining bytes buffered in the pipes now that write ends are closed.
        for (std::size_t i = 0; i < m_outputs.size(); ++i) {
            while (read_pipe_once(m_outputs[i], static_cast<StreamKind>(i), m_callbacks, m_mirror)) {}
            close_fd(m_outputs[i].m_read_fd);
            close_fd(m_outputs[i].m_orig_fd);
        }
        close_fd(m_orig_stdin_fd);
        m_pending_parent_line.clear();
        this->wake();
    }

    bool isAttached() const noexcept override { return m_attached.load(std::memory_order_acquire); }
    void setMirrorToOriginal(bool enabled) noexcept override { m_mirror.store(enabled, std::memory_order_release); }
    bool isMirroringOriginal() const noexcept override { return m_mirror.load(std::memory_order_acquire); }

    std::error_code writeStdin(std::string_view utf8_bytes) noexcept override
    {
        if (utf8_bytes.empty()) { return {}; }
        std::scoped_lock lock {m_stdin_mutex};
        if (m_stdin_write_fd < 0) { return make_error_code(errc::not_attached); }
        std::size_t offset = 0;
        while (offset < utf8_bytes.size()) {
            const ssize_t n = ::write(m_stdin_write_fd, utf8_bytes.data() + offset, utf8_bytes.size() - offset);
            if (n < 0) {
                if (errno == EINTR) { continue; }
                return make_error_code(errc::io_write_failed);
            }
            if (n == 0) { return make_error_code(errc::io_write_failed); }
            offset += static_cast<std::size_t>(n);
        }
        return {};
    }

    bool pollOne() noexcept override
    {
        for (std::size_t i = 0; i < m_outputs.size(); ++i) {
            if (read_pipe_once(m_outputs[i], static_cast<StreamKind>(i), m_callbacks, m_mirror)) { return true; }
        }
        if (m_forward_parent_stdin) {
            return read_parent_stdin_once(m_orig_stdin_fd, m_forward_parent_stdin, m_pending_parent_line, m_callbacks);
        }
        return false;
    }

    bool hasPending() const noexcept override
    {
        if (m_wake_flag.load(std::memory_order_acquire)) { return true; }
        std::array<pollfd, 3> pfds {};
        nfds_t count = 0;
        for (const auto & ch : m_outputs) {
            if (ch.m_read_fd >= 0 and not ch.m_eof) { pfds[count++] = {.fd = ch.m_read_fd, .events = POLLIN, .revents = 0}; }
        }
        if (m_forward_parent_stdin and m_orig_stdin_fd >= 0) {
            pfds[count++] = {.fd = m_orig_stdin_fd, .events = POLLIN, .revents = 0};
        }
        if (count == 0u) { return false; }
        const int ready = ::poll(pfds.data(), count, 0);
        if (ready <= 0) { return false; }
        for (nfds_t i = 0; i < count; ++i) {
            if (pfds[i].revents & POLLIN) { return true; }
        }
        return false;
    }

    std::error_code waitUntil(clock_t::time_point deadline) noexcept override
    {
        if (this->consumeWakeFlag() or this->hasPending()) { return {}; }

        std::array<pollfd, 4> pfds {};
        nfds_t count = 0;
        if (m_wake_read_fd >= 0) { pfds[count++] = {.fd = m_wake_read_fd, .events = POLLIN, .revents = 0}; }
        for (const auto & ch : m_outputs) {
            if (ch.m_read_fd >= 0 and not ch.m_eof) { pfds[count++] = {.fd = ch.m_read_fd, .events = POLLIN, .revents = 0}; }
        }
        if (m_forward_parent_stdin and m_orig_stdin_fd >= 0) {
            pfds[count++] = {.fd = m_orig_stdin_fd, .events = POLLIN, .revents = 0};
        }
        if (count == 0u) { return {}; }

        for (;;) {
            const int timeout_ms = compute_wait_timeout_ms<int>(deadline, -1, std::numeric_limits<int>::max());
            const int ready = ::poll(pfds.data(), count, timeout_ms);
            if (ready < 0) {
                if (errno == EINTR) { continue; }
                break;
            }
            if (ready > 0 and m_wake_read_fd >= 0 and (pfds[0].revents & POLLIN)) {
                (void)this->consumeWakeFlag();
            }
            break;
        }
        return {};
    }

    void wake() noexcept override
    {
        m_wake_flag.store(true, std::memory_order_release);
        signal_wake_fd(m_wake_write_fd);
    }

    bool consumeWakeFlag() noexcept override
    {
        drain_wake_fd(m_wake_read_fd);
        return m_wake_flag.exchange(false, std::memory_order_acq_rel);
    }
private:
    IoRedirectCallbacks m_callbacks {};
    std::atomic<bool> m_attached {false};
    std::atomic<bool> m_mirror {true};
    std::atomic<bool> m_wake_flag {false};
    ConsoleFlags m_active_flags = ConsoleFlags::eNone;
    bool m_forward_parent_stdin = false;
    std::array<PosixOutputChannel, 2> m_outputs {};
    int m_orig_stdin_fd = -1;
    int m_stdin_write_fd = -1;
    int m_wake_read_fd = -1;
    int m_wake_write_fd = -1;
    std::mutex m_stdin_mutex {};
    std::string m_pending_parent_line {};
};

} // namespace

std::unique_ptr<IoRedirector> IoRedirector::create()
{
    return std::make_unique<PosixIoRedirector>();
}

} // namespace lcf::console::details
