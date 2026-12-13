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

namespace stdr = std::ranges;
namespace stdv = std::views;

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

void set_cloexec(int fd) noexcept;
void set_nonblock(int fd) noexcept;
void restore_target_fd(int orig_fd, int target_fd) noexcept;
std::error_code last_posix_error(errc fallback = errc::io_redirect_failed) noexcept;
std::error_code write_all_fd(int fd, std::string_view bytes) noexcept;

} // namespace

void PosixWakePipe::signal() const noexcept
{
#if defined(LCF_CONSOLE_HAS_EVENTFD)
    const int write_fd = m_read_fd.get();
#else
    const int write_fd = m_write_fd.get();
#endif
    if (write_fd < 0) { return; }
    // EAGAIN means a wake is already pending.
    while (::write(write_fd, &k_wake_signal, sizeof(k_wake_signal)) < 0 and errno == EINTR) {}
}

void PosixWakePipe::drain() const noexcept
{
    if (not m_read_fd) { return; }
    std::array<char, k_wake_drain_buffer_bytes> drain_buffer {};
    while (true) {
        const ssize_t count = ::read(m_read_fd.get(), drain_buffer.data(), drain_buffer.size());
        if (count == 0 or (count < 0 and errno != EINTR)) { break; }
    }
}

void PosixWakePipe::init() noexcept
{
#if defined(LCF_CONSOLE_HAS_EVENTFD)
    m_read_fd.reset(::eventfd(0u, EFD_NONBLOCK | EFD_CLOEXEC));
#else
    std::array<int, 2> pipe_fds {-1, -1};
    if (::pipe(pipe_fds.data()) != 0) { return; }
    for (const int fd : pipe_fds) {
        set_cloexec(fd);
        set_nonblock(fd);
    }
    m_read_fd.reset(pipe_fds[0]);
    m_write_fd.reset(pipe_fds[1]);
#endif
}

IoRedirectBackend::IoRedirectBackend() noexcept = default;
IoRedirectBackend::~IoRedirectBackend() noexcept = default;
void IoRedirectBackend::signalWake() const noexcept { m_native.m_wake_pipe.signal(); }
void IoRedirectBackend::resetWake() const noexcept { m_native.m_wake_pipe.drain(); }

std::error_code IoRedirectBackend::attachOutput(std::size_t channel_index) noexcept
{
    PosixOutputChannel & channel = m_native.m_outputs[channel_index];
    const int target_fd = k_output_fds[channel_index];
    UniqueFd saved_fd {::dup(target_fd)};
    if (not saved_fd) { return last_posix_error(); }
    set_cloexec(saved_fd.get());

    std::array<int, 2> raw_pipe {-1, -1};
    if (::pipe(raw_pipe.data()) != 0) { return last_posix_error(); }
    UniqueFd read_fd {raw_pipe[0]};
    UniqueFd write_fd {raw_pipe[1]};
    set_cloexec(read_fd.get());
    set_nonblock(read_fd.get());

    if (::dup2(write_fd.get(), target_fd) < 0) { return last_posix_error(); }
    write_fd.reset();
    disable_standard_output_buffering(channel_index);

    channel.m_orig_fd = std::move(saved_fd);
    channel.m_read_fd = std::move(read_fd);
    channel.m_eof = false;
    return {};
}

std::error_code IoRedirectBackend::attachStdin() noexcept
{
    UniqueFd saved_fd {::dup(STDIN_FILENO)};
    if (not saved_fd) { return last_posix_error(); }
    set_cloexec(saved_fd.get());

    std::array<int, 2> raw_pipe {-1, -1};
    if (::pipe(raw_pipe.data()) != 0) { return last_posix_error(); }
    UniqueFd read_fd {raw_pipe[0]};
    UniqueFd write_fd {raw_pipe[1]};
    set_cloexec(write_fd.get());

    if (::dup2(read_fd.get(), STDIN_FILENO) < 0) { return last_posix_error(); }
    read_fd.reset();
    std::clearerr(stdin);
    std::cin.clear();

    m_native.m_stdin.m_original_available = (::isatty(saved_fd.get()) == 1);
    m_native.m_stdin.m_orig_fd = std::move(saved_fd);
    m_native.m_stdin.m_write_fd = std::move(write_fd);
    return {};
}

void IoRedirectBackend::detach(
    StandardStreamFlags active_stream_flags, std::mutex & stdin_mutex,
    const IoRedirectCallbacks & callbacks, ConsoleFlags console_flags) noexcept
{
    const bool mirror_host_output = not has_flags(console_flags, ConsoleFlags::eNoHostOutput);
    m_native.m_stdin.m_original_available = false;

    for (auto && [channel, spec] : stdv::zip(m_native.m_outputs, k_output_channel_specs)) {
        if (not has_flags(active_stream_flags, spec.m_stream_flag)) { continue; }
        restore_target_fd(channel.m_orig_fd.get(), k_output_fds[spec.m_index]);
    }
    if (has_flags(active_stream_flags, StandardStreamFlags::eStdin)) {
        {
            std::scoped_lock lock {stdin_mutex};
            m_native.m_stdin.m_write_fd.reset();
        }
        restore_target_fd(m_native.m_stdin.m_orig_fd.get(), STDIN_FILENO);
    }

    // Drain any remaining bytes buffered in the pipes now that write ends are closed.
    for (auto && [channel, spec] : stdv::zip(m_native.m_outputs, k_output_channel_specs)) {
        while (m_native.readOutputPipe(channel, spec.m_stream_kind, callbacks, mirror_host_output)) {}
        channel.close();
    }
    m_native.m_stdin.m_orig_fd.reset();
    m_native.m_stdin.m_pending_line.clear();
}

std::error_code IoRedirectBackend::writeStdin(std::string_view utf8_bytes) noexcept
{
    if (not m_native.m_stdin.m_write_fd) { return make_error_code(errc::not_attached); }
    return write_all_fd(m_native.m_stdin.m_write_fd.get(), utf8_bytes);
}

bool IoRedirectBackend::readReadyIo(const IoRedirectCallbacks & callbacks, ConsoleFlags console_flags) noexcept
{
    const bool mirror_host_output = not has_flags(console_flags, ConsoleFlags::eNoHostOutput);
    bool processed = false;
    for (auto && [channel, spec] : stdv::zip(m_native.m_outputs, k_output_channel_specs)) {
        if (m_native.readOutputPipe(channel, spec.m_stream_kind, callbacks, mirror_host_output)) { processed = true; }
    }
    if (m_native.canReadHostInput(console_flags) and m_native.readHostInput(callbacks)) {
        processed = true;
    }
    return processed;
}

bool IoRedirectBackend::hasPendingIo(ConsoleFlags console_flags) const noexcept
{
    std::array<pollfd, k_max_poll_fds> poll_fds {};
    const nfds_t count = m_native.collectPollFds(poll_fds, false, console_flags);
    if (count == 0u or ::poll(poll_fds.data(), count, 0) <= 0) { return false; }
    return stdr::any_of(
        std::span {poll_fds}.first(count), [](const pollfd & entry) noexcept { return (entry.revents & POLLIN) != 0; });
}

std::expected<bool, std::error_code> IoRedirectBackend::wait(
    std::optional<clock_t::time_point> deadline, ConsoleFlags console_flags) const noexcept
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
    const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept
{
    if (not channel.m_read_fd or channel.m_eof) { return false; }
    std::array<char, k_pipe_read_buffer_bytes> buffer {};
    const ssize_t bytes_read = ::read(channel.m_read_fd.get(), buffer.data(), buffer.size());
    if (bytes_read > 0) {
        const std::string_view chunk {std::span {buffer}.first(static_cast<std::size_t>(bytes_read))};
        callbacks.emitOutput(stream_kind, chunk);
        if (mirror_host_output) { (void)write_all_fd(channel.m_orig_fd.get(), chunk); }
        return true;
    }
    if (bytes_read == 0) { channel.m_eof = true; }
    return false;
}

bool NativeIoRedirect::readHostInput(const IoRedirectCallbacks & callbacks) noexcept
{
    // dup shares file status flags with the caller's terminal.
    pollfd input {m_stdin.m_orig_fd.get(), POLLIN, 0};
    if (::poll(&input, 1, 0) <= 0) { return false; }
    if (not (input.revents & POLLIN)) { m_stdin.m_original_available = false; return false; }
    std::array<char, k_original_stdin_buffer_bytes> buffer {};
    const ssize_t bytes_read = ::read(m_stdin.m_orig_fd.get(), buffer.data(), buffer.size());
    if (bytes_read <= 0) {
        if (bytes_read == 0) { m_stdin.m_original_available = false; }
        return false;
    }
    for (const char ch : std::span {buffer}.first(static_cast<std::size_t>(bytes_read))) {
        if (ch != '\n') { (void)m_stdin.m_pending_line.pushBack(ch); continue; }
        if (not m_stdin.m_pending_line.isEmpty() and m_stdin.m_pending_line.view().back() == '\r') {
            m_stdin.m_pending_line.popBack();
        }
        callbacks.emitHostInput(m_stdin.m_pending_line.view());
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
        if (channel.m_read_fd and not channel.m_eof) {
            poll_fds[count++] = {.fd = channel.m_read_fd.get(), .events = POLLIN, .revents = 0};
        }
    }
    if (this->canReadHostInput(console_flags)) {
        poll_fds[count++] = {.fd = m_stdin.m_orig_fd.get(), .events = POLLIN, .revents = 0};
    }
    return count;
}

namespace {

std::error_code last_posix_error(errc fallback) noexcept
{
    if (errno != 0) { return {errno, std::generic_category()}; }
    return make_error_code(fallback);
}

std::error_code write_all_fd(int fd, std::string_view bytes) noexcept
{
    if (fd < 0) { return {}; }
    while (not bytes.empty()) {
        const ssize_t bytes_written = ::write(fd, bytes.data(), bytes.size());
        if (bytes_written < 0 and errno == EINTR) { continue; }
        if (bytes_written <= 0) { return last_posix_error(errc::io_write_failed); }
        bytes.remove_prefix(static_cast<std::size_t>(bytes_written));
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
