#include "internal/IoRedirector.h"

#include "internal/utf8.h"
#include "platform/io_redirect_common.h"
#include "platform/win32/win32_overlapped_pipe.h"

#include <console/core/error.h>

#include <windows.h>
#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <string>

namespace lcf::console::details {

namespace {

constexpr std::array<DWORD, 2> k_output_std_handles {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};

struct Win32OutputChannel
{
    int m_orig_fd = -1;
    HANDLE m_orig_handle = nullptr;
    OverlappedPipeReader m_pipe {};
};

struct ParentConsoleInput
{
    std::string m_pending_line {};
    wchar_t m_high_surrogate = 0;
};

void write_all_handle(HANDLE handle, std::string_view bytes) noexcept
{
    if (not handle or handle == INVALID_HANDLE_VALUE or bytes.empty()) { return; }
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - offset, 32768u));
        DWORD written = 0;
        if (not WriteFile(handle, bytes.data() + offset, chunk, &written, nullptr) or written == 0u) { break; }
        offset += written;
    }
}

void enable_console_utf8_vt(HANDLE console_handle, UINT & out_orig_cp, bool & out_restored_cp) noexcept
{
    if (not console_handle or console_handle == INVALID_HANDLE_VALUE) { return; }
    DWORD mode = 0;
    if (not GetConsoleMode(console_handle, &mode)) { return; }
    out_orig_cp = GetConsoleOutputCP();
    out_restored_cp = true;
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleMode(console_handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
}

HANDLE restore_standard_fd(int & orig_fd, int target_fd, DWORD std_handle_id, HANDLE fallback_handle) noexcept
{
    if (orig_fd >= 0) {
        (void)_dup2(orig_fd, target_fd);
        _close(orig_fd);
        orig_fd = -1;
        HANDLE restored = reinterpret_cast<HANDLE>(_get_osfhandle(target_fd));
        SetStdHandle(std_handle_id, restored);
        return restored;
    }
    (void)_close(target_fd);
    SetStdHandle(std_handle_id, fallback_handle);
    return fallback_handle;
}

bool attach_output_channel(std::size_t idx, Win32OutputChannel & channel, UINT & orig_cp, bool & restored_cp) noexcept
{
    const int target_fd = static_cast<int>(idx + 1u);
    const DWORD std_handle_id = k_output_std_handles[idx];
    const int saved_fd = _dup(target_fd);
    HANDLE fallback_handle = GetStdHandle(std_handle_id);
    // Keep a live OS handle across _dup2 (which closes target_fd's prior OS handle).
    HANDLE live_orig_handle = (saved_fd >= 0) ? reinterpret_cast<HANDLE>(_get_osfhandle(saved_fd)) : fallback_handle;

    HANDLE read_h = nullptr;
    HANDLE write_h = nullptr;
    if (not create_overlapped_pipe_pair(read_h, write_h)) {
        if (saved_fd >= 0) { _close(saved_fd); }
        return false;
    }
    const int write_fd = _open_osfhandle(reinterpret_cast<intptr_t>(write_h), _O_WRONLY | _O_BINARY);
    if (write_fd < 0 or _dup2(write_fd, target_fd) != 0) {
        if (write_fd >= 0) { _close(write_fd); }
        else { CloseHandle(write_h); }
        CloseHandle(read_h);
        if (saved_fd >= 0) { _close(saved_fd); }
        return false;
    }
    _close(write_fd);
    SetStdHandle(std_handle_id, reinterpret_cast<HANDLE>(_get_osfhandle(target_fd)));
    std::setvbuf(standard_output_c_stream(idx), nullptr, _IONBF, 0);

    channel.m_orig_fd = saved_fd;
    channel.m_orig_handle = live_orig_handle;
    if (idx == 0u) { enable_console_utf8_vt(live_orig_handle, orig_cp, restored_cp); }
    if (not channel.m_pipe.init(read_h)) {
        CloseHandle(read_h);
        (void)restore_standard_fd(channel.m_orig_fd, target_fd, std_handle_id, channel.m_orig_handle);
        channel.m_orig_handle = nullptr;
        if (idx == 0u and restored_cp) {
            SetConsoleOutputCP(orig_cp);
            restored_cp = false;
        }
        return false;
    }
    return true;
}

bool attach_stdin_channel(
    int & orig_fd, HANDLE & orig_handle, HANDLE & write_handle,
    bool forward_requested, bool & forward_enabled) noexcept
{
    const int saved_fd = _dup(0);
    HANDLE fallback_handle = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE live_orig_handle = (saved_fd >= 0) ? reinterpret_cast<HANDLE>(_get_osfhandle(saved_fd)) : fallback_handle;
    HANDLE read_h = nullptr;
    HANDLE write_h = nullptr;
    if (not CreatePipe(&read_h, &write_h, nullptr, 16384u)) {
        if (saved_fd >= 0) { _close(saved_fd); }
        return false;
    }
    const int read_fd = _open_osfhandle(reinterpret_cast<intptr_t>(read_h), _O_RDONLY | _O_BINARY);
    if (read_fd < 0 or _dup2(read_fd, 0) != 0) {
        if (read_fd >= 0) { _close(read_fd); }
        else { CloseHandle(read_h); }
        CloseHandle(write_h);
        if (saved_fd >= 0) { _close(saved_fd); }
        return false;
    }
    _close(read_fd);
    SetStdHandle(STD_INPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(0)));
    std::clearerr(stdin);
    std::cin.clear();

    orig_fd = saved_fd;
    orig_handle = live_orig_handle;
    write_handle = write_h;
    if (forward_requested and live_orig_handle and live_orig_handle != INVALID_HANDLE_VALUE) {
        DWORD mode = 0;
        forward_enabled = (GetConsoleMode(live_orig_handle, &mode) != FALSE);
    }
    return true;
}

bool drain_pipe_once(
    OverlappedPipeReader & pipe, HANDLE mirror_handle, StreamKind stream,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept
{
    std::string_view chunk {};
    if (not pipe.tryRead(chunk)) { return false; }
    if (callbacks.m_on_output) { callbacks.m_on_output(callbacks.m_context_p, stream, chunk); }
    if (mirror.load(std::memory_order_acquire)) { write_all_handle(mirror_handle, chunk); }
    pipe.arm();
    return true;
}

void drain_all_on_close(
    OverlappedPipeReader & pipe, HANDLE mirror_handle, StreamKind stream,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept
{
    for (;;) {
        if (pipe.isPending() and pipe.getEvent()) {
            if (WaitForSingleObject(pipe.getEvent(), 200u) != WAIT_OBJECT_0) { break; }
        }
        if (not drain_pipe_once(pipe, mirror_handle, stream, callbacks, mirror)) { break; }
    }
}

void append_and_mirror_codepoint(
    char32_t cp, ParentConsoleInput & input, HANDLE orig_stdout, const std::atomic<bool> & mirror) noexcept
{
    const std::size_t prev_sz = input.m_pending_line.size();
    encode_codepoint_utf8(cp, input.m_pending_line);
    if (mirror.load(std::memory_order_acquire)) {
        write_all_handle(orig_stdout, std::string_view {input.m_pending_line}.substr(prev_sz));
    }
}

void handle_parent_key_char(
    wchar_t ch, ParentConsoleInput & input, HANDLE orig_stdout,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept
{
    if (ch == L'\r') {
        if (mirror.load(std::memory_order_acquire)) { write_all_handle(orig_stdout, "\r\n"); }
        if (callbacks.m_on_parent_stdin) { callbacks.m_on_parent_stdin(callbacks.m_context_p, input.m_pending_line); }
        input.m_pending_line.clear();
        input.m_high_surrogate = 0;
        return;
    }
    if (ch == L'\b') {
        if (not input.m_pending_line.empty()) {
            pop_utf8_codepoint(input.m_pending_line);
            if (mirror.load(std::memory_order_acquire)) { write_all_handle(orig_stdout, "\b \b"); }
        }
        input.m_high_surrogate = 0;
        return;
    }
    if ((ch & 0xFC00u) == 0xD800u) { // UTF-16 high surrogate
        input.m_high_surrogate = ch;
        return;
    }
    if ((ch & 0xFC00u) == 0xDC00u) { // UTF-16 low surrogate
        if (input.m_high_surrogate == 0) { return; }
        const char32_t cp = 0x10000u
            + (((static_cast<char32_t>(input.m_high_surrogate) & 0x3FFu) << 10u) | (static_cast<char32_t>(ch) & 0x3FFu));
        input.m_high_surrogate = 0;
        append_and_mirror_codepoint(cp, input, orig_stdout, mirror);
        return;
    }
    if (ch >= 0x20u and ch != 0x7Fu) {
        input.m_high_surrogate = 0;
        append_and_mirror_codepoint(static_cast<char32_t>(ch), input, orig_stdout, mirror);
    }
}

bool poll_parent_console_once(
    HANDLE orig_stdin, HANDLE orig_stdout, ParentConsoleInput & input,
    const IoRedirectCallbacks & callbacks, const std::atomic<bool> & mirror) noexcept
{
    DWORD avail = 0;
    if (not GetNumberOfConsoleInputEvents(orig_stdin, &avail) or avail == 0u) { return false; }
    std::array<INPUT_RECORD, 32> records {};
    DWORD count = 0;
    const DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(records.size()));
    if (not ReadConsoleInputW(orig_stdin, records.data(), to_read, &count) or count == 0u) { return false; }

    bool processed = false;
    for (DWORD i = 0; i < count; ++i) {
        if (records[i].EventType != KEY_EVENT) { continue; }
        const KEY_EVENT_RECORD & ke = records[i].Event.KeyEvent;
        if (not ke.bKeyDown) { continue; }
        processed = true;
        handle_parent_key_char(ke.uChar.UnicodeChar, input, orig_stdout, callbacks, mirror);
    }
    return processed;
}

class Win32IoRedirector final : public IoRedirector
{
public:
    Win32IoRedirector() noexcept
    {
        m_wake_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    ~Win32IoRedirector() noexcept override
    {
        this->detach();
        if (m_wake_event) { CloseHandle(m_wake_event); m_wake_event = nullptr; }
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
            if (not attach_output_channel(i, m_outputs[i], m_orig_stdout_cp, m_restored_cp)) {
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            m_active_flags |= bit;
        }

        if (has_flags(flags, ConsoleFlags::eRedirectStdin)) {
            const bool forward_req = has_flags(flags, ConsoleFlags::eForwardOriginalStdin);
            if (not attach_stdin_channel(m_orig_stdin_fd, m_orig_stdin_handle, m_stdin_write_handle, forward_req, m_forward_parent_stdin)) {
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
            m_outputs[i].m_orig_handle = restore_standard_fd(
                m_outputs[i].m_orig_fd, static_cast<int>(i + 1u), k_output_std_handles[i], m_outputs[i].m_orig_handle);
        }
        if (m_restored_cp) {
            SetConsoleOutputCP(m_orig_stdout_cp);
            m_restored_cp = false;
        }
        if (has_flags(m_active_flags, ConsoleFlags::eRedirectStdin)) {
            {
                std::scoped_lock lock {m_stdin_mutex};
                if (m_stdin_write_handle) {
                    CloseHandle(m_stdin_write_handle);
                    m_stdin_write_handle = nullptr;
                }
            }
            (void)restore_standard_fd(m_orig_stdin_fd, 0, STD_INPUT_HANDLE, m_orig_stdin_handle);
        }
        m_active_flags = ConsoleFlags::eNone;

        // Drain any bytes still buffered in the pipes now that write ends are closed.
        for (std::size_t i = 0; i < m_outputs.size(); ++i) {
            drain_all_on_close(m_outputs[i].m_pipe, m_outputs[i].m_orig_handle, static_cast<StreamKind>(i), m_callbacks, m_mirror);
            m_outputs[i].m_pipe.cancelAndClose();
            m_outputs[i].m_orig_handle = nullptr;
        }
        m_orig_stdin_handle = nullptr;
        m_parent_input = {};
        this->wake();
    }

    bool isAttached() const noexcept override { return m_attached.load(std::memory_order_acquire); }
    void setMirrorToOriginal(bool enabled) noexcept override { m_mirror.store(enabled, std::memory_order_release); }
    bool isMirroringOriginal() const noexcept override { return m_mirror.load(std::memory_order_acquire); }

    std::error_code writeStdin(std::string_view utf8_bytes) noexcept override
    {
        if (utf8_bytes.empty()) { return {}; }
        std::scoped_lock lock {m_stdin_mutex};
        if (not m_stdin_write_handle) { return make_error_code(errc::not_attached); }
        std::size_t offset = 0;
        while (offset < utf8_bytes.size()) {
            const auto chunk = static_cast<DWORD>(std::min<std::size_t>(utf8_bytes.size() - offset, 16384u));
            DWORD written = 0;
            if (not WriteFile(m_stdin_write_handle, utf8_bytes.data() + offset, chunk, &written, nullptr) or written == 0u) {
                return make_error_code(errc::io_write_failed);
            }
            offset += written;
        }
        return {};
    }

    bool pollOne() noexcept override
    {
        for (std::size_t i = 0; i < m_outputs.size(); ++i) {
            if (drain_pipe_once(m_outputs[i].m_pipe, m_outputs[i].m_orig_handle, static_cast<StreamKind>(i), m_callbacks, m_mirror)) {
                return true;
            }
        }
        if (m_forward_parent_stdin) {
            return poll_parent_console_once(m_orig_stdin_handle, m_outputs[0].m_orig_handle, m_parent_input, m_callbacks, m_mirror);
        }
        return false;
    }

    bool hasPending() const noexcept override
    {
        if (m_wake_flag.load(std::memory_order_acquire)) { return true; }
        for (const auto & ch : m_outputs) {
            if (ch.m_pipe.isReady()) { return true; }
        }
        if (m_forward_parent_stdin and m_orig_stdin_handle) {
            DWORD avail = 0;
            if (GetNumberOfConsoleInputEvents(m_orig_stdin_handle, &avail) and avail > 0u) { return true; }
        }
        return false;
    }

    std::error_code waitUntil(clock_t::time_point deadline) noexcept override
    {
        if (this->consumeWakeFlag() or this->hasPending()) { return {}; }

        std::array<HANDLE, 4> handles {};
        DWORD count = 0;
        if (m_wake_event) { handles[count++] = m_wake_event; }
        for (const auto & ch : m_outputs) {
            if (ch.m_pipe.isWaitable()) { handles[count++] = ch.m_pipe.getEvent(); }
        }
        if (m_forward_parent_stdin and m_orig_stdin_handle) { handles[count++] = m_orig_stdin_handle; }
        if (count == 0u) { return {}; }

        const DWORD timeout_ms = compute_wait_timeout_ms<DWORD>(deadline, INFINITE, static_cast<std::int64_t>(INFINITE - 1u));
        const DWORD res = WaitForMultipleObjects(count, handles.data(), FALSE, timeout_ms);
        if (res == WAIT_OBJECT_0 and m_wake_event) {
            (void)this->consumeWakeFlag();
        }
        return {};
    }

    void wake() noexcept override
    {
        m_wake_flag.store(true, std::memory_order_release);
        if (m_wake_event) { SetEvent(m_wake_event); }
    }

    bool consumeWakeFlag() noexcept override
    {
        if (m_wake_event) { ResetEvent(m_wake_event); }
        return m_wake_flag.exchange(false, std::memory_order_acq_rel);
    }
private:
    IoRedirectCallbacks m_callbacks {};
    std::atomic<bool> m_attached {false};
    std::atomic<bool> m_mirror {true};
    std::atomic<bool> m_wake_flag {false};
    ConsoleFlags m_active_flags = ConsoleFlags::eNone;
    bool m_forward_parent_stdin = false;
    std::array<Win32OutputChannel, 2> m_outputs {};
    UINT m_orig_stdout_cp = 0;
    bool m_restored_cp = false;
    int m_orig_stdin_fd = -1;
    HANDLE m_orig_stdin_handle = nullptr;
    HANDLE m_stdin_write_handle = nullptr;
    HANDLE m_wake_event = nullptr;
    std::mutex m_stdin_mutex {};
    ParentConsoleInput m_parent_input {};
};

} // namespace

std::unique_ptr<IoRedirector> IoRedirector::create()
{
    return std::make_unique<Win32IoRedirector>();
}

} // namespace lcf::console::details
