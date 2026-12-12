#include "platform/IoRedirectBackend.h"

#include "internal/utf8.h"

#include <console/error.h>

#include <windows.h>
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
#include <utility>

namespace lcf::console::details {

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

void close_handle(HANDLE & handle) noexcept;
void close_crt_fd(int & fd) noexcept;
void write_all_handle(HANDLE handle, std::string_view bytes) noexcept;
[[nodiscard]] HANDLE restore_standard_fd(int & orig_fd, int target_fd, DWORD std_handle_id, HANDLE fallback_handle) noexcept;
[[nodiscard]] std::error_code last_win32_error(errc fallback = errc::io_redirect_failed) noexcept;
[[nodiscard]] std::error_code last_crt_error(errc fallback = errc::io_redirect_failed) noexcept;

} // namespace

IoRedirectBackend::IoRedirectBackend() noexcept { m_native.m_wake_event = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
IoRedirectBackend::~IoRedirectBackend() noexcept { close_handle(m_native.m_wake_event); }
void IoRedirectBackend::signalWake() const noexcept { if (m_native.m_wake_event) { SetEvent(m_native.m_wake_event); } }
void IoRedirectBackend::resetWake() const noexcept { if (m_native.m_wake_event) { ResetEvent(m_native.m_wake_event); } }

std::error_code IoRedirectBackend::attachOutput(std::size_t channel_index) noexcept
{
    Win32OutputChannel & channel = m_native.m_outputs[channel_index];
    const int target_fd = k_output_fds[channel_index];
    const DWORD std_handle_id = k_output_std_handles[channel_index];
    int saved_fd = _dup(target_fd);
    HANDLE fallback_handle = GetStdHandle(std_handle_id);
    // Keep a live OS handle across _dup2 (which closes target_fd's prior OS handle).
    HANDLE live_orig_handle = (saved_fd >= 0) ? reinterpret_cast<HANDLE>(_get_osfhandle(saved_fd)) : fallback_handle;

    auto pipe_pair = create_overlapped_pipe_pair();
    if (not pipe_pair) { close_crt_fd(saved_fd); return pipe_pair.error(); }

    int write_fd = _open_osfhandle(reinterpret_cast<intptr_t>(pipe_pair->m_write), _O_WRONLY | _O_BINARY);
    if (write_fd < 0 or _dup2(write_fd, target_fd) != 0) {
        const std::error_code ec = last_crt_error();
        if (write_fd >= 0) { close_crt_fd(write_fd); }
        else { close_handle(pipe_pair->m_write); }
        close_handle(pipe_pair->m_read);
        close_crt_fd(saved_fd);
        return ec;
    }
    close_crt_fd(write_fd);
    SetStdHandle(std_handle_id, reinterpret_cast<HANDLE>(_get_osfhandle(target_fd)));
    disable_standard_output_buffering(channel_index);

    channel.m_orig_fd = saved_fd;
    channel.m_orig_handle = live_orig_handle;
    if (const std::error_code ec = channel.m_pipe.init(pipe_pair->m_read)) {
        close_handle(pipe_pair->m_read);
        (void)restore_standard_fd(channel.m_orig_fd, target_fd, std_handle_id, channel.m_orig_handle);
        channel.m_orig_handle = nullptr;
        return ec;
    }
    if (channel_index == k_stdout_channel_index) { m_native.m_saved_output.enableUtf8Vt(live_orig_handle); }
    return {};
}

std::error_code IoRedirectBackend::attachStdin() noexcept
{
    int saved_fd = _dup(k_stdin_fd);
    HANDLE fallback_handle = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE live_orig_handle = (saved_fd >= 0) ? reinterpret_cast<HANDLE>(_get_osfhandle(saved_fd)) : fallback_handle;

    HANDLE read_handle = nullptr;
    HANDLE write_handle = nullptr;
    if (not CreatePipe(&read_handle, &write_handle, nullptr, k_stdin_pipe_buffer_bytes)) {
        const std::error_code ec = last_win32_error();
        close_crt_fd(saved_fd);
        return ec;
    }

    int read_fd = _open_osfhandle(reinterpret_cast<intptr_t>(read_handle), _O_RDONLY | _O_BINARY);
    if (read_fd < 0 or _dup2(read_fd, k_stdin_fd) != 0) {
        const std::error_code ec = last_crt_error();
        if (read_fd >= 0) { close_crt_fd(read_fd); }
        else { close_handle(read_handle); }
        close_handle(write_handle);
        close_crt_fd(saved_fd);
        return ec;
    }
    close_crt_fd(read_fd);
    SetStdHandle(STD_INPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(k_stdin_fd)));
    std::clearerr(stdin);
    std::cin.clear();

    m_native.m_stdin.m_orig_fd = saved_fd;
    m_native.m_stdin.m_orig_handle = live_orig_handle;
    m_native.m_stdin.m_write_handle = write_handle;
    m_native.m_stdin.m_original_available = false;
    if (live_orig_handle and live_orig_handle != INVALID_HANDLE_VALUE) {
        DWORD mode = 0;
        m_native.m_stdin.m_original_available = (GetConsoleMode(live_orig_handle, &mode) != FALSE);
    }
    return {};
}

void IoRedirectBackend::detach(
    StandardStreamFlags active_stream_flags, std::mutex & stdin_mutex,
    const IoRedirectCallbacks & callbacks, ConsoleFlags console_flags) noexcept
{
    const bool mirror_original = has_flags(console_flags, ConsoleFlags::eMirrorOriginalStreams);
    m_native.m_stdin.m_original_available = false;

    m_native.m_saved_output.restore();
    for (auto && [channel, spec] : std::views::zip(m_native.m_outputs, k_output_channel_specs)) {
        if (not has_flags(active_stream_flags, spec.m_stream_flag)) { continue; }
        channel.m_orig_handle = restore_standard_fd(
            channel.m_orig_fd, k_output_fds[spec.m_index], k_output_std_handles[spec.m_index], channel.m_orig_handle);
    }

    if (has_flags(active_stream_flags, StandardStreamFlags::eStdin)) {
        {
            std::scoped_lock lock {stdin_mutex};
            close_handle(m_native.m_stdin.m_write_handle);
        }
        (void)restore_standard_fd(m_native.m_stdin.m_orig_fd, k_stdin_fd, STD_INPUT_HANDLE, m_native.m_stdin.m_orig_handle);
    }

    // Drain any bytes still buffered in the pipes now that write ends are closed.
    for (auto && [channel, spec] : std::views::zip(m_native.m_outputs, k_output_channel_specs)) {
        m_native.drainOutputPipeOnClose(channel, spec.m_stream_kind, callbacks, mirror_original);
        channel.close();
    }
    m_native.m_stdin.m_orig_handle = nullptr;
    m_native.m_stdin.m_original_input.m_pending_line.clear();
    m_native.m_stdin.m_original_input.m_high_surrogate = 0;
}

std::error_code IoRedirectBackend::writeStdin(std::string_view utf8_bytes) noexcept
{
    if (not m_native.m_stdin.m_write_handle) { return make_error_code(errc::not_attached); }
    std::size_t offset = 0;
    while (offset < utf8_bytes.size()) {
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(utf8_bytes.size() - offset, k_stdin_write_chunk_bytes));
        DWORD written = 0;
        if (not WriteFile(m_native.m_stdin.m_write_handle, utf8_bytes.data() + offset, chunk, &written, nullptr) or written == 0u) {
            return last_win32_error(errc::io_write_failed);
        }
        offset += written;
    }
    return {};
}

bool IoRedirectBackend::readReadyIo(const IoRedirectCallbacks & callbacks, ConsoleFlags console_flags) noexcept
{
    const bool mirror_original = has_flags(console_flags, ConsoleFlags::eMirrorOriginalStreams);
    bool processed = false;
    for (auto && [channel, spec] : std::views::zip(m_native.m_outputs, k_output_channel_specs)) {
        if (m_native.readOutputPipe(channel, spec.m_stream_kind, callbacks, mirror_original)) { processed = true; }
    }
    if (m_native.canForwardOriginalStdin(console_flags) and m_native.readOriginalStdin(callbacks, mirror_original)) {
        processed = true;
    }
    return processed;
}

bool IoRedirectBackend::hasPendingIo(ConsoleFlags console_flags) const noexcept
{
    const bool any_output_ready = std::ranges::any_of(
        m_native.m_outputs, [](const Win32OutputChannel & channel) noexcept { return channel.m_pipe.isReady(); });
    if (any_output_ready) { return true; }
    if (not m_native.canForwardOriginalStdin(console_flags)) { return false; }
    DWORD available_events = 0;
    return GetNumberOfConsoleInputEvents(m_native.m_stdin.m_orig_handle, &available_events) and available_events > 0u;
}

std::expected<bool, std::error_code> IoRedirectBackend::waitUntil(clock_t::time_point deadline, ConsoleFlags console_flags) const noexcept
{
    std::array<HANDLE, k_max_wait_handles> handles {};
    DWORD count = 0;
    if (m_native.m_wake_event) { handles[count++] = m_native.m_wake_event; }
    for (const Win32OutputChannel & channel : m_native.m_outputs) {
        if (channel.m_pipe.isWaitable()) { handles[count++] = channel.m_pipe.getEvent(); }
    }
    if (m_native.canForwardOriginalStdin(console_flags)) { handles[count++] = m_native.m_stdin.m_orig_handle; }
    if (count == 0u) { return false; }

    const DWORD timeout_ms = compute_wait_timeout_ms<DWORD>(deadline, INFINITE, static_cast<std::int64_t>(INFINITE - 1u));
    const DWORD wait_result = WaitForMultipleObjects(count, handles.data(), FALSE, timeout_ms);
    if (wait_result == WAIT_FAILED) { return std::unexpected(std::error_code {static_cast<int>(GetLastError()), std::system_category()}); }
    return wait_result == WAIT_OBJECT_0 and m_native.m_wake_event != nullptr;
}

bool NativeIoRedirect::readOutputPipe(
    Win32OutputChannel & channel, StreamKind stream_kind,
    const IoRedirectCallbacks & callbacks, bool mirror_original) noexcept
{
    const std::optional<std::string_view> chunk = channel.m_pipe.tryRead();
    if (not chunk.has_value()) { return false; }
    callbacks.emitOutput(stream_kind, *chunk);
    if (mirror_original) { write_all_handle(channel.m_orig_handle, *chunk); }
    channel.m_pipe.arm();
    return true;
}

void NativeIoRedirect::drainOutputPipeOnClose(
    Win32OutputChannel & channel, StreamKind stream_kind,
    const IoRedirectCallbacks & callbacks, bool mirror_original) noexcept
{
    while (true) {
        if (not channel.m_pipe.waitPending(k_close_drain_timeout_ms)) { break; }
        if (not this->readOutputPipe(channel, stream_kind, callbacks, mirror_original)) { break; }
    }
}

bool NativeIoRedirect::readOriginalStdin(const IoRedirectCallbacks & callbacks, bool mirror_original) noexcept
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
        this->handleOriginalKeyChar(record.Event.KeyEvent.uChar.UnicodeChar, orig_stdout, callbacks, mirror_original);
    }
    return processed;
}

void NativeIoRedirect::appendAndMirrorCodepoint(char32_t codepoint, HANDLE orig_stdout, bool mirror_original) noexcept
{
    const Utf8Encoded encoded = encode_utf8(codepoint);
    if (encoded.isEmpty() or not m_stdin.m_original_input.m_pending_line.append(encoded.view())) { return; }
    if (mirror_original) { write_all_handle(orig_stdout, encoded.view()); }
}

void NativeIoRedirect::handleOriginalEnter(HANDLE orig_stdout, const IoRedirectCallbacks & callbacks, bool mirror_original) noexcept
{
    if (mirror_original) { write_all_handle(orig_stdout, "\r\n"); }
    callbacks.emitOriginalStdin(m_stdin.m_original_input.m_pending_line.view());
    m_stdin.m_original_input.m_pending_line.clear();
    m_stdin.m_original_input.m_high_surrogate = 0;
}

void NativeIoRedirect::handleOriginalBackspace(HANDLE orig_stdout, bool mirror_original) noexcept
{
    m_stdin.m_original_input.m_high_surrogate = 0;
    if (m_stdin.m_original_input.m_pending_line.isEmpty()) { return; }
    const std::string_view current = m_stdin.m_original_input.m_pending_line.view();
    m_stdin.m_original_input.m_pending_line.truncate(prev_utf8_index(current, current.size()));
    if (mirror_original) { write_all_handle(orig_stdout, "\b \b"); }
}

void NativeIoRedirect::handleOriginalLowSurrogate(wchar_t low_unit, HANDLE orig_stdout, bool mirror_original) noexcept
{
    if (m_stdin.m_original_input.m_high_surrogate == 0) { return; }
    const char32_t high = static_cast<char32_t>(m_stdin.m_original_input.m_high_surrogate) & k_utf16_surrogate_payload_mask;
    const char32_t low = static_cast<char32_t>(low_unit) & k_utf16_surrogate_payload_mask;
    const char32_t codepoint = k_utf16_supplementary_base + ((high << k_utf16_surrogate_payload_bits) | low);
    m_stdin.m_original_input.m_high_surrogate = 0;
    this->appendAndMirrorCodepoint(codepoint, orig_stdout, mirror_original);
}

void NativeIoRedirect::handleOriginalKeyChar(
    wchar_t ch, HANDLE orig_stdout, const IoRedirectCallbacks & callbacks, bool mirror_original) noexcept
{
    if (ch == L'\r') { this->handleOriginalEnter(orig_stdout, callbacks, mirror_original); return; }
    if (ch == L'\b') { this->handleOriginalBackspace(orig_stdout, mirror_original); return; }
    if ((ch & k_utf16_surrogate_mask) == k_utf16_high_surrogate) { m_stdin.m_original_input.m_high_surrogate = ch; return; }
    if ((ch & k_utf16_surrogate_mask) == k_utf16_low_surrogate) {
        this->handleOriginalLowSurrogate(ch, orig_stdout, mirror_original);
        return;
    }
    if (ch >= k_ascii_printable_min and ch != k_ascii_del) {
        m_stdin.m_original_input.m_high_surrogate = 0;
        this->appendAndMirrorCodepoint(static_cast<char32_t>(ch), orig_stdout, mirror_original);
    }
}

namespace {

void close_handle(HANDLE & handle) noexcept
{
    if (not handle or handle == INVALID_HANDLE_VALUE) { return; }
    CloseHandle(handle);
    handle = nullptr;
}

void close_crt_fd(int & fd) noexcept
{
    if (fd < 0) { return; }
    _close(fd);
    fd = -1;
}

void write_all_handle(HANDLE handle, std::string_view bytes) noexcept
{
    if (not handle or handle == INVALID_HANDLE_VALUE or bytes.empty()) { return; }
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - offset, k_handle_write_chunk_bytes));
        DWORD written = 0;
        if (not WriteFile(handle, bytes.data() + offset, chunk, &written, nullptr) or written == 0u) { break; }
        offset += written;
    }
}

HANDLE restore_standard_fd(int & orig_fd, int target_fd, DWORD std_handle_id, HANDLE fallback_handle) noexcept
{
    if (orig_fd >= 0) {
        (void)_dup2(orig_fd, target_fd);
        close_crt_fd(orig_fd);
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
