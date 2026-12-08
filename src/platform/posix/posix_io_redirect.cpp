#include "internal/IoRedirector.h"

#include "platform/io_redirect_common.h"

#include <console/error.h>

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
#include <ranges>
#include <span>
#include <utility>

namespace lcf::console::details {

namespace {

constexpr std::array<int, k_output_channel_count> k_output_fds {STDOUT_FILENO, STDERR_FILENO};
constexpr std::size_t k_max_poll_fds = k_output_channel_count + 2u;
constexpr std::size_t k_pipe_read_buffer_bytes = 4096u;
constexpr std::size_t k_parent_stdin_buffer_bytes = 256u;
constexpr std::size_t k_wake_drain_buffer_bytes = 64u;

void close_fd(int & fd) noexcept;
void set_cloexec(int fd) noexcept;
void set_nonblock(int fd) noexcept;

struct PosixOutputChannel
{
    void close() noexcept
    {
        close_fd(m_read_fd);
        close_fd(m_orig_fd);
        m_eof = false;
    }

    int m_orig_fd = -1;
    int m_read_fd = -1;
    bool m_eof = false;
};

struct PosixStdinChannel
{
    int m_orig_fd = -1;
    int m_write_fd = -1;
    PendingLineBuffer m_pending_line {};
};

struct PosixWakePipe
{
    PosixWakePipe() noexcept { this->init(); }
    ~PosixWakePipe() noexcept { this->close(); }

    void init() noexcept
    {
#if defined(__linux__)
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

    void close() noexcept
    {
        const bool same_wake_fd = (m_write_fd == m_read_fd);
        close_fd(m_read_fd);
        if (same_wake_fd) { m_write_fd = -1; }
        else { close_fd(m_write_fd); }
    }

    void signal() const noexcept
    {
        if (m_write_fd < 0) { return; }
#if defined(__linux__)
        const std::uint64_t one = 1u;
        (void)::write(m_write_fd, &one, sizeof(one));
#else
        const char wake_byte = 1;
        (void)::write(m_write_fd, &wake_byte, 1u);
#endif
    }

    void drain() const noexcept
    {
        if (m_read_fd < 0) { return; }
#if defined(__linux__)
        std::uint64_t counter = 0;
        while (::read(m_read_fd, &counter, sizeof(counter)) > 0) {}
#else
        std::array<char, k_wake_drain_buffer_bytes> drain_buffer {};
        while (::read(m_read_fd, drain_buffer.data(), drain_buffer.size()) > 0) {}
#endif
    }

    int readFd() const noexcept { return m_read_fd; }

    int m_read_fd = -1;
    int m_write_fd = -1;
};

bool write_all_fd(int fd, std::string_view bytes) noexcept;
bool attach_output_channel(std::size_t channel_index, PosixOutputChannel & channel) noexcept;
bool attach_stdin_channel(PosixStdinChannel & stdin_channel, bool & parent_stdin_available) noexcept;
void restore_target_fd(int orig_fd, int target_fd) noexcept;
bool read_pipe_once(
    PosixOutputChannel & channel, StreamKind stream,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept;
bool read_parent_stdin_once(
    PosixStdinChannel & stdin_channel, bool & parent_stdin_available, const IoRedirectCallbacks & callbacks) noexcept;
nfds_t collect_poll_fds(
    std::span<pollfd, k_max_poll_fds> poll_fds, int wake_read_fd,
    std::span<const PosixOutputChannel> outputs, bool forward_parent_stdin, int orig_stdin_fd) noexcept;

} // namespace

struct IoRedirector::PlatformState
{
    std::array<PosixOutputChannel, k_output_channel_count> m_outputs {};
    PosixStdinChannel m_stdin {};
    PosixWakePipe m_wake_pipe {};
};

IoRedirector::IoRedirector() : m_platform_up(std::make_unique<PlatformState>()) {}

IoRedirector::~IoRedirector() noexcept
{
    this->detach();
}

std::error_code IoRedirector::attach(StandardStreamFlags streams, ConsoleFlags behavior_flags, IoRedirectCallbacks callbacks) noexcept
{
    if (m_attached.load(std::memory_order_acquire)) { return make_error_code(errc::already_attached); }
    PlatformState & state = *m_platform_up;
    m_callbacks = std::move(callbacks);
    m_mirror.store(has_flags(behavior_flags, ConsoleFlags::eMirrorOriginalStreams), std::memory_order_release);
    m_forward_parent_stdin.store(has_flags(behavior_flags, ConsoleFlags::eForwardOriginalStdin), std::memory_order_release);
    flush_standard_output_streams();

    for (auto && [channel, spec] : std::views::zip(state.m_outputs, k_output_channel_specs)) {
        if (not has_flags(streams, spec.m_stream_flag)) { continue; }
        if (not attach_output_channel(spec.m_index, channel)) {
            this->detach();
            return make_error_code(errc::io_redirect_failed);
        }
        m_active_streams |= spec.m_stream_flag;
    }

    if (has_flags(streams, StandardStreamFlags::eStdin)) {
        if (not attach_stdin_channel(state.m_stdin, m_parent_stdin_available)) {
            this->detach();
            return make_error_code(errc::io_redirect_failed);
        }
        m_active_streams |= StandardStreamFlags::eStdin;
    }

    m_attached.store(true, std::memory_order_release);
    return {};
}

void IoRedirector::detach() noexcept
{
    if (not m_attached.exchange(false, std::memory_order_acq_rel) and m_active_streams == StandardStreamFlags::eNone) { return; }
    PlatformState & state = *m_platform_up;
    flush_standard_output_streams();
    m_parent_stdin_available = false;

    for (auto && [channel, spec] : std::views::zip(state.m_outputs, k_output_channel_specs)) {
        if (not has_flags(m_active_streams, spec.m_stream_flag)) { continue; }
        restore_target_fd(channel.m_orig_fd, k_output_fds[spec.m_index]);
    }
    if (has_flags(m_active_streams, StandardStreamFlags::eStdin)) {
        {
            std::scoped_lock lock {m_stdin_mutex};
            close_fd(state.m_stdin.m_write_fd);
        }
        restore_target_fd(state.m_stdin.m_orig_fd, STDIN_FILENO);
    }
    m_active_streams = StandardStreamFlags::eNone;

    // Drain any remaining bytes buffered in the pipes now that write ends are closed.
    for (auto && [channel, spec] : std::views::zip(state.m_outputs, k_output_channel_specs)) {
        while (read_pipe_once(channel, spec.m_stream, m_callbacks, m_mirror)) {}
        channel.close();
    }
    close_fd(state.m_stdin.m_orig_fd);
    state.m_stdin.m_pending_line.clear();
    this->wake();
}

std::error_code IoRedirector::writeStdin(std::string_view utf8_bytes) noexcept
{
    if (utf8_bytes.empty()) { return {}; }
    PlatformState & state = *m_platform_up;
    std::scoped_lock lock {m_stdin_mutex};
    if (state.m_stdin.m_write_fd < 0) { return make_error_code(errc::not_attached); }
    return write_all_fd(state.m_stdin.m_write_fd, utf8_bytes) ? std::error_code {} : make_error_code(errc::io_write_failed);
}

bool IoRedirector::pollOne() noexcept
{
    PlatformState & state = *m_platform_up;
    for (auto && [channel, spec] : std::views::zip(state.m_outputs, k_output_channel_specs)) {
        if (read_pipe_once(channel, spec.m_stream, m_callbacks, m_mirror)) { return true; }
    }
    if (not this->isForwardingParentStdin()) { return false; }
    return read_parent_stdin_once(state.m_stdin, m_parent_stdin_available, m_callbacks);
}

bool IoRedirector::hasPending() const noexcept
{
    if (m_wake_flag.load(std::memory_order_acquire)) { return true; }
    const PlatformState & state = *m_platform_up;
    std::array<pollfd, k_max_poll_fds> poll_fds {};
    const nfds_t count = collect_poll_fds(poll_fds, -1, state.m_outputs, this->isForwardingParentStdin(), state.m_stdin.m_orig_fd);
    if (count == 0u or ::poll(poll_fds.data(), count, 0) <= 0) { return false; }
    return std::ranges::any_of(
        std::span {poll_fds}.first(count), [](const pollfd & entry) noexcept { return (entry.revents & POLLIN) != 0; });
}

std::error_code IoRedirector::waitUntil(clock_t::time_point deadline) noexcept
{
    if (this->consumeWakeFlag() or this->hasPending()) { return {}; }
    const PlatformState & state = *m_platform_up;

    std::array<pollfd, k_max_poll_fds> poll_fds {};
    const int wake_read_fd = state.m_wake_pipe.readFd();
    const nfds_t count = collect_poll_fds(poll_fds, wake_read_fd, state.m_outputs, this->isForwardingParentStdin(), state.m_stdin.m_orig_fd);
    if (count == 0u) { return {}; }

    while (true) {
        const int timeout_ms = compute_wait_timeout_ms<int>(deadline, -1, std::numeric_limits<int>::max());
        const int ready = ::poll(poll_fds.data(), count, timeout_ms);
        if (ready < 0) {
            if (errno == EINTR) { continue; }
            return {errno, std::generic_category()};
        }
        if (ready > 0 and wake_read_fd >= 0 and (poll_fds[0].revents & POLLIN)) { (void)this->consumeWakeFlag(); }
        break;
    }
    return {};
}

void IoRedirector::wake() noexcept
{
    m_wake_flag.store(true, std::memory_order_release);
    m_platform_up->m_wake_pipe.signal();
}

bool IoRedirector::consumeWakeFlag() noexcept
{
    m_platform_up->m_wake_pipe.drain();
    return m_wake_flag.exchange(false, std::memory_order_acq_rel);
}

namespace {

void close_fd(int & fd) noexcept
{
    if (fd < 0) { return; }
    ::close(fd);
    fd = -1;
}

bool write_all_fd(int fd, std::string_view bytes) noexcept
{
    if (fd < 0 or bytes.empty()) { return true; }
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const ssize_t bytes_written = ::write(fd, bytes.data() + offset, bytes.size() - offset);
        if (bytes_written < 0 and errno == EINTR) { continue; }
        if (bytes_written <= 0) { return false; }
        offset += static_cast<std::size_t>(bytes_written);
    }
    return true;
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

bool attach_output_channel(std::size_t channel_index, PosixOutputChannel & channel) noexcept
{
    const int target_fd = k_output_fds[channel_index];
    int saved_fd = ::dup(target_fd);
    set_cloexec(saved_fd);

    std::array<int, 2> pipe_fds {-1, -1};
    if (::pipe(pipe_fds.data()) != 0) { close_fd(saved_fd); return false; }
    set_cloexec(pipe_fds[0]);
    set_nonblock(pipe_fds[0]);

    if (::dup2(pipe_fds[1], target_fd) < 0) {
        close_fd(pipe_fds[0]);
        close_fd(pipe_fds[1]);
        close_fd(saved_fd);
        return false;
    }
    close_fd(pipe_fds[1]);
    std::setvbuf(standard_output_c_stream(channel_index), nullptr, _IONBF, 0);

    channel.m_orig_fd = saved_fd;
    channel.m_read_fd = pipe_fds[0];
    channel.m_eof = false;
    return true;
}

bool attach_stdin_channel(PosixStdinChannel & stdin_channel, bool & parent_stdin_available) noexcept
{
    int saved_fd = ::dup(STDIN_FILENO);
    set_cloexec(saved_fd);

    std::array<int, 2> pipe_fds {-1, -1};
    if (::pipe(pipe_fds.data()) != 0) { close_fd(saved_fd); return false; }
    set_cloexec(pipe_fds[1]);

    if (::dup2(pipe_fds[0], STDIN_FILENO) < 0) {
        close_fd(pipe_fds[0]);
        close_fd(pipe_fds[1]);
        close_fd(saved_fd);
        return false;
    }
    close_fd(pipe_fds[0]);
    std::clearerr(stdin);
    std::cin.clear();

    stdin_channel.m_orig_fd = saved_fd;
    stdin_channel.m_write_fd = pipe_fds[1];
    parent_stdin_available = saved_fd >= 0 and ::isatty(saved_fd) == 1;
    if (parent_stdin_available) { set_nonblock(stdin_channel.m_orig_fd); }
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
    std::array<char, k_pipe_read_buffer_bytes> buffer {};
    const ssize_t bytes_read = ::read(channel.m_read_fd, buffer.data(), buffer.size());
    if (bytes_read > 0) {
        const std::string_view chunk {buffer.data(), static_cast<std::size_t>(bytes_read)};
        callbacks.emitOutput(stream, chunk);
        if (mirror.load(std::memory_order_acquire)) { (void)write_all_fd(channel.m_orig_fd, chunk); }
        return true;
    }
    if (bytes_read == 0) { channel.m_eof = true; }
    return false;
}

void flush_parent_stdin_line(PendingLineBuffer & pending_line, const IoRedirectCallbacks & callbacks) noexcept
{
    if (not pending_line.isEmpty() and pending_line.view().back() == '\r') { pending_line.popBack(); }
    callbacks.emitParentStdin(pending_line.view());
    pending_line.clear();
}

bool read_parent_stdin_once(
    PosixStdinChannel & stdin_channel, bool & parent_stdin_available, const IoRedirectCallbacks & callbacks) noexcept
{
    if (stdin_channel.m_orig_fd < 0) { return false; }
    std::array<char, k_parent_stdin_buffer_bytes> buffer {};
    const ssize_t bytes_read = ::read(stdin_channel.m_orig_fd, buffer.data(), buffer.size());
    if (bytes_read <= 0) {
        if (bytes_read == 0) { parent_stdin_available = false; }
        return false;
    }
    for (const char ch : std::string_view {buffer.data(), static_cast<std::size_t>(bytes_read)}) {
        if (ch != '\n') { (void)stdin_channel.m_pending_line.pushBack(ch); continue; }
        flush_parent_stdin_line(stdin_channel.m_pending_line, callbacks);
    }
    return true;
}

nfds_t collect_poll_fds(
    std::span<pollfd, k_max_poll_fds> poll_fds, int wake_read_fd,
    std::span<const PosixOutputChannel> outputs, bool forward_parent_stdin, int orig_stdin_fd) noexcept
{
    nfds_t count = 0;
    if (wake_read_fd >= 0) { poll_fds[count++] = {.fd = wake_read_fd, .events = POLLIN, .revents = 0}; }
    for (const PosixOutputChannel & channel : outputs) {
        if (channel.m_read_fd >= 0 and not channel.m_eof) { poll_fds[count++] = {.fd = channel.m_read_fd, .events = POLLIN, .revents = 0}; }
    }
    if (forward_parent_stdin and orig_stdin_fd >= 0) { poll_fds[count++] = {.fd = orig_stdin_fd, .events = POLLIN, .revents = 0}; }
    return count;
}

} // namespace

} // namespace lcf::console::details
