#include "internal/IoRedirector.h"

#include <console/core/error.h>

#include <windows.h>
#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <mutex>
#include <string>

namespace lcf::console::details {

namespace {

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

void encode_codepoint_utf8(char32_t cp, std::string & out)
{
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

DWORD compute_wait_timeout_ms(IoRedirector::clock_t::time_point deadline) noexcept
{
    if (deadline == IoRedirector::clock_t::time_point::max()) { return INFINITE; }
    const auto now = IoRedirector::clock_t::now();
    if (deadline <= now) { return 0u; }
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(deadline - now).count();
    const auto ms = (us + 999) / 1000;
    return static_cast<DWORD>(std::min<std::int64_t>(ms, static_cast<std::int64_t>(INFINITE - 1u)));
}

bool create_overlapped_pipe_pair(HANDLE & out_read, HANDLE & out_write) noexcept
{
    static std::atomic<std::uint64_t> s_seq {1u};
    const std::uint64_t seq = s_seq.fetch_add(1u, std::memory_order_relaxed);
    std::array<wchar_t, 96> name {};
    std::swprintf(name.data(), name.size(), L"\\\\.\\pipe\\lcf_console_%lu_%llu",
        static_cast<unsigned long>(GetCurrentProcessId()), static_cast<unsigned long long>(seq));

    HANDLE server_h = CreateNamedPipeW(
        name.data(),
        PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1u, 65536u, 65536u, 0u, nullptr);
    if (server_h == INVALID_HANDLE_VALUE) { return false; }

    HANDLE connect_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (not connect_ev) {
        CloseHandle(server_h);
        return false;
    }
    OVERLAPPED connect_ov {};
    connect_ov.hEvent = connect_ev;
    const BOOL connected_now = ConnectNamedPipe(server_h, &connect_ov);
    const DWORD connect_err = connected_now ? ERROR_SUCCESS : GetLastError();
    if (not connected_now and connect_err != ERROR_IO_PENDING and connect_err != ERROR_PIPE_CONNECTED) {
        CloseHandle(connect_ev);
        CloseHandle(server_h);
        return false;
    }

    HANDLE client_h = CreateFileW(
        name.data(), GENERIC_WRITE, 0u, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (client_h == INVALID_HANDLE_VALUE) {
        CancelIoEx(server_h, &connect_ov);
        DWORD ignored = 0;
        (void)GetOverlappedResult(server_h, &connect_ov, &ignored, TRUE);
        CloseHandle(connect_ev);
        CloseHandle(server_h);
        return false;
    }

    if (not connected_now and connect_err == ERROR_IO_PENDING) {
        DWORD ignored = 0;
        (void)GetOverlappedResult(server_h, &connect_ov, &ignored, TRUE);
    }
    CloseHandle(connect_ev);
    out_read = server_h;
    out_write = client_h;
    return true;
}

struct OverlappedPipeReader
{
    HANDLE m_read_handle = nullptr;
    HANDLE m_event = nullptr;
    OVERLAPPED m_overlapped {};
    std::array<char, 4096> m_buf {};
    DWORD m_immediate_bytes = 0;
    bool m_has_immediate = false;
    bool m_read_pending = false;
    bool m_eof = false;

    bool init(HANDLE read_handle) noexcept
    {
        m_read_handle = read_handle;
        m_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (not m_event) { return false; }
        m_immediate_bytes = 0;
        m_has_immediate = false;
        m_read_pending = false;
        m_eof = false;
        this->arm();
        return true;
    }

    void arm() noexcept
    {
        if (not m_read_handle or m_read_pending or m_has_immediate or m_eof) { return; }
        ResetEvent(m_event);
        std::memset(&m_overlapped, 0, sizeof(m_overlapped));
        m_overlapped.hEvent = m_event;
        DWORD bytes = 0;
        const BOOL ok = ReadFile(m_read_handle, m_buf.data(), static_cast<DWORD>(m_buf.size()), &bytes, &m_overlapped);
        if (ok) {
            if (bytes > 0u) {
                m_immediate_bytes = bytes;
                m_has_immediate = true;
                SetEvent(m_event);
            } else {
                m_eof = true;
            }
        } else {
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                m_read_pending = true;
            } else {
                m_eof = true;
            }
        }
    }

    bool isReady() const noexcept
    {
        if (not m_read_handle or m_eof) { return false; }
        if (m_has_immediate) { return true; }
        if (not m_read_pending) { return false; }
        return WaitForSingleObject(m_event, 0u) == WAIT_OBJECT_0;
    }

    bool tryRead(std::string_view & out_chunk) noexcept
    {
        if (not m_read_handle or m_eof) { return false; }
        if (m_has_immediate) {
            out_chunk = {m_buf.data(), m_immediate_bytes};
            m_has_immediate = false;
            m_immediate_bytes = 0;
            return true;
        }
        if (not m_read_pending) {
            this->arm();
            if (m_has_immediate) {
                out_chunk = {m_buf.data(), m_immediate_bytes};
                m_has_immediate = false;
                m_immediate_bytes = 0;
                return true;
            }
            return false;
        }
        DWORD bytes = 0;
        if (GetOverlappedResult(m_read_handle, &m_overlapped, &bytes, FALSE)) {
            m_read_pending = false;
            if (bytes > 0u) {
                out_chunk = {m_buf.data(), bytes};
                return true;
            }
            m_eof = true;
            return false;
        }
        const DWORD err = GetLastError();
        if (err != ERROR_IO_INCOMPLETE) {
            m_read_pending = false;
            m_eof = true;
        }
        return false;
    }

    void cancelAndClose() noexcept
    {
        if (m_read_handle and m_read_pending) {
            CancelIoEx(m_read_handle, &m_overlapped);
            DWORD ignored = 0;
            (void)GetOverlappedResult(m_read_handle, &m_overlapped, &ignored, TRUE);
            m_read_pending = false;
        }
        if (m_event) { CloseHandle(m_event); m_event = nullptr; }
        if (m_read_handle) { CloseHandle(m_read_handle); m_read_handle = nullptr; }
        m_has_immediate = false;
        m_immediate_bytes = 0;
        m_eof = false;
    }
};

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
            m_orig_stdout_fd = _dup(1);
            m_orig_stdout_handle = GetStdHandle(STD_OUTPUT_HANDLE);
            if (m_orig_stdout_handle and m_orig_stdout_handle != INVALID_HANDLE_VALUE) {
                DWORD mode = 0;
                if (GetConsoleMode(m_orig_stdout_handle, &mode)) {
                    m_orig_stdout_cp = GetConsoleOutputCP();
                    m_restored_cp = true;
                    SetConsoleOutputCP(CP_UTF8);
                    SetConsoleMode(m_orig_stdout_handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
                }
            }
            HANDLE read_h = nullptr;
            HANDLE write_h = nullptr;
            if (not create_overlapped_pipe_pair(read_h, write_h)) {
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            const int write_fd = _open_osfhandle(reinterpret_cast<intptr_t>(write_h), _O_WRONLY | _O_BINARY);
            if (write_fd < 0 or _dup2(write_fd, 1) != 0) {
                if (write_fd >= 0) { _close(write_fd); }
                else { CloseHandle(write_h); }
                CloseHandle(read_h);
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            _close(write_fd);
            SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(1)));
            std::setvbuf(stdout, nullptr, _IONBF, 0);
            if (not m_stdout_pipe.init(read_h)) {
                CloseHandle(read_h);
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
        }

        if (m_redirect_stderr) {
            m_orig_stderr_fd = _dup(2);
            m_orig_stderr_handle = GetStdHandle(STD_ERROR_HANDLE);
            HANDLE read_h = nullptr;
            HANDLE write_h = nullptr;
            if (not create_overlapped_pipe_pair(read_h, write_h)) {
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            const int write_fd = _open_osfhandle(reinterpret_cast<intptr_t>(write_h), _O_WRONLY | _O_BINARY);
            if (write_fd < 0 or _dup2(write_fd, 2) != 0) {
                if (write_fd >= 0) { _close(write_fd); }
                else { CloseHandle(write_h); }
                CloseHandle(read_h);
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            _close(write_fd);
            SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(2)));
            std::setvbuf(stderr, nullptr, _IONBF, 0);
            if (not m_stderr_pipe.init(read_h)) {
                CloseHandle(read_h);
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
        }

        if (m_redirect_stdin) {
            m_orig_stdin_fd = _dup(0);
            m_orig_stdin_handle = GetStdHandle(STD_INPUT_HANDLE);
            HANDLE read_h = nullptr;
            HANDLE write_h = nullptr;
            if (not CreatePipe(&read_h, &write_h, nullptr, 16384u)) {
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            const int read_fd = _open_osfhandle(reinterpret_cast<intptr_t>(read_h), _O_RDONLY | _O_BINARY);
            if (read_fd < 0 or _dup2(read_fd, 0) != 0) {
                if (read_fd >= 0) { _close(read_fd); }
                else { CloseHandle(read_h); }
                CloseHandle(write_h);
                this->detach();
                return make_error_code(errc::io_redirect_failed);
            }
            _close(read_fd);
            SetStdHandle(STD_INPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(0)));
            std::clearerr(stdin);
            std::cin.clear();
            m_stdin_write_handle = write_h;

            if (forward_original_stdin and m_orig_stdin_handle and m_orig_stdin_handle != INVALID_HANDLE_VALUE) {
                DWORD mode = 0;
                m_forward_parent_stdin = (GetConsoleMode(m_orig_stdin_handle, &mode) != FALSE);
            }
        }

        m_attached.store(true, std::memory_order_release);
        return {};
    }

    void detach() noexcept override
    {
        if (not m_attached.exchange(false, std::memory_order_acq_rel)
            and not m_stdout_pipe.m_read_handle and not m_stderr_pipe.m_read_handle and not m_stdin_write_handle) {
            return;
        }

        std::cout.flush();
        std::cerr.flush();
        std::fflush(stdout);
        std::fflush(stderr);

        m_forward_parent_stdin = false;

        if (m_redirect_stdout) {
            if (m_orig_stdout_fd >= 0) {
                (void)_dup2(m_orig_stdout_fd, 1);
                _close(m_orig_stdout_fd);
                m_orig_stdout_fd = -1;
            } else {
                (void)_close(1);
            }
            SetStdHandle(STD_OUTPUT_HANDLE, m_orig_stdout_handle);
            if (m_restored_cp) {
                SetConsoleOutputCP(m_orig_stdout_cp);
                m_restored_cp = false;
            }
            m_redirect_stdout = false;
        }

        if (m_redirect_stderr) {
            if (m_orig_stderr_fd >= 0) {
                (void)_dup2(m_orig_stderr_fd, 2);
                _close(m_orig_stderr_fd);
                m_orig_stderr_fd = -1;
            } else {
                (void)_close(2);
            }
            SetStdHandle(STD_ERROR_HANDLE, m_orig_stderr_handle);
            m_redirect_stderr = false;
        }

        if (m_redirect_stdin) {
            {
                std::scoped_lock lock {m_stdin_mutex};
                if (m_stdin_write_handle) {
                    CloseHandle(m_stdin_write_handle);
                    m_stdin_write_handle = nullptr;
                }
            }
            if (m_orig_stdin_fd >= 0) {
                (void)_dup2(m_orig_stdin_fd, 0);
                _close(m_orig_stdin_fd);
                m_orig_stdin_fd = -1;
            } else {
                (void)_close(0);
            }
            SetStdHandle(STD_INPUT_HANDLE, m_orig_stdin_handle);
            m_redirect_stdin = false;
        }

        // Drain any bytes still buffered in the pipes now that write ends are closed.
        this->drainAllOnClose(m_stdout_pipe, m_orig_stdout_handle, StreamKind::eStdout);
        this->drainAllOnClose(m_stderr_pipe, m_orig_stderr_handle, StreamKind::eStderr);

        m_stdout_pipe.cancelAndClose();
        m_stderr_pipe.cancelAndClose();
        m_orig_stdout_handle = nullptr;
        m_orig_stderr_handle = nullptr;
        m_orig_stdin_handle = nullptr;
        m_pending_parent_line.clear();
        m_parent_high_surrogate = 0;
        this->wake();
    }

    bool isAttached() const noexcept override { return m_attached.load(std::memory_order_acquire); }
    void setMirrorToOriginal(bool enabled) noexcept override { m_mirror.store(enabled, std::memory_order_release); }
    bool mirrorsToOriginal() const noexcept override { return m_mirror.load(std::memory_order_acquire); }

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
        if (this->drainPipeOnce(m_stdout_pipe, m_orig_stdout_handle, StreamKind::eStdout)) { return true; }
        if (this->drainPipeOnce(m_stderr_pipe, m_orig_stderr_handle, StreamKind::eStderr)) { return true; }
        if (m_forward_parent_stdin and this->pollParentConsoleOnce()) { return true; }
        return false;
    }

    bool hasPending() const noexcept override
    {
        if (m_wake_flag.load(std::memory_order_acquire)) { return true; }
        if (m_stdout_pipe.isReady() or m_stderr_pipe.isReady()) { return true; }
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
        if (m_stdout_pipe.m_event and not m_stdout_pipe.m_eof) { handles[count++] = m_stdout_pipe.m_event; }
        if (m_stderr_pipe.m_event and not m_stderr_pipe.m_eof) { handles[count++] = m_stderr_pipe.m_event; }
        if (m_forward_parent_stdin and m_orig_stdin_handle) { handles[count++] = m_orig_stdin_handle; }
        if (count == 0u) { return {}; }

        const DWORD timeout_ms = compute_wait_timeout_ms(deadline);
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
    bool drainPipeOnce(OverlappedPipeReader & pipe, HANDLE mirror_handle, StreamKind stream) noexcept
    {
        std::string_view chunk {};
        if (not pipe.tryRead(chunk)) { return false; }
        if (m_callbacks.m_on_output) { m_callbacks.m_on_output(m_callbacks.m_context_p, stream, chunk); }
        if (m_mirror.load(std::memory_order_acquire)) { write_all_handle(mirror_handle, chunk); }
        pipe.arm();
        return true;
    }

    void drainAllOnClose(OverlappedPipeReader & pipe, HANDLE mirror_handle, StreamKind stream) noexcept
    {
        for (;;) {
            if (pipe.m_read_pending and pipe.m_event) {
                if (WaitForSingleObject(pipe.m_event, 200u) != WAIT_OBJECT_0) { break; }
            }
            if (not this->drainPipeOnce(pipe, mirror_handle, stream)) { break; }
        }
    }

    bool pollParentConsoleOnce() noexcept
    {
        DWORD avail = 0;
        if (not GetNumberOfConsoleInputEvents(m_orig_stdin_handle, &avail) or avail == 0u) { return false; }
        std::array<INPUT_RECORD, 32> records {};
        DWORD count = 0;
        if (not ReadConsoleInputW(m_orig_stdin_handle, records.data(), static_cast<DWORD>(std::min<DWORD>(avail, static_cast<DWORD>(records.size()))), &count) or count == 0u) {
            return false;
        }
        bool processed = false;
        for (DWORD i = 0; i < count; ++i) {
            if (records[i].EventType != KEY_EVENT) { continue; }
            const KEY_EVENT_RECORD & ke = records[i].Event.KeyEvent;
            if (not ke.bKeyDown) { continue; }
            processed = true;
            const wchar_t ch = ke.uChar.UnicodeChar;
            if (ch == L'\r') {
                if (m_mirror.load(std::memory_order_acquire)) { write_all_handle(m_orig_stdout_handle, "\r\n"); }
                if (m_callbacks.m_on_parent_stdin) { m_callbacks.m_on_parent_stdin(m_callbacks.m_context_p, m_pending_parent_line); }
                m_pending_parent_line.clear();
                m_parent_high_surrogate = 0;
            } else if (ch == L'\b') {
                if (not m_pending_parent_line.empty()) {
                    do { m_pending_parent_line.pop_back(); } while (not m_pending_parent_line.empty() and (static_cast<unsigned char>(m_pending_parent_line.back()) & 0xC0u) == 0x80u);
                    if (m_mirror.load(std::memory_order_acquire)) { write_all_handle(m_orig_stdout_handle, "\b \b"); }
                }
                m_parent_high_surrogate = 0;
            } else if (ch >= 0xD800u and ch <= 0xDBFFu) {
                m_parent_high_surrogate = ch;
            } else if (ch >= 0xDC00u and ch <= 0xDFFFu) {
                if (m_parent_high_surrogate != 0) {
                    const char32_t cp = 0x10000u + (((static_cast<char32_t>(m_parent_high_surrogate) - 0xD800u) << 10u) | (static_cast<char32_t>(ch) - 0xDC00u));
                    m_parent_high_surrogate = 0;
                    const std::size_t prev_sz = m_pending_parent_line.size();
                    encode_codepoint_utf8(cp, m_pending_parent_line);
                    if (m_mirror.load(std::memory_order_acquire)) {
                        write_all_handle(m_orig_stdout_handle, std::string_view {m_pending_parent_line}.substr(prev_sz));
                    }
                }
            } else if (ch >= 0x20u and ch != 0x7Fu) {
                m_parent_high_surrogate = 0;
                const std::size_t prev_sz = m_pending_parent_line.size();
                encode_codepoint_utf8(static_cast<char32_t>(ch), m_pending_parent_line);
                if (m_mirror.load(std::memory_order_acquire)) {
                    write_all_handle(m_orig_stdout_handle, std::string_view {m_pending_parent_line}.substr(prev_sz));
                }
            }
        }
        return processed;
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
    int m_orig_stdout_fd = -1;
    int m_orig_stderr_fd = -1;
    int m_orig_stdin_fd = -1;
    HANDLE m_orig_stdout_handle = nullptr;
    HANDLE m_orig_stderr_handle = nullptr;
    HANDLE m_orig_stdin_handle = nullptr;
    UINT m_orig_stdout_cp = 0;
    bool m_restored_cp = false;
    OverlappedPipeReader m_stdout_pipe {};
    OverlappedPipeReader m_stderr_pipe {};
    HANDLE m_stdin_write_handle = nullptr;
    HANDLE m_wake_event = nullptr;
    std::mutex m_stdin_mutex {};
    std::string m_pending_parent_line {};
    wchar_t m_parent_high_surrogate = 0;
};

} // namespace

std::unique_ptr<IoRedirector> IoRedirector::create()
{
    return std::make_unique<Win32IoRedirector>();
}

} // namespace lcf::console::details
