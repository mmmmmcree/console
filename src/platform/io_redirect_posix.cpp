#include "internal/IoRedirector.h"

#include <console/core/error.h>

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#if defined(__linux__)
    #include <sys/eventfd.h>
#endif

#include <algorithm>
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

int compute_poll_timeout_ms(IoRedirector::clock_t::time_point deadline) noexcept
{
    if (deadline == IoRedirector::clock_t::time_point::max()) { return -1; }
    const auto now = IoRedirector::clock_t::now();
    if (deadline <= now) { return 0; }
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(deadline - now).count();
    const auto ms = (us + 999) / 1000;
    return static_cast<int>(std::min<std::int64_t>(ms, std::numeric_limits<int>::max()));
}

class PosixIoRedirector final : public IoRedirector
{
public:
    PosixIoRedirector() noexcept
    {
#if defined(__linux__)
        m_wake_read_fd = ::eventfd(0u, EFD_NONBLOCK | EFD_CLOEXEC);
        m_wake_write_fd = m_wake_read_fd;
#else
        int p[2] {-1, -1};
        if (::pipe(p) == 0) {
            set_cloexec(p[0]);
            set_cloexec(p[1]);
            set_nonblock(p[0]);
            set_nonblock(p[1]);
            m_wake_read_fd = p[0];
            m_wake_write_fd = p[1];
        }
#endif
    }

    ~PosixIoRedirector() noexcept override
    {
        this->detach();
        if (m_wake_read_fd >= 0) { ::close(m_wake_read_fd); }
        if (m_wake_write_fd >= 0 and m_wake_write_fd != m_wake_read_fd) { ::close(m_wake_write_fd); }
        m_wake_read_fd = -1;
        m_wake_write_fd = -1;
    }

    std::error_code attach(
        bool redirect_stdin, bool redirect_stdout, bool redirect_stderr,
        bool mirror_to_original, bool forward_original_stdin,
        IoRedirectCallbacks callbacks) noexcept override
    {
        if (m_attached.load(std::memory_order_acquire)) { return make_error_code(errc::already_attached); }
        m_callbacks = callbacks;
        m_mirror.store(mirror_to_original, std::memory_order_release);

        std::cout.flush();
        std::cerr.flush();
        std::fflush(stdout);
        std::fflush(stderr);

        m_redirect_stdout = redirect_stdout;
        m_redirect_stderr = redirect_stderr;
        m_redirect_stdin = redirect_stdin;

        if (m_redirect_stdout) {
            m_orig_stdout_fd = ::dup(STDOUT_FILENO);
            set_cloexec(m_orig_stdout_fd);
            int p[2] {-1, -1};
            if (::pipe(p) != 0) { this->detach(); return make_error_code(errc::io_redirect_failed); }
            set_cloexec(p[0]);
            set_nonblock(p[0]);
            if (::dup2(p[1], STDOUT_FILENO) < 0) {
                ::close(p[0]);
                ::close(p[1]);
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            ::close(p[1]);
            std::setvbuf(stdout, nullptr, _IONBF, 0);
            m_stdout_read_fd = p[0];
            m_stdout_eof = false;
        }

        if (m_redirect_stderr) {
            m_orig_stderr_fd = ::dup(STDERR_FILENO);
            set_cloexec(m_orig_stderr_fd);
            int p[2] {-1, -1};
            if (::pipe(p) != 0) { this->detach(); return make_error_code(errc::io_redirect_failed); }
            set_cloexec(p[0]);
            set_nonblock(p[0]);
            if (::dup2(p[1], STDERR_FILENO) < 0) {
                ::close(p[0]);
                ::close(p[1]);
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            ::close(p[1]);
            std::setvbuf(stderr, nullptr, _IONBF, 0);
            m_stderr_read_fd = p[0];
            m_stderr_eof = false;
        }

        if (m_redirect_stdin) {
            m_orig_stdin_fd = ::dup(STDIN_FILENO);
            set_cloexec(m_orig_stdin_fd);
            int p[2] {-1, -1};
            if (::pipe(p) != 0) { this->detach(); return make_error_code(errc::io_redirect_failed); }
            set_cloexec(p[1]);
            if (::dup2(p[0], STDIN_FILENO) < 0) {
                ::close(p[0]);
                ::close(p[1]);
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            ::close(p[0]);
            std::clearerr(stdin);
            std::cin.clear();
            m_stdin_write_fd = p[1];
            m_forward_parent_stdin = forward_original_stdin and m_orig_stdin_fd >= 0 and ::isatty(m_orig_stdin_fd) == 1;
            if (m_forward_parent_stdin) { set_nonblock(m_orig_stdin_fd); }
        }

        m_attached.store(true, std::memory_order_release);
        return {};
    }

    void detach() noexcept override
    {
        if (not m_attached.exchange(false, std::memory_order_acq_rel)
            and m_stdout_read_fd < 0 and m_stderr_read_fd < 0 and m_stdin_write_fd < 0) {
            return;
        }

        std::cout.flush();
        std::cerr.flush();
        std::fflush(stdout);
        std::fflush(stderr);

        m_forward_parent_stdin = false;

        if (m_redirect_stdout) {
            if (m_orig_stdout_fd >= 0) { (void)::dup2(m_orig_stdout_fd, STDOUT_FILENO); }
            else { (void)::close(STDOUT_FILENO); }
            m_redirect_stdout = false;
        }
        if (m_redirect_stderr) {
            if (m_orig_stderr_fd >= 0) { (void)::dup2(m_orig_stderr_fd, STDERR_FILENO); }
            else { (void)::close(STDERR_FILENO); }
            m_redirect_stderr = false;
        }
        if (m_redirect_stdin) {
            {
                std::scoped_lock lock {m_stdin_mutex};
                if (m_stdin_write_fd >= 0) { ::close(m_stdin_write_fd); m_stdin_write_fd = -1; }
            }
            if (m_orig_stdin_fd >= 0) { (void)::dup2(m_orig_stdin_fd, STDIN_FILENO); }
            else { (void)::close(STDIN_FILENO); }
            m_redirect_stdin = false;
        }

        // Drain any remaining bytes buffered in the pipes now that write ends are closed.
        while (this->readPipeOnce(m_stdout_read_fd, m_orig_stdout_fd, m_stdout_eof, StreamKind::eStdout)) {}
        while (this->readPipeOnce(m_stderr_read_fd, m_orig_stderr_fd, m_stderr_eof, StreamKind::eStderr)) {}

        if (m_stdout_read_fd >= 0) { ::close(m_stdout_read_fd); m_stdout_read_fd = -1; }
        if (m_stderr_read_fd >= 0) { ::close(m_stderr_read_fd); m_stderr_read_fd = -1; }
        if (m_orig_stdout_fd >= 0) { ::close(m_orig_stdout_fd); m_orig_stdout_fd = -1; }
        if (m_orig_stderr_fd >= 0) { ::close(m_orig_stderr_fd); m_orig_stderr_fd = -1; }
        if (m_orig_stdin_fd >= 0) { ::close(m_orig_stdin_fd); m_orig_stdin_fd = -1; }
        m_pending_parent_line.clear();
        this->wake();
    }

    bool isAttached() const noexcept override { return m_attached.load(std::memory_order_acquire); }
    void setMirrorToOriginal(bool enabled) noexcept override { m_mirror.store(enabled, std::memory_order_release); }
    bool mirrorsToOriginal() const noexcept override { return m_mirror.load(std::memory_order_acquire); }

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
        if (this->readPipeOnce(m_stdout_read_fd, m_orig_stdout_fd, m_stdout_eof, StreamKind::eStdout)) { return true; }
        if (this->readPipeOnce(m_stderr_read_fd, m_orig_stderr_fd, m_stderr_eof, StreamKind::eStderr)) { return true; }
        if (m_forward_parent_stdin and this->readParentStdinOnce()) { return true; }
        return false;
    }

    bool hasPending() const noexcept override
    {
        if (m_wake_flag.load(std::memory_order_acquire)) { return true; }
        std::array<pollfd, 3> pfds {};
        nfds_t count = 0;
        if (m_stdout_read_fd >= 0 and not m_stdout_eof) { pfds[count++] = {.fd = m_stdout_read_fd, .events = POLLIN, .revents = 0}; }
        if (m_stderr_read_fd >= 0 and not m_stderr_eof) { pfds[count++] = {.fd = m_stderr_read_fd, .events = POLLIN, .revents = 0}; }
        if (m_forward_parent_stdin and m_orig_stdin_fd >= 0) { pfds[count++] = {.fd = m_orig_stdin_fd, .events = POLLIN, .revents = 0}; }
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
        if (m_stdout_read_fd >= 0 and not m_stdout_eof) { pfds[count++] = {.fd = m_stdout_read_fd, .events = POLLIN, .revents = 0}; }
        if (m_stderr_read_fd >= 0 and not m_stderr_eof) { pfds[count++] = {.fd = m_stderr_read_fd, .events = POLLIN, .revents = 0}; }
        if (m_forward_parent_stdin and m_orig_stdin_fd >= 0) { pfds[count++] = {.fd = m_orig_stdin_fd, .events = POLLIN, .revents = 0}; }
        if (count == 0u) { return {}; }

        for (;;) {
            const int timeout_ms = compute_poll_timeout_ms(deadline);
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
        if (m_wake_write_fd < 0) { return; }
#if defined(__linux__)
        const std::uint64_t one = 1u;
        const ssize_t n = ::write(m_wake_write_fd, &one, sizeof(one));
        (void)n;
#else
        const char b = 1;
        const ssize_t n = ::write(m_wake_write_fd, &b, 1u);
        (void)n;
#endif
    }

    bool consumeWakeFlag() noexcept override
    {
        if (m_wake_read_fd >= 0) {
#if defined(__linux__)
            std::uint64_t val = 0;
            while (::read(m_wake_read_fd, &val, sizeof(val)) > 0) {}
#else
            std::array<char, 64> drain {};
            while (::read(m_wake_read_fd, drain.data(), drain.size()) > 0) {}
#endif
        }
        return m_wake_flag.exchange(false, std::memory_order_acq_rel);
    }
private:
    bool readPipeOnce(int read_fd, int mirror_fd, bool & eof, StreamKind stream) noexcept
    {
        if (read_fd < 0 or eof) { return false; }
        std::array<char, 4096> buf {};
        const ssize_t n = ::read(read_fd, buf.data(), buf.size());
        if (n > 0) {
            const std::string_view chunk {buf.data(), static_cast<std::size_t>(n)};
            if (m_callbacks.m_on_output) { m_callbacks.m_on_output(m_callbacks.m_context_p, stream, chunk); }
            if (m_mirror.load(std::memory_order_acquire)) { write_all_fd(mirror_fd, chunk); }
            return true;
        }
        if (n == 0) { eof = true; }
        return false;
    }

    bool readParentStdinOnce() noexcept
    {
        if (m_orig_stdin_fd < 0) { return false; }
        std::array<char, 256> buf {};
        const ssize_t n = ::read(m_orig_stdin_fd, buf.data(), buf.size());
        if (n <= 0) {
            if (n == 0) { m_forward_parent_stdin = false; }
            return false;
        }
        for (ssize_t i = 0; i < n; ++i) {
            const char c = buf[static_cast<std::size_t>(i)];
            if (c == '\n') {
                if (not m_pending_parent_line.empty() and m_pending_parent_line.back() == '\r') { m_pending_parent_line.pop_back(); }
                if (m_callbacks.m_on_parent_stdin) { m_callbacks.m_on_parent_stdin(m_callbacks.m_context_p, m_pending_parent_line); }
                m_pending_parent_line.clear();
            } else {
                m_pending_parent_line.push_back(c);
            }
        }
        return true;
    }
private:
    IoRedirectCallbacks m_callbacks {};
    std::atomic<bool> m_attached {false};
    std::atomic<bool> m_mirror {true};
    std::atomic<bool> m_wake_flag {false};
    bool m_redirect_stdout = false;
    bool m_redirect_stderr = false;
    bool m_redirect_stdin = false;
    bool m_forward_parent_stdin = false;
    bool m_stdout_eof = false;
    bool m_stderr_eof = false;
    int m_orig_stdout_fd = -1;
    int m_orig_stderr_fd = -1;
    int m_orig_stdin_fd = -1;
    int m_stdout_read_fd = -1;
    int m_stderr_read_fd = -1;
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
