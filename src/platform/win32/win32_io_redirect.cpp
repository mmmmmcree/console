#include "internal/IoRedirector.h"

#include "internal/utf8.h"
#include "platform/io_redirect_common.h"
#include "platform/win32/win32_overlapped_pipe.h"

#include <console/error.h>

#include <windows.h>
#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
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

struct SavedConsoleCodePage
{
    void enableUtf8Vt(HANDLE console_handle) noexcept
    {
        if (not console_handle or console_handle == INVALID_HANDLE_VALUE) { return; }
        DWORD mode = 0;
        if (not GetConsoleMode(console_handle, &mode)) { return; }
        m_codepage = GetConsoleOutputCP();
        m_saved = true;
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleMode(console_handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }

    void restore() noexcept
    {
        if (not m_saved) { return; }
        SetConsoleOutputCP(m_codepage);
        m_saved = false;
    }

    UINT m_codepage = 0;
    bool m_saved = false;
};

struct Win32OutputChannel
{
    void close() noexcept
    {
        m_pipe.cancelAndClose();
        m_orig_handle = nullptr;
    }

    int m_orig_fd = -1;
    HANDLE m_orig_handle = nullptr;
    OverlappedPipeReader m_pipe {};
};

struct ParentConsoleInput
{
    PendingLineBuffer m_pending_line {};
    wchar_t m_high_surrogate = 0;
};

struct Win32StdinChannel
{
    int m_orig_fd = -1;
    HANDLE m_orig_handle = nullptr;
    HANDLE m_write_handle = nullptr;
    ParentConsoleInput m_parent_input {};
};

void close_handle(HANDLE & handle) noexcept;
void close_crt_fd(int & fd) noexcept;
HANDLE restore_standard_fd(int & orig_fd, int target_fd, DWORD std_handle_id, HANDLE fallback_handle) noexcept;
bool attach_output_channel(std::size_t channel_index, Win32OutputChannel & channel, SavedConsoleCodePage & saved_cp) noexcept;
bool attach_stdin_channel(Win32StdinChannel & stdin_channel, bool & parent_stdin_available) noexcept;
bool drain_pipe_once(
    Win32OutputChannel & channel, StreamKind stream,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept;
void drain_all_on_close(
    Win32OutputChannel & channel, StreamKind stream,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept;
bool poll_parent_console_once(
    Win32StdinChannel & stdin_channel, HANDLE orig_stdout,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept;

} // namespace

struct IoRedirector::PlatformState
{
    PlatformState() noexcept : m_wake_event(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~PlatformState() noexcept { close_handle(m_wake_event); }

    std::array<Win32OutputChannel, k_output_channel_count> m_outputs {};
    SavedConsoleCodePage m_saved_stdout_cp {};
    Win32StdinChannel m_stdin {};
    HANDLE m_wake_event = nullptr;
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
        if (not attach_output_channel(spec.m_index, channel, state.m_saved_stdout_cp)) {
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
        channel.m_orig_handle = restore_standard_fd(
            channel.m_orig_fd, k_output_fds[spec.m_index], k_output_std_handles[spec.m_index], channel.m_orig_handle);
    }
    state.m_saved_stdout_cp.restore();

    if (has_flags(m_active_streams, StandardStreamFlags::eStdin)) {
        {
            std::scoped_lock lock {m_stdin_mutex};
            close_handle(state.m_stdin.m_write_handle);
        }
        (void)restore_standard_fd(state.m_stdin.m_orig_fd, k_stdin_fd, STD_INPUT_HANDLE, state.m_stdin.m_orig_handle);
    }
    m_active_streams = StandardStreamFlags::eNone;

    // Drain any bytes still buffered in the pipes now that write ends are closed.
    for (auto && [channel, spec] : std::views::zip(state.m_outputs, k_output_channel_specs)) {
        drain_all_on_close(channel, spec.m_stream, m_callbacks, m_mirror);
        channel.close();
    }
    state.m_stdin.m_orig_handle = nullptr;
    state.m_stdin.m_parent_input.m_pending_line.clear();
    state.m_stdin.m_parent_input.m_high_surrogate = 0;
    this->wake();
}

std::error_code IoRedirector::writeStdin(std::string_view utf8_bytes) noexcept
{
    if (utf8_bytes.empty()) { return {}; }
    PlatformState & state = *m_platform_up;
    std::scoped_lock lock {m_stdin_mutex};
    if (not state.m_stdin.m_write_handle) { return make_error_code(errc::not_attached); }

    std::size_t offset = 0;
    while (offset < utf8_bytes.size()) {
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(utf8_bytes.size() - offset, k_stdin_write_chunk_bytes));
        DWORD written = 0;
        if (not WriteFile(state.m_stdin.m_write_handle, utf8_bytes.data() + offset, chunk, &written, nullptr) or written == 0u) {
            return make_error_code(errc::io_write_failed);
        }
        offset += written;
    }
    return {};
}

bool IoRedirector::pollOne() noexcept
{
    PlatformState & state = *m_platform_up;
    for (auto && [channel, spec] : std::views::zip(state.m_outputs, k_output_channel_specs)) {
        if (drain_pipe_once(channel, spec.m_stream, m_callbacks, m_mirror)) { return true; }
    }
    if (not this->isForwardingParentStdin()) { return false; }
    return poll_parent_console_once(state.m_stdin, state.m_outputs[k_stdout_channel_index].m_orig_handle, m_callbacks, m_mirror);
}

bool IoRedirector::hasPending() const noexcept
{
    if (m_wake_flag.load(std::memory_order_acquire)) { return true; }
    const PlatformState & state = *m_platform_up;
    const bool any_output_ready = std::ranges::any_of(
        state.m_outputs, [](const Win32OutputChannel & channel) noexcept { return channel.m_pipe.isReady(); });
    if (any_output_ready) { return true; }
    if (not this->isForwardingParentStdin() or not state.m_stdin.m_orig_handle) { return false; }
    DWORD available_events = 0;
    return GetNumberOfConsoleInputEvents(state.m_stdin.m_orig_handle, &available_events) and available_events > 0u;
}

std::error_code IoRedirector::waitUntil(clock_t::time_point deadline) noexcept
{
    if (this->consumeWakeFlag() or this->hasPending()) { return {}; }
    const PlatformState & state = *m_platform_up;

    std::array<HANDLE, k_max_wait_handles> handles {};
    DWORD count = 0;
    if (state.m_wake_event) { handles[count++] = state.m_wake_event; }
    for (const Win32OutputChannel & channel : state.m_outputs) {
        if (channel.m_pipe.isWaitable()) { handles[count++] = channel.m_pipe.getEvent(); }
    }
    if (this->isForwardingParentStdin() and state.m_stdin.m_orig_handle) { handles[count++] = state.m_stdin.m_orig_handle; }
    if (count == 0u) { return {}; }

    const DWORD timeout_ms = compute_wait_timeout_ms<DWORD>(deadline, INFINITE, static_cast<std::int64_t>(INFINITE - 1u));
    const DWORD wait_result = WaitForMultipleObjects(count, handles.data(), FALSE, timeout_ms);
    if (wait_result == WAIT_FAILED) { return {static_cast<int>(GetLastError()), std::system_category()}; }
    if (wait_result == WAIT_OBJECT_0 and state.m_wake_event) { (void)this->consumeWakeFlag(); }
    return {};
}

void IoRedirector::wake() noexcept
{
    m_wake_flag.store(true, std::memory_order_release);
    if (m_platform_up->m_wake_event) { SetEvent(m_platform_up->m_wake_event); }
}

bool IoRedirector::consumeWakeFlag() noexcept
{
    if (m_platform_up->m_wake_event) { ResetEvent(m_platform_up->m_wake_event); }
    return m_wake_flag.exchange(false, std::memory_order_acq_rel);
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

bool attach_output_channel(std::size_t channel_index, Win32OutputChannel & channel, SavedConsoleCodePage & saved_cp) noexcept
{
    const int target_fd = k_output_fds[channel_index];
    const DWORD std_handle_id = k_output_std_handles[channel_index];
    int saved_fd = _dup(target_fd);
    HANDLE fallback_handle = GetStdHandle(std_handle_id);
    // Keep a live OS handle across _dup2 (which closes target_fd's prior OS handle).
    HANDLE live_orig_handle = (saved_fd >= 0) ? reinterpret_cast<HANDLE>(_get_osfhandle(saved_fd)) : fallback_handle;

    std::optional<PipeHandlePair> pipe_pair = create_overlapped_pipe_pair();
    if (not pipe_pair.has_value()) { close_crt_fd(saved_fd); return false; }

    int write_fd = _open_osfhandle(reinterpret_cast<intptr_t>(pipe_pair->m_write), _O_WRONLY | _O_BINARY);
    if (write_fd < 0 or _dup2(write_fd, target_fd) != 0) {
        if (write_fd >= 0) { close_crt_fd(write_fd); }
        else { close_handle(pipe_pair->m_write); }
        close_handle(pipe_pair->m_read);
        close_crt_fd(saved_fd);
        return false;
    }
    close_crt_fd(write_fd);
    SetStdHandle(std_handle_id, reinterpret_cast<HANDLE>(_get_osfhandle(target_fd)));
    std::setvbuf(standard_output_c_stream(channel_index), nullptr, _IONBF, 0);

    channel.m_orig_fd = saved_fd;
    channel.m_orig_handle = live_orig_handle;
    if (channel_index == k_stdout_channel_index) { saved_cp.enableUtf8Vt(live_orig_handle); }
    if (not channel.m_pipe.init(pipe_pair->m_read)) {
        close_handle(pipe_pair->m_read);
        (void)restore_standard_fd(channel.m_orig_fd, target_fd, std_handle_id, channel.m_orig_handle);
        channel.m_orig_handle = nullptr;
        if (channel_index == k_stdout_channel_index) { saved_cp.restore(); }
        return false;
    }
    return true;
}

bool attach_stdin_channel(Win32StdinChannel & stdin_channel, bool & parent_stdin_available) noexcept
{
    int saved_fd = _dup(k_stdin_fd);
    HANDLE fallback_handle = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE live_orig_handle = (saved_fd >= 0) ? reinterpret_cast<HANDLE>(_get_osfhandle(saved_fd)) : fallback_handle;

    HANDLE read_handle = nullptr;
    HANDLE write_handle = nullptr;
    if (not CreatePipe(&read_handle, &write_handle, nullptr, k_stdin_pipe_buffer_bytes)) {
        close_crt_fd(saved_fd);
        return false;
    }

    int read_fd = _open_osfhandle(reinterpret_cast<intptr_t>(read_handle), _O_RDONLY | _O_BINARY);
    if (read_fd < 0 or _dup2(read_fd, k_stdin_fd) != 0) {
        if (read_fd >= 0) { close_crt_fd(read_fd); }
        else { close_handle(read_handle); }
        close_handle(write_handle);
        close_crt_fd(saved_fd);
        return false;
    }
    close_crt_fd(read_fd);
    SetStdHandle(STD_INPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(k_stdin_fd)));
    std::clearerr(stdin);
    std::cin.clear();

    stdin_channel.m_orig_fd = saved_fd;
    stdin_channel.m_orig_handle = live_orig_handle;
    stdin_channel.m_write_handle = write_handle;
    parent_stdin_available = false;
    if (live_orig_handle and live_orig_handle != INVALID_HANDLE_VALUE) {
        DWORD mode = 0;
        parent_stdin_available = (GetConsoleMode(live_orig_handle, &mode) != FALSE);
    }
    return true;
}

bool drain_pipe_once(
    Win32OutputChannel & channel, StreamKind stream,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept
{
    const std::optional<std::string_view> chunk = channel.m_pipe.tryRead();
    if (not chunk.has_value()) { return false; }
    callbacks.emitOutput(stream, *chunk);
    if (mirror.load(std::memory_order_acquire)) { write_all_handle(channel.m_orig_handle, *chunk); }
    channel.m_pipe.arm();
    return true;
}

void drain_all_on_close(
    Win32OutputChannel & channel, StreamKind stream,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept
{
    while (true) {
        if (not channel.m_pipe.waitPending(k_close_drain_timeout_ms)) { break; }
        if (not drain_pipe_once(channel, stream, callbacks, mirror)) { break; }
    }
}

void append_and_mirror_codepoint(
    char32_t codepoint, ParentConsoleInput & input, HANDLE orig_stdout, const std::atomic<bool> & mirror) noexcept
{
    const Utf8Encoded encoded = encode_utf8(codepoint);
    if (encoded.isEmpty() or not input.m_pending_line.append(encoded.view())) { return; }
    if (mirror.load(std::memory_order_acquire)) { write_all_handle(orig_stdout, encoded.view()); }
}

void handle_parent_enter(
    ParentConsoleInput & input, HANDLE orig_stdout,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept
{
    if (mirror.load(std::memory_order_acquire)) { write_all_handle(orig_stdout, "\r\n"); }
    callbacks.emitParentStdin(input.m_pending_line.view());
    input.m_pending_line.clear();
    input.m_high_surrogate = 0;
}

void handle_parent_backspace(ParentConsoleInput & input, HANDLE orig_stdout, const std::atomic<bool> & mirror) noexcept
{
    input.m_high_surrogate = 0;
    if (input.m_pending_line.isEmpty()) { return; }
    const std::string_view current = input.m_pending_line.view();
    input.m_pending_line.truncate(prev_utf8_index(current, current.size()));
    if (mirror.load(std::memory_order_acquire)) { write_all_handle(orig_stdout, "\b \b"); }
}

void handle_parent_low_surrogate(
    wchar_t low_unit, ParentConsoleInput & input, HANDLE orig_stdout, const std::atomic<bool> & mirror) noexcept
{
    if (input.m_high_surrogate == 0) { return; }
    const char32_t high = static_cast<char32_t>(input.m_high_surrogate) & k_utf16_surrogate_payload_mask;
    const char32_t low = static_cast<char32_t>(low_unit) & k_utf16_surrogate_payload_mask;
    const char32_t codepoint = k_utf16_supplementary_base + ((high << k_utf16_surrogate_payload_bits) | low);
    input.m_high_surrogate = 0;
    append_and_mirror_codepoint(codepoint, input, orig_stdout, mirror);
}

void handle_parent_key_char(
    wchar_t ch, ParentConsoleInput & input, HANDLE orig_stdout,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept
{
    if (ch == L'\r') { handle_parent_enter(input, orig_stdout, callbacks, mirror); return; }
    if (ch == L'\b') { handle_parent_backspace(input, orig_stdout, mirror); return; }
    if ((ch & k_utf16_surrogate_mask) == k_utf16_high_surrogate) { input.m_high_surrogate = ch; return; }
    if ((ch & k_utf16_surrogate_mask) == k_utf16_low_surrogate) {
        handle_parent_low_surrogate(ch, input, orig_stdout, mirror);
        return;
    }
    if (ch >= k_ascii_printable_min and ch != k_ascii_del) {
        input.m_high_surrogate = 0;
        append_and_mirror_codepoint(static_cast<char32_t>(ch), input, orig_stdout, mirror);
    }
}

bool poll_parent_console_once(
    Win32StdinChannel & stdin_channel, HANDLE orig_stdout,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept
{
    DWORD available_events = 0;
    if (not GetNumberOfConsoleInputEvents(stdin_channel.m_orig_handle, &available_events) or available_events == 0u) { return false; }

    std::array<INPUT_RECORD, k_console_event_batch_size> records {};
    DWORD count = 0;
    const DWORD to_read = std::min<DWORD>(available_events, static_cast<DWORD>(records.size()));
    if (not ReadConsoleInputW(stdin_channel.m_orig_handle, records.data(), to_read, &count) or count == 0u) { return false; }

    bool processed = false;
    for (const INPUT_RECORD & record : std::span {records}.first(count)) {
        if (record.EventType != KEY_EVENT or not record.Event.KeyEvent.bKeyDown) { continue; }
        processed = true;
        handle_parent_key_char(record.Event.KeyEvent.uChar.UnicodeChar, stdin_channel.m_parent_input, orig_stdout, callbacks, mirror);
    }
    return processed;
}

} // namespace

} // namespace lcf::console::details
