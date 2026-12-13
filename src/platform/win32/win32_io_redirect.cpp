#include "platform/IoRedirectBackend.h"

#include "internal/utf8.h"

#include <console/error.h>

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <expected>
#include <iostream>
#include <mutex>
#include <ranges>
#include <span>

namespace lcf::console::details {

namespace stdr = std::ranges;
namespace stdv = std::views;

namespace {

constexpr int k_stdin_fd = 0;
constexpr int k_stdout_fd = 1;
constexpr int k_stderr_fd = 2;
constexpr std::array<int, k_output_channel_count> k_output_fds {k_stdout_fd, k_stderr_fd};
constexpr std::array<DWORD, k_output_channel_count> k_output_std_handles {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};
constexpr std::size_t k_max_wait_handles = k_output_channel_count + 2u;
constexpr std::size_t k_handle_write_chunk_bytes = 32768u;
constexpr std::size_t k_stdin_write_chunk_bytes = 16384u;
constexpr DWORD k_stdin_pipe_buffer_bytes = 16384u;
constexpr DWORD k_close_drain_timeout_ms = 200u;
constexpr std::size_t k_console_event_batch_size = 32u;
constexpr wchar_t k_utf16_surrogate_mask = 0xFC00u;
constexpr wchar_t k_utf16_high_surrogate = 0xD800u;
constexpr wchar_t k_utf16_low_surrogate = 0xDC00u;
constexpr char32_t k_utf16_surrogate_payload_mask = 0x3FFu;
constexpr unsigned k_utf16_surrogate_payload_bits = 10u;
constexpr char32_t k_utf16_supplementary_base = 0x10000u;
constexpr wchar_t k_ascii_printable_min = 0x20u;
constexpr wchar_t k_ascii_del = 0x7Fu;

void write_all_handle(HANDLE handle, std::string_view bytes) noexcept;
HANDLE restore_standard_fd(UniqueCrtFd & orig_fd, int target_fd, DWORD std_handle_id, HANDLE fallback_handle) noexcept;
std::error_code last_win32_error(errc fallback = errc::io_redirect_failed) noexcept;
std::error_code last_crt_error(errc fallback = errc::io_redirect_failed) noexcept;

} // namespace

IoRedirectBackend::IoRedirectBackend() noexcept { m_native.m_wake_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr)); }
IoRedirectBackend::~IoRedirectBackend() noexcept = default;
void IoRedirectBackend::signalWake() const noexcept { if (m_native.m_wake_event) { SetEvent(m_native.m_wake_event.get()); } }
void IoRedirectBackend::resetWake() const noexcept { if (m_native.m_wake_event) { ResetEvent(m_native.m_wake_event.get()); } }

std::error_code IoRedirectBackend::attachOutput(std::size_t channel_index) noexcept
{
    Win32OutputChannel & channel = m_native.m_outputs[channel_index];
    const int target_fd = k_output_fds[channel_index];
    const DWORD std_handle_id = k_output_std_handles[channel_index];
    UniqueCrtFd saved_fd {_dup(target_fd)};
    HANDLE live_orig_handle = GetStdHandle(std_handle_id);
    // Keep a live OS handle across _dup2 (which closes target_fd's prior OS handle).
    if (saved_fd) { live_orig_handle = reinterpret_cast<HANDLE>(_get_osfhandle(saved_fd.get())); }

    auto pipe_pair = create_overlapped_pipe_pair();
    if (not pipe_pair) { return pipe_pair.error(); }

    UniqueCrtFd write_fd {_open_osfhandle(reinterpret_cast<intptr_t>(pipe_pair->m_write.get()), _O_WRONLY | _O_BINARY)};
    if (not write_fd) { return last_crt_error(); }
    (void)pipe_pair->m_write.release();
    if (_dup2(write_fd.get(), target_fd) != 0) { return last_crt_error(); }
    write_fd.reset();
    SetStdHandle(std_handle_id, reinterpret_cast<HANDLE>(_get_osfhandle(target_fd)));
    disable_standard_output_buffering(channel_index);

    channel.m_orig_fd = std::move(saved_fd);
    channel.m_orig_handle = live_orig_handle;
    if (const std::error_code ec = channel.m_pipe.init(std::move(pipe_pair->m_read))) {
        (void)restore_standard_fd(channel.m_orig_fd, target_fd, std_handle_id, channel.m_orig_handle);
        channel.m_orig_handle = nullptr;
        return ec;
    }
    if (channel_index == k_stdout_channel_index) { m_native.m_saved_output.enableUtf8Vt(live_orig_handle); }
    return {};
}

std::error_code IoRedirectBackend::attachStdin() noexcept
{
    UniqueCrtFd saved_fd {_dup(k_stdin_fd)};
    HANDLE live_orig_handle = GetStdHandle(STD_INPUT_HANDLE);
    if (saved_fd) { live_orig_handle = reinterpret_cast<HANDLE>(_get_osfhandle(saved_fd.get())); }

    HANDLE raw_read = nullptr;
    HANDLE raw_write = nullptr;
    if (not CreatePipe(&raw_read, &raw_write, nullptr, k_stdin_pipe_buffer_bytes)) {
        return last_win32_error();
    }
    UniqueKernelHandle read_handle {raw_read};
    UniqueKernelHandle write_handle {raw_write};

    UniqueCrtFd read_fd {_open_osfhandle(reinterpret_cast<intptr_t>(read_handle.get()), _O_RDONLY | _O_BINARY)};
    if (not read_fd) { return last_crt_error(); }
    (void)read_handle.release();
    if (_dup2(read_fd.get(), k_stdin_fd) != 0) { return last_crt_error(); }
    read_fd.reset();
    SetStdHandle(STD_INPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(k_stdin_fd)));
    std::clearerr(stdin);
    std::cin.clear();

    m_native.m_stdin.m_orig_fd = std::move(saved_fd);
    m_native.m_stdin.m_orig_handle = live_orig_handle;
    m_native.m_stdin.m_write_handle = std::move(write_handle);
    m_native.m_stdin.m_original_available = false;
    if (Win32KernelHandleTraits::isValid(live_orig_handle)) {
        DWORD mode = 0;
        m_native.m_stdin.m_original_available = (GetConsoleMode(live_orig_handle, &mode) != FALSE);
    }
    return {};
}

void IoRedirectBackend::detach(
    StandardStreamFlags active_stream_flags, std::mutex & stdin_mutex,
    const IoRedirectCallbacks & callbacks, ConsoleFlags console_flags) noexcept
{
    const bool mirror_host_output = not has_flags(console_flags, ConsoleFlags::eNoHostOutput);
    m_native.m_stdin.m_original_available = false;

    m_native.m_saved_output.restore();
    for (auto && [channel, spec] : stdv::zip(m_native.m_outputs, k_output_channel_specs)) {
        if (not has_flags(active_stream_flags, spec.m_stream_flag)) { continue; }
        channel.m_orig_handle = restore_standard_fd(
            channel.m_orig_fd, k_output_fds[spec.m_index], k_output_std_handles[spec.m_index], channel.m_orig_handle);
    }

    if (has_flags(active_stream_flags, StandardStreamFlags::eStdin)) {
        {
            std::scoped_lock lock {stdin_mutex};
            m_native.m_stdin.m_write_handle.reset();
        }
        (void)restore_standard_fd(m_native.m_stdin.m_orig_fd, k_stdin_fd, STD_INPUT_HANDLE, m_native.m_stdin.m_orig_handle);
    }

    // Drain any bytes still buffered in the pipes now that write ends are closed.
    for (auto && [channel, spec] : stdv::zip(m_native.m_outputs, k_output_channel_specs)) {
        m_native.drainOutputPipeOnClose(channel, spec.m_stream_kind, callbacks, mirror_host_output);
        channel.close();
    }
    m_native.m_stdin.m_orig_handle = nullptr;
    m_native.m_stdin.m_original_input.m_pending_line.clear();
    m_native.m_stdin.m_original_input.m_high_surrogate = 0;
}

std::error_code IoRedirectBackend::writeStdin(std::string_view utf8_bytes) noexcept
{
    if (not m_native.m_stdin.m_write_handle) { return make_error_code(errc::not_attached); }
    while (not utf8_bytes.empty()) {
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(utf8_bytes.size(), k_stdin_write_chunk_bytes));
        DWORD written = 0;
        if (not WriteFile(m_native.m_stdin.m_write_handle.get(), utf8_bytes.data(), chunk, &written, nullptr) or written == 0u) {
            return last_win32_error(errc::io_write_failed);
        }
        utf8_bytes.remove_prefix(written);
    }
    return {};
}

bool IoRedirectBackend::readReadyIo(const IoRedirectCallbacks & callbacks, ConsoleFlags console_flags) noexcept
{
    const bool mirror_host_output = not has_flags(console_flags, ConsoleFlags::eNoHostOutput);
    bool processed = false;
    for (auto && [channel, spec] : stdv::zip(m_native.m_outputs, k_output_channel_specs)) {
        if (m_native.readOutputPipe(channel, spec.m_stream_kind, callbacks, mirror_host_output)) { processed = true; }
    }
    if (m_native.canReadHostInput(console_flags) and m_native.readHostInput(callbacks, mirror_host_output)) {
        processed = true;
    }
    return processed;
}

bool IoRedirectBackend::hasPendingIo(ConsoleFlags console_flags) const noexcept
{
    const bool any_output_ready = stdr::any_of(
        m_native.m_outputs, [](const Win32OutputChannel & channel) noexcept { return channel.m_pipe.isReady(); });
    if (any_output_ready) { return true; }
    if (not m_native.canReadHostInput(console_flags)) { return false; }
    DWORD available_events = 0;
    return GetNumberOfConsoleInputEvents(m_native.m_stdin.m_orig_handle, &available_events) and available_events > 0u;
}

std::expected<bool, std::error_code> IoRedirectBackend::wait(
    std::optional<clock_t::time_point> deadline, ConsoleFlags console_flags) const noexcept
{
    std::array<HANDLE, k_max_wait_handles> handles {};
    DWORD count = 0;
    if (m_native.m_wake_event) { handles[count++] = m_native.m_wake_event.get(); }
    for (const Win32OutputChannel & channel : m_native.m_outputs) {
        if (channel.m_pipe.isWaitable()) { handles[count++] = channel.m_pipe.getEvent(); }
    }
    if (m_native.canReadHostInput(console_flags)) { handles[count++] = m_native.m_stdin.m_orig_handle; }
    if (count == 0u) { return false; }

    const DWORD timeout_ms = compute_wait_timeout_ms<DWORD>(deadline, INFINITE, static_cast<std::int64_t>(INFINITE - 1u));
    const DWORD wait_result = WaitForMultipleObjects(count, handles.data(), FALSE, timeout_ms);
    if (wait_result == WAIT_FAILED) { return std::unexpected(std::error_code {static_cast<int>(GetLastError()), std::system_category()}); }
    return wait_result == WAIT_OBJECT_0 and m_native.m_wake_event.isValid();
}

bool NativeIoRedirect::readOutputPipe(
    Win32OutputChannel & channel, StreamKind stream_kind,
    const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept
{
    const std::optional<std::string_view> chunk = channel.m_pipe.tryRead();
    if (not chunk.has_value()) { return false; }
    callbacks.emitOutput(stream_kind, *chunk);
    if (mirror_host_output) { write_all_handle(channel.m_orig_handle, *chunk); }
    channel.m_pipe.arm();
    return true;
}

void NativeIoRedirect::drainOutputPipeOnClose(
    Win32OutputChannel & channel, StreamKind stream_kind,
    const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept
{
    while (true) {
        if (not channel.m_pipe.waitPending(k_close_drain_timeout_ms)) { break; }
        if (not this->readOutputPipe(channel, stream_kind, callbacks, mirror_host_output)) { break; }
    }
}

bool NativeIoRedirect::readHostInput(const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept
{
    DWORD available_events = 0;
    if (not GetNumberOfConsoleInputEvents(m_stdin.m_orig_handle, &available_events) or available_events == 0u) { return false; }

    std::array<INPUT_RECORD, k_console_event_batch_size> records {};
    DWORD count = 0;
    const DWORD to_read = std::min<DWORD>(available_events, static_cast<DWORD>(records.size()));
    if (not ReadConsoleInputW(m_stdin.m_orig_handle, records.data(), to_read, &count) or count == 0u) { return false; }

    HANDLE orig_stdout = m_outputs[k_stdout_channel_index].m_orig_handle;
    bool processed = false;
    for (const INPUT_RECORD & record : std::span {records}.first(count)) {
        if (record.EventType != KEY_EVENT or not record.Event.KeyEvent.bKeyDown) { continue; }
        processed = true;
        this->handleHostKeyChar(record.Event.KeyEvent.uChar.UnicodeChar, orig_stdout, callbacks, mirror_host_output);
    }
    return processed;
}

void NativeIoRedirect::appendAndMirrorCodepoint(char32_t codepoint, HANDLE orig_stdout, bool mirror_host_output) noexcept
{
    const Utf8Encoded encoded = encode_utf8(codepoint);
    if (encoded.isEmpty() or not m_stdin.m_original_input.m_pending_line.append(encoded.view())) { return; }
    if (mirror_host_output) { write_all_handle(orig_stdout, encoded.view()); }
}

void NativeIoRedirect::handleHostEnter(HANDLE orig_stdout, const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept
{
    if (mirror_host_output) { write_all_handle(orig_stdout, "\r\n"); }
    callbacks.emitHostInput(m_stdin.m_original_input.m_pending_line.view());
    m_stdin.m_original_input.m_pending_line.clear();
    m_stdin.m_original_input.m_high_surrogate = 0;
}

void NativeIoRedirect::handleHostBackspace(HANDLE orig_stdout, bool mirror_host_output) noexcept
{
    m_stdin.m_original_input.m_high_surrogate = 0;
    if (m_stdin.m_original_input.m_pending_line.isEmpty()) { return; }
    const std::string_view current = m_stdin.m_original_input.m_pending_line.view();
    m_stdin.m_original_input.m_pending_line.truncate(prev_utf8_index(current, current.size()));
    if (mirror_host_output) { write_all_handle(orig_stdout, "\b \b"); }
}

void NativeIoRedirect::handleHostLowSurrogate(wchar_t low_unit, HANDLE orig_stdout, bool mirror_host_output) noexcept
{
    if (m_stdin.m_original_input.m_high_surrogate == 0) { return; }
    const char32_t high = static_cast<char32_t>(m_stdin.m_original_input.m_high_surrogate) & k_utf16_surrogate_payload_mask;
    const char32_t low = static_cast<char32_t>(low_unit) & k_utf16_surrogate_payload_mask;
    const char32_t codepoint = k_utf16_supplementary_base + ((high << k_utf16_surrogate_payload_bits) | low);
    m_stdin.m_original_input.m_high_surrogate = 0;
    this->appendAndMirrorCodepoint(codepoint, orig_stdout, mirror_host_output);
}

void NativeIoRedirect::handleHostKeyChar(
    wchar_t ch, HANDLE orig_stdout, const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept
{
    if (ch == L'\r') { this->handleHostEnter(orig_stdout, callbacks, mirror_host_output); return; }
    if (ch == L'\b') { this->handleHostBackspace(orig_stdout, mirror_host_output); return; }
    if ((ch & k_utf16_surrogate_mask) == k_utf16_high_surrogate) { m_stdin.m_original_input.m_high_surrogate = ch; return; }
    if ((ch & k_utf16_surrogate_mask) == k_utf16_low_surrogate) {
        this->handleHostLowSurrogate(ch, orig_stdout, mirror_host_output);
        return;
    }
    if (ch >= k_ascii_printable_min and ch != k_ascii_del) {
        m_stdin.m_original_input.m_high_surrogate = 0;
        this->appendAndMirrorCodepoint(static_cast<char32_t>(ch), orig_stdout, mirror_host_output);
    }
}

namespace {

void write_all_handle(HANDLE handle, std::string_view bytes) noexcept
{
    if (not Win32KernelHandleTraits::isValid(handle)) { return; }
    while (not bytes.empty()) {
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), k_handle_write_chunk_bytes));
        DWORD written = 0;
        if (not WriteFile(handle, bytes.data(), chunk, &written, nullptr) or written == 0u) { break; }
        bytes.remove_prefix(written);
    }
}

HANDLE restore_standard_fd(UniqueCrtFd & orig_fd, int target_fd, DWORD std_handle_id, HANDLE fallback_handle) noexcept
{
    if (orig_fd) {
        (void)_dup2(orig_fd.get(), target_fd);
        orig_fd.reset();
        HANDLE restored = reinterpret_cast<HANDLE>(_get_osfhandle(target_fd));
        SetStdHandle(std_handle_id, restored);
        return restored;
    }
    (void)_close(target_fd);
    SetStdHandle(std_handle_id, fallback_handle);
    return fallback_handle;
}

std::error_code last_win32_error(errc fallback) noexcept
{
    const DWORD code = GetLastError();
    if (code != ERROR_SUCCESS) { return {static_cast<int>(code), std::system_category()}; }
    return make_error_code(fallback);
}

std::error_code last_crt_error(errc fallback) noexcept
{
    if (errno != 0) { return {errno, std::generic_category()}; }
    return make_error_code(fallback);
}

} // namespace

} // namespace lcf::console::details
