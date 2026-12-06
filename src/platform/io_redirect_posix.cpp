#include "internal/IoRedirector.h"

#include <console/core/error.h>

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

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

class PosixIoRedirector final : public IoRedirector
{
public:
    ~PosixIoRedirector() noexcept override { this->detach(); }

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

        if (::pipe(m_stop_pipe.data()) != 0) { return make_error_code(errc::io_redirect_failed); }
        set_cloexec(m_stop_pipe[0]);
        set_cloexec(m_stop_pipe[1]);

        m_redirect_stdout = redirect_stdout;
        m_redirect_stderr = redirect_stderr;
        m_redirect_stdin = redirect_stdin;

        if (m_redirect_stdout) {
            m_orig_stdout_fd = ::dup(STDOUT_FILENO);
            set_cloexec(m_orig_stdout_fd);
            int p[2] {-1, -1};
            if (::pipe(p) != 0) { this->detach(); return make_error_code(errc::io_redirect_failed); }
            set_cloexec(p[0]);
            if (::dup2(p[1], STDOUT_FILENO) < 0) {
                ::close(p[0]);
                ::close(p[1]);
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            ::close(p[1]);
            std::setvbuf(stdout, nullptr, _IONBF, 0);
            m_stdout_read_fd = p[0];
        }

        if (m_redirect_stderr) {
            m_orig_stderr_fd = ::dup(STDERR_FILENO);
            set_cloexec(m_orig_stderr_fd);
            int p[2] {-1, -1};
            if (::pipe(p) != 0) { this->detach(); return make_error_code(errc::io_redirect_failed); }
            set_cloexec(p[0]);
            if (::dup2(p[1], STDERR_FILENO) < 0) {
                ::close(p[0]);
                ::close(p[1]);
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            ::close(p[1]);
            std::setvbuf(stderr, nullptr, _IONBF, 0);
            m_stderr_read_fd = p[0];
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
        }

        m_attached.store(true, std::memory_order_release);
        m_io_thread = std::thread([this] { this->pollLoop(); });
        return {};
    }

    void detach() noexcept override
    {
        if (not m_attached.exchange(false, std::memory_order_acq_rel)
            and m_stdout_read_fd < 0 and m_stderr_read_fd < 0 and m_stdin_write_fd < 0 and m_stop_pipe[0] < 0) {
            return;
        }

        std::cout.flush();
        std::cerr.flush();
        std::fflush(stdout);
        std::fflush(stderr);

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

        if (m_stop_pipe[1] >= 0) {
            const char b = 1;
            const ssize_t n = ::write(m_stop_pipe[1], &b, 1u);
            (void)n;
        }
        if (m_io_thread.joinable()) { m_io_thread.join(); }

        if (m_stdout_read_fd >= 0) { ::close(m_stdout_read_fd); m_stdout_read_fd = -1; }
        if (m_stderr_read_fd >= 0) { ::close(m_stderr_read_fd); m_stderr_read_fd = -1; }
        if (m_orig_stdout_fd >= 0) { ::close(m_orig_stdout_fd); m_orig_stdout_fd = -1; }
        if (m_orig_stderr_fd >= 0) { ::close(m_orig_stderr_fd); m_orig_stderr_fd = -1; }
        if (m_orig_stdin_fd >= 0) { ::close(m_orig_stdin_fd); m_orig_stdin_fd = -1; }
        if (m_stop_pipe[0] >= 0) { ::close(m_stop_pipe[0]); m_stop_pipe[0] = -1; }
        if (m_stop_pipe[1] >= 0) { ::close(m_stop_pipe[1]); m_stop_pipe[1] = -1; }
        m_forward_parent_stdin = false;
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
private:
    void pollLoop() noexcept
    {
        int out_fd = m_stdout_read_fd;
        int err_fd = m_stderr_read_fd;
        int parent_in_fd = m_forward_parent_stdin ? m_orig_stdin_fd : -1;
        bool stopping = false;
        std::array<char, 4096> buf {};
        std::string parent_line;

        while (out_fd >= 0 or err_fd >= 0 or (not stopping)) {
            std::array<pollfd, 4> pfds {{
                {.fd = out_fd, .events = POLLIN, .revents = 0},
                {.fd = err_fd, .events = POLLIN, .revents = 0},
                {.fd = stopping ? -1 : m_stop_pipe[0], .events = POLLIN, .revents = 0},
                {.fd = stopping ? -1 : parent_in_fd, .events = POLLIN, .revents = 0},
            }};
            const int ready = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), stopping ? 10 : -1);
            if (ready < 0) {
                if (errno == EINTR) { continue; }
                break;
            }
            if (ready == 0 and stopping) { break; }

            if (out_fd >= 0 and (pfds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
                const ssize_t n = ::read(out_fd, buf.data(), buf.size());
                if (n > 0) {
                    const std::string_view chunk {buf.data(), static_cast<std::size_t>(n)};
                    if (m_callbacks.m_on_output) { m_callbacks.m_on_output(m_callbacks.m_context_p, StreamKind::eStdout, chunk); }
                    if (m_mirror.load(std::memory_order_acquire)) { write_all_fd(m_orig_stdout_fd, chunk); }
                } else if (n == 0 or errno != EINTR) {
                    out_fd = -1;
                }
            }
            if (err_fd >= 0 and (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
                const ssize_t n = ::read(err_fd, buf.data(), buf.size());
                if (n > 0) {
                    const std::string_view chunk {buf.data(), static_cast<std::size_t>(n)};
                    if (m_callbacks.m_on_output) { m_callbacks.m_on_output(m_callbacks.m_context_p, StreamKind::eStderr, chunk); }
                    if (m_mirror.load(std::memory_order_acquire)) { write_all_fd(m_orig_stderr_fd, chunk); }
                } else if (n == 0 or errno != EINTR) {
                    err_fd = -1;
                }
            }
            if (not stopping and parent_in_fd >= 0 and (pfds[3].revents & (POLLIN | POLLHUP))) {
                const ssize_t n = ::read(parent_in_fd, buf.data(), buf.size());
                if (n > 0) {
                    for (ssize_t i = 0; i < n; ++i) {
                        const char c = buf[static_cast<std::size_t>(i)];
                        if (c == '\n') {
                            if (not parent_line.empty() and parent_line.back() == '\r') { parent_line.pop_back(); }
                            if (m_callbacks.m_on_parent_stdin) { m_callbacks.m_on_parent_stdin(m_callbacks.m_context_p, parent_line); }
                            parent_line.clear();
                        } else {
                            parent_line.push_back(c);
                        }
                    }
                } else if (n == 0) {
                    parent_in_fd = -1;
                }
            }
            if (not stopping and (pfds[2].revents & (POLLIN | POLLHUP))) {
                std::array<char, 16> drain {};
                const ssize_t n = ::read(m_stop_pipe[0], drain.data(), drain.size());
                (void)n;
                stopping = true;
            }
        }
    }
private:
    IoRedirectCallbacks m_callbacks {};
    std::atomic<bool> m_attached {false};
    std::atomic<bool> m_mirror {true};
    bool m_redirect_stdout = false;
    bool m_redirect_stderr = false;
    bool m_redirect_stdin = false;
    bool m_forward_parent_stdin = false;
    int m_orig_stdout_fd = -1;
    int m_orig_stderr_fd = -1;
    int m_orig_stdin_fd = -1;
    int m_stdout_read_fd = -1;
    int m_stderr_read_fd = -1;
    int m_stdin_write_fd = -1;
    std::array<int, 2> m_stop_pipe {-1, -1};
    std::mutex m_stdin_mutex {};
    std::thread m_io_thread {};
};

} // namespace

std::unique_ptr<IoRedirector> IoRedirector::create()
{
    return std::make_unique<PosixIoRedirector>();
}

} // namespace lcf::console::details
