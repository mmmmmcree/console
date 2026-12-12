#include "platform/IoRedirectBackend.h"

#include <console/error.h>

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#if defined(LCF_CONSOLE_HAS_EVENTFD)
    #include <sys/eventfd.h>
#endif

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <iostream>
#include <limits>
#include <mutex>
#include <ranges>
#include <span>

namespace lcf::console::details {

namespace {

constexpr std::array<int, k_output_channel_count> k_output_fds {STDOUT_FILENO, STDERR_FILENO};
constexpr std::size_t k_pipe_read_buffer_bytes = 4096u;
constexpr std::size_t k_original_stdin_buffer_bytes = 256u;
#if defined(LCF_CONSOLE_HAS_EVENTFD)
constexpr std::uint64_t k_wake_signal = 1u;
constexpr std::size_t k_wake_drain_buffer_bytes = sizeof(k_wake_signal);
#else
constexpr char k_wake_signal = 1;
constexpr std::size_t k_wake_drain_buffer_bytes = 64u;
#endif

void close_fd(int & fd) noexcept;
void set_cloexec(int fd) noexcept;
void set_nonblock(int fd) noexcept;
void restore_target_fd(int orig_fd, int target_fd) noexcept;
[[nodiscard]] std::error_code last_posix_error(errc fallback = errc::io_redirect_failed) noexcept;
[[nodiscard]] std::error_code write_all_fd(int fd, std::string_view bytes) noexcept;

} // namespace

void PosixOutputChannel::close() noexcept
{
    close_fd(m_read_fd);
    close_fd(m_orig_fd);
    m_eof = false;
}

void PosixWakePipe::signal() const noexcept
{
    if (m_write_fd < 0) { return; }
    // EAGAIN means a wake is already pending.
    while (::write(m_write_fd, &k_wake_signal, sizeof(k_wake_signal)) < 0 and errno == EINTR) {}
}

void PosixWakePipe::drain() const noexcept
{
    if (m_read_fd < 0) { return; }
    std::array<char, k_wake_drain_buffer_bytes> drain_buffer {};
    while (true) {
        const ssize_t count = ::read(m_read_fd, drain_buffer.data(), drain_buffer.size());
        if (count == 0 or (count < 0 and errno != EINTR)) { break; }
    }
}

void PosixWakePipe::init() noexcept
{
#if defined(LCF_CONSOLE_HAS_EVENTFD)
    m_read_fd = ::eventfd(0u, EFD_NONBLOCK | EFD_CLOEXEC);
    m_write_fd = m_read_fd;
#else
    std::array<int, 2> pipe_fds {-1, -1};
    if (::pipe(pipe_fds.data()) != 0) { return; }
    for (const int fd : pipe_fds) {
        set_cloexec(fd);
        set_nonblock(fd);
    }
    m_read_fd = pipe_fds[0];
    m_write_fd = pipe_fds[1];
#endif
}

void PosixWakePipe::close() noexcept
{
    const bool same_wake_fd = (m_write_fd == m_read_fd);
    close_fd(m_read_fd);
    if (same_wake_fd) { m_write_fd = -1; }
    else { close_fd(m_write_fd); }
}

IoRedirectBackend::IoRedirectBackend() noexcept = default;
IoRedirectBackend::~IoRedirectBackend() noexcept = default;
void IoRedirectBackend::signalWake() const noexcept { m_native.m_wake_pipe.signal(); }
void IoRedirectBackend::resetWake() const noexcept { m_native.m_wake_pipe.drain(); }

std::error_code IoRedirectBackend::attachOutput(std::size_t channel_index) noexcept
{
    PosixOutputChannel & channel = m_native.m_outputs[channel_index];
    const int target_fd = k_output_fds[channel_index];
    int saved_fd = ::dup(target_fd);
    if (saved_fd < 0) { return last_posix_error(); }
    set_cloexec(saved_fd);

    std::array<int, 2> pipe_fds {-1, -1};
    if (::pipe(pipe_fds.data()) != 0) {
        const std::error_code ec = last_posix_error();
        close_fd(saved_fd);
        return ec;
    }
    set_cloexec(pipe_fds[0]);
    set_nonblock(pipe_fds[0]);

    if (::dup2(pipe_fds[1], target_fd) < 0) {
        const std::error_code ec = last_posix_error();
        close_fd(pipe_fds[0]);
        close_fd(pipe_fds[1]);
        close_fd(saved_fd);
        return ec;
    }
    close_fd(pipe_fds[1]);
    disable_standard_output_buffering(channel_index);

    channel.m_orig_fd = saved_fd;
    channel.m_read_fd = pipe_fds[0];
    channel.m_eof = false;
    return {};
}

std::error_code IoRedirectBackend::attachStdin() noexcept
{
    int saved_fd = ::dup(STDIN_FILENO);
    if (saved_fd < 0) { return last_posix_error(); }
    set_cloexec(saved_fd);

    std::array<int, 2> pipe_fds {-1, -1};
    if (::pipe(pipe_fds.data()) != 0) {
        const std::error_code ec = last_posix_error();
        close_fd(saved_fd);
        return ec;
    }
    set_cloexec(pipe_fds[1]);

    if (::dup2(pipe_fds[0], STDIN_FILENO) < 0) {
        const std::error_code ec = last_posix_error();
        close_fd(pipe_fds[0]);
        close_fd(pipe_fds[1]);
        close_fd(saved_fd);
        return ec;
    }
    close_fd(pipe_fds[0]);
    std::clearerr(stdin);
    std::cin.clear();

    m_native.m_stdin.m_orig_fd = saved_fd;
    m_native.m_stdin.m_write_fd = pipe_fds[1];
    m_native.m_stdin.m_original_available = ::isatty(saved_fd) == 1;
    return {};
}

void IoRedirectBackend::detach(
    StandardStreamFlags active_stream_flags, std::mutex & stdin_mutex,
    const IoRedirectCallbacks & callbacks, ConsoleFlags console_flags) noexcept
{
    const bool mirror_original = has_flags(console_flags, ConsoleFlags::eMirrorOriginalStreams);
    m_native.m_stdin.m_original_available = false;

    for (auto && [channel, spec] : std::views::zip(m_native.m_outputs, k_output_channel_specs)) {
        if (not has_flags(active_stream_flags, spec.m_stream_flag)) { continue; }
        restore_target_fd(channel.m_orig_fd, k_output_fds[spec.m_index]);
    }
    if (has_flags(active_stream_flags, StandardStreamFlags::eStdin)) {
        {
            std::scoped_lock lock {stdin_mutex};
            close_fd(m_native.m_stdin.m_write_fd);
        }
        restore_target_fd(m_native.m_stdin.m_orig_fd, STDIN_FILENO);
    }

    // Drain any remaining bytes buffered in the pipes now that write ends are closed.
    for (auto && [channel, spec] : std::views::zip(m_native.m_outputs, k_output_channel_specs)) {
        while (m_native.readOutputPipe(channel, spec.m_stream_kind, callbacks, mirror_original)) {}
        channel.close();
    }
    close_fd(m_native.m_stdin.m_orig_fd);
    m_native.m_stdin.m_pending_line.clear();
}

std::error_code IoRedirectBackend::writeStdin(std::string_view utf8_bytes) noexcept
{
    if (m_native.m_stdin.m_write_fd < 0) { return make_error_code(errc::not_attached); }
    return write_all_fd(m_native.m_stdin.m_write_fd, utf8_bytes);
}

bool IoRedirectBackend::readReadyIo(const IoRedirectCallbacks & callbacks, ConsoleFlags console_flags) noexcept
{
    const bool mirror_original = has_flags(console_flags, ConsoleFlags::eMirrorOriginalStreams);
    bool processed = false;
    for (auto && [channel, spec] : std::views::zip(m_native.m_outputs, k_output_channel_specs)) {
        if (m_native.readOutputPipe(channel, spec.m_stream_kind, callbacks, mirror_original)) { processed = true; }
    }
    if (m_native.canForwardOriginalStdin(console_flags) and m_native.readOriginalStdin(callbacks)) {
        processed = true;
    }
    return processed;
}

bool IoRedirectBackend::hasPendingIo(ConsoleFlags console_flags) const noexcept
{
    std::array<pollfd, k_max_poll_fds> poll_fds {};
    const nfds_t count = m_native.collectPollFds(poll_fds, false, console_flags);
    if (count == 0u or ::poll(poll_fds.data(), count, 0) <= 0) { return false; }
    return std::ranges::any_of(
        std::span {poll_fds}.first(count), [](const pollfd & entry) noexcept { return (entry.revents & POLLIN) != 0; });
}

std::expected<bool, std::error_code> IoRedirectBackend::waitUntil(clock_t::time_point deadline, ConsoleFlags console_flags) const noexcept
{
    std::array<pollfd, k_max_poll_fds> poll_fds {};
    const bool has_wake = m_native.m_wake_pipe.getReadFd() >= 0;
    const nfds_t count = m_native.collectPollFds(poll_fds, has_wake, console_flags);
    if (count == 0u) { return false; }

    while (true) {
        const int timeout_ms = compute_wait_timeout_ms<int>(deadline, -1, std::numeric_limits<int>::max());
        const int ready = ::poll(poll_fds.data(), count, timeout_ms);
        if (ready < 0) {
            if (errno == EINTR) { continue; }
            return std::unexpected(std::error_code {errno, std::generic_category()});
        }
        return ready > 0 and has_wake and (poll_fds[0].revents & POLLIN) != 0;
    }
}

bool NativeIoRedirect::readOutputPipe(
    PosixOutputChannel & channel, StreamKind stream_kind,
    const IoRedirectCallbacks & callbacks, bool mirror_original) noexcept
{
    if (channel.m_read_fd < 0 or channel.m_eof) { return false; }
    std::array<char, k_pipe_read_buffer_bytes> buffer {};
    const ssize_t bytes_read = ::read(channel.m_read_fd, buffer.data(), buffer.size());
    if (bytes_read > 0) {
        const std::string_view chunk {buffer.data(), static_cast<std::size_t>(bytes_read)};
        callbacks.emitOutput(stream_kind, chunk);
        if (mirror_original) { (void)write_all_fd(channel.m_orig_fd, chunk); }
        return true;
    }
    if (bytes_read == 0) { channel.m_eof = true; }
    return false;
}

bool NativeIoRedirect::readOriginalStdin(const IoRedirectCallbacks & callbacks) noexcept
{
    // dup shares file status flags with the caller's terminal.
    pollfd input {m_stdin.m_orig_fd, POLLIN, 0};
    if (::poll(&input, 1, 0) <= 0) { return false; }
    if (not (input.revents & POLLIN)) { m_stdin.m_original_available = false; return false; }
    std::array<char, k_original_stdin_buffer_bytes> buffer {};
    const ssize_t bytes_read = ::read(m_stdin.m_orig_fd, buffer.data(), buffer.size());
    if (bytes_read <= 0) {
        if (bytes_read == 0) { m_stdin.m_original_available = false; }
        return false;
    }
    for (const char ch : std::string_view {buffer.data(), static_cast<std::size_t>(bytes_read)}) {
        if (ch != '\n') { (void)m_stdin.m_pending_line.pushBack(ch); continue; }
        if (not m_stdin.m_pending_line.isEmpty() and m_stdin.m_pending_line.view().back() == '\r') {
            m_stdin.m_pending_line.popBack();
        }
        callbacks.emitOriginalStdin(m_stdin.m_pending_line.view());
        m_stdin.m_pending_line.clear();
    }
    return true;
}

nfds_t NativeIoRedirect::collectPollFds(
    std::span<pollfd, k_max_poll_fds> poll_fds, bool include_wake, ConsoleFlags console_flags) const noexcept
{
    nfds_t count = 0;
    if (include_wake and m_wake_pipe.getReadFd() >= 0) {
        poll_fds[count++] = {.fd = m_wake_pipe.getReadFd(), .events = POLLIN, .revents = 0};
    }
    for (const PosixOutputChannel & channel : m_outputs) {
        if (channel.m_read_fd >= 0 and not channel.m_eof) { poll_fds[count++] = {.fd = channel.m_read_fd, .events = POLLIN, .revents = 0}; }
    }
    if (this->canForwardOriginalStdin(console_flags)) {
        poll_fds[count++] = {.fd = m_stdin.m_orig_fd, .events = POLLIN, .revents = 0};
    }
    return count;
}

namespace {

void close_fd(int & fd) noexcept
{
    if (fd < 0) { return; }
    ::close(fd);
    fd = -1;
}

std::error_code last_posix_error(errc fallback) noexcept
{
    if (errno != 0) { return {errno, std::generic_category()}; }
    return make_error_code(fallback);
}

std::error_code write_all_fd(int fd, std::string_view bytes) noexcept
{
    if (fd < 0 or bytes.empty()) { return {}; }
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const ssize_t bytes_written = ::write(fd, bytes.data() + offset, bytes.size() - offset);
        if (bytes_written < 0 and errno == EINTR) { continue; }
        if (bytes_written <= 0) { return last_posix_error(errc::io_write_failed); }
        offset += static_cast<std::size_t>(bytes_written);
    }
    return {};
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

void restore_target_fd(int orig_fd, int target_fd) noexcept
{
    if (orig_fd >= 0) { (void)::dup2(orig_fd, target_fd); }
    else { (void)::close(target_fd); }
}

} // namespace

} // namespace lcf::console::details
