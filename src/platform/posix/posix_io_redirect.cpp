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
#include <cstdint>
#include <cstdio>
#include <expected>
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
constexpr std::size_t k_original_stdin_buffer_bytes = 256u;
constexpr std::size_t k_wake_drain_buffer_bytes = 64u;

void close_fd(int & fd) noexcept;
void set_cloexec(int fd) noexcept;
void set_nonblock(int fd) noexcept;
void restore_target_fd(int orig_fd, int target_fd) noexcept;
[[nodiscard]] std::error_code last_posix_error(errc fallback = errc::io_redirect_failed) noexcept;
[[nodiscard]] std::error_code write_all_fd(int fd, std::string_view bytes) noexcept;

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

    [[nodiscard]] int readFd() const noexcept { return m_read_fd; }
private:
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
private:
    int m_read_fd = -1;
    int m_write_fd = -1;
};

} // namespace

class IoRedirector::Backend
{
public:
    Backend() noexcept = default;
    ~Backend() noexcept = default;
    Backend(const Backend &) = delete;
    Backend & operator=(const Backend &) = delete;
public:
    [[nodiscard]] std::error_code attachOutput(std::size_t channel_index) noexcept;
    [[nodiscard]] std::error_code attachStdin() noexcept;
    void detach(
        StandardStreamFlags active_streams, std::mutex & stdin_mutex,
        const IoRedirectCallbacks & callbacks, IoStateFlags state) noexcept;
    [[nodiscard]] std::error_code writeStdin(std::string_view utf8_bytes) noexcept;
    [[nodiscard]] bool readReadyIo(const IoRedirectCallbacks & callbacks, IoStateFlags state) noexcept;
    [[nodiscard]] bool hasPendingIo(IoStateFlags state) const noexcept;
    [[nodiscard]] std::expected<bool, std::error_code> waitUntil(clock_t::time_point deadline, IoStateFlags state) const noexcept;
    void signalWake() const noexcept { m_wake_pipe.signal(); }
    void resetWake() const noexcept { m_wake_pipe.drain(); }
private:
    [[nodiscard]] bool canForwardOriginalStdin(IoStateFlags state) const noexcept
    { return has_flags(state, IoStateFlags::eForwardOriginalStdin) and m_stdin.m_original_available and m_stdin.m_orig_fd >= 0; }
    [[nodiscard]] bool readOutputPipe(
        PosixOutputChannel & channel, StreamKind stream,
        const IoRedirectCallbacks & callbacks, bool mirror_original) noexcept;
    [[nodiscard]] bool readOriginalStdin(const IoRedirectCallbacks & callbacks) noexcept;
    [[nodiscard]] nfds_t collectPollFds(
        std::span<pollfd, k_max_poll_fds> poll_fds, bool include_wake, IoStateFlags state) const noexcept;
private:
    std::array<PosixOutputChannel, k_output_channel_count> m_outputs {};
    PosixStdinChannel m_stdin {};
    PosixWakePipe m_wake_pipe {};
};

IoRedirector::IoRedirector() : m_backend_up(std::make_unique<Backend>()) {}

IoRedirector::~IoRedirector() noexcept
{
    this->detach();
}

std::error_code IoRedirector::attach(StandardStreamFlags streams, ConsoleFlags behavior_flags, IoRedirectCallbacks callbacks) noexcept
{
    if (this->isAttached()) { return make_error_code(errc::already_attached); }
    m_callbacks = std::move(callbacks);
    m_state.fetch_and(static_cast<std::uint8_t>(~std::to_underlying(IoStateFlags::eBehaviorMask)), std::memory_order_acq_rel);
    this->addFlags(behavior_flags);
    flush_standard_output_streams();

    for (const OutputChannelSpec & spec : k_output_channel_specs) {
        if (not has_flags(streams, spec.m_stream_flag)) { continue; }
        if (const std::error_code ec = m_backend_up->attachOutput(spec.m_index)) {
            this->detach();
            return ec;
        }
        m_active_streams |= spec.m_stream_flag;
    }

    if (has_flags(streams, StandardStreamFlags::eStdin)) {
        if (const std::error_code ec = m_backend_up->attachStdin()) {
            this->detach();
            return ec;
        }
        m_active_streams |= StandardStreamFlags::eStdin;
    }

    m_state.fetch_or(std::to_underlying(IoStateFlags::eAttached), std::memory_order_acq_rel);
    return {};
}

void IoRedirector::detach() noexcept
{
    constexpr std::uint8_t k_attached_bit = std::to_underlying(IoStateFlags::eAttached);
    const std::uint8_t prev = m_state.fetch_and(static_cast<std::uint8_t>(~k_attached_bit), std::memory_order_acq_rel);
    if ((prev & k_attached_bit) == 0u and m_active_streams == StandardStreamFlags::eNone) { return; }
    const StandardStreamFlags active = std::exchange(m_active_streams, StandardStreamFlags::eNone);
    m_backend_up->detach(active, m_stdin_mutex, m_callbacks, static_cast<IoStateFlags>(prev));
    this->wake();
}

std::error_code IoRedirector::writeStdin(std::string_view utf8_bytes) noexcept
{
    if (utf8_bytes.empty()) { return {}; }
    std::scoped_lock lock {m_stdin_mutex};
    return m_backend_up->writeStdin(utf8_bytes);
}

bool IoRedirector::drainReadyIo() noexcept
{
    m_backend_up->resetWake();
    m_state.fetch_and(static_cast<std::uint8_t>(~std::to_underlying(IoStateFlags::eWakePending)), std::memory_order_acq_rel);
    bool processed = false;
    while (true) {
        const auto state = static_cast<IoStateFlags>(m_state.load(std::memory_order_acquire));
        if (not m_backend_up->readReadyIo(m_callbacks, state)) { break; }
        processed = true;
    }
    return processed;
}

bool IoRedirector::hasPendingIo() const noexcept
{
    const auto state = static_cast<IoStateFlags>(m_state.load(std::memory_order_acquire));
    return m_backend_up->hasPendingIo(state);
}

bool IoRedirector::canWait() const noexcept
{
    const auto state = static_cast<IoStateFlags>(m_state.load(std::memory_order_acquire));
    return not has_flags(state, IoStateFlags::eWakePending) and not m_backend_up->hasPendingIo(state);
}

std::error_code IoRedirector::waitUntil(clock_t::time_point deadline) noexcept
{
    constexpr std::uint8_t k_wake_bit = std::to_underlying(IoStateFlags::eWakePending);
    m_backend_up->resetWake();
    const std::uint8_t prev = m_state.fetch_and(static_cast<std::uint8_t>(~k_wake_bit), std::memory_order_acq_rel);
    const auto state = static_cast<IoStateFlags>(prev & ~k_wake_bit);
    if ((prev & k_wake_bit) != 0u or m_backend_up->hasPendingIo(state)) { return {}; }
    const auto wait_result = m_backend_up->waitUntil(deadline, state);
    if (not wait_result) { return wait_result.error(); }
    if (*wait_result) {
        m_backend_up->resetWake();
        m_state.fetch_and(static_cast<std::uint8_t>(~k_wake_bit), std::memory_order_acq_rel);
    }
    return {};
}

void IoRedirector::wake() noexcept
{
    m_state.fetch_or(std::to_underlying(IoStateFlags::eWakePending), std::memory_order_acq_rel);
    m_backend_up->signalWake();
}

std::error_code IoRedirector::Backend::attachOutput(std::size_t channel_index) noexcept
{
    PosixOutputChannel & channel = m_outputs[channel_index];
    const int target_fd = k_output_fds[channel_index];
    int saved_fd = ::dup(target_fd);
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

std::error_code IoRedirector::Backend::attachStdin() noexcept
{
    int saved_fd = ::dup(STDIN_FILENO);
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

    m_stdin.m_orig_fd = saved_fd;
    m_stdin.m_write_fd = pipe_fds[1];
    m_stdin.m_original_available = saved_fd >= 0 and ::isatty(saved_fd) == 1;
    if (m_stdin.m_original_available) { set_nonblock(m_stdin.m_orig_fd); }
    return {};
}

void IoRedirector::Backend::detach(
    StandardStreamFlags active_streams, std::mutex & stdin_mutex,
    const IoRedirectCallbacks & callbacks, IoStateFlags state) noexcept
{
    const bool mirror_original = has_flags(state, IoStateFlags::eMirrorOriginalStreams);
    flush_standard_output_streams();
    m_stdin.m_original_available = false;

    for (auto && [channel, spec] : std::views::zip(m_outputs, k_output_channel_specs)) {
        if (not has_flags(active_streams, spec.m_stream_flag)) { continue; }
        restore_target_fd(channel.m_orig_fd, k_output_fds[spec.m_index]);
    }
    if (has_flags(active_streams, StandardStreamFlags::eStdin)) {
        {
            std::scoped_lock lock {stdin_mutex};
            close_fd(m_stdin.m_write_fd);
        }
        restore_target_fd(m_stdin.m_orig_fd, STDIN_FILENO);
    }

    // Drain any remaining bytes buffered in the pipes now that write ends are closed.
    for (auto && [channel, spec] : std::views::zip(m_outputs, k_output_channel_specs)) {
        while (this->readOutputPipe(channel, spec.m_stream, callbacks, mirror_original)) {}
        channel.close();
    }
    close_fd(m_stdin.m_orig_fd);
    m_stdin.m_pending_line.clear();
}

std::error_code IoRedirector::Backend::writeStdin(std::string_view utf8_bytes) noexcept
{
    if (m_stdin.m_write_fd < 0) { return make_error_code(errc::not_attached); }
    return write_all_fd(m_stdin.m_write_fd, utf8_bytes);
}

bool IoRedirector::Backend::readReadyIo(const IoRedirectCallbacks & callbacks, IoStateFlags state) noexcept
{
    const bool mirror_original = has_flags(state, IoStateFlags::eMirrorOriginalStreams);
    bool processed = false;
    for (auto && [channel, spec] : std::views::zip(m_outputs, k_output_channel_specs)) {
        if (this->readOutputPipe(channel, spec.m_stream, callbacks, mirror_original)) { processed = true; }
    }
    if (this->canForwardOriginalStdin(state) and this->readOriginalStdin(callbacks)) {
        processed = true;
    }
    return processed;
}

bool IoRedirector::Backend::hasPendingIo(IoStateFlags state) const noexcept
{
    std::array<pollfd, k_max_poll_fds> poll_fds {};
    const nfds_t count = this->collectPollFds(poll_fds, false, state);
    if (count == 0u or ::poll(poll_fds.data(), count, 0) <= 0) { return false; }
    return std::ranges::any_of(
        std::span {poll_fds}.first(count), [](const pollfd & entry) noexcept { return (entry.revents & POLLIN) != 0; });
}

std::expected<bool, std::error_code> IoRedirector::Backend::waitUntil(clock_t::time_point deadline, IoStateFlags state) const noexcept
{
    std::array<pollfd, k_max_poll_fds> poll_fds {};
    const bool has_wake = m_wake_pipe.readFd() >= 0;
    const nfds_t count = this->collectPollFds(poll_fds, has_wake, state);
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

bool IoRedirector::Backend::readOutputPipe(
    PosixOutputChannel & channel, StreamKind stream,
    const IoRedirectCallbacks & callbacks, bool mirror_original) noexcept
{
    if (channel.m_read_fd < 0 or channel.m_eof) { return false; }
    std::array<char, k_pipe_read_buffer_bytes> buffer {};
    const ssize_t bytes_read = ::read(channel.m_read_fd, buffer.data(), buffer.size());
    if (bytes_read > 0) {
        const std::string_view chunk {buffer.data(), static_cast<std::size_t>(bytes_read)};
        callbacks.emitOutput(stream, chunk);
        if (mirror_original) { (void)write_all_fd(channel.m_orig_fd, chunk); }
        return true;
    }
    if (bytes_read == 0) { channel.m_eof = true; }
    return false;
}

bool IoRedirector::Backend::readOriginalStdin(const IoRedirectCallbacks & callbacks) noexcept
{
    if (m_stdin.m_orig_fd < 0) { return false; }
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

nfds_t IoRedirector::Backend::collectPollFds(
    std::span<pollfd, k_max_poll_fds> poll_fds, bool include_wake, IoStateFlags state) const noexcept
{
    nfds_t count = 0;
    if (include_wake and m_wake_pipe.readFd() >= 0) {
        poll_fds[count++] = {.fd = m_wake_pipe.readFd(), .events = POLLIN, .revents = 0};
    }
    for (const PosixOutputChannel & channel : m_outputs) {
        if (channel.m_read_fd >= 0 and not channel.m_eof) { poll_fds[count++] = {.fd = channel.m_read_fd, .events = POLLIN, .revents = 0}; }
    }
    if (this->canForwardOriginalStdin(state)) {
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
