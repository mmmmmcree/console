#include "internal/IoRedirector.h"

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
#include <thread>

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

class Win32IoRedirector final : public IoRedirector
{
public:
    ~Win32IoRedirector() noexcept override { this->detach(); }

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
            if (not CreatePipe(&read_h, &write_h, nullptr, 65536u)) {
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
            m_stdout_read_handle = read_h;
        }

        if (m_redirect_stderr) {
            m_orig_stderr_fd = _dup(2);
            m_orig_stderr_handle = GetStdHandle(STD_ERROR_HANDLE);
            HANDLE read_h = nullptr;
            HANDLE write_h = nullptr;
            if (not CreatePipe(&read_h, &write_h, nullptr, 65536u)) {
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
            m_stderr_read_handle = read_h;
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
        }

        m_attached.store(true, std::memory_order_release);

        if (m_stdout_read_handle) {
            m_stdout_thread = std::thread([this] { this->readerLoop(m_stdout_read_handle, m_orig_stdout_handle, StreamKind::eStdout); });
        }
        if (m_stderr_read_handle) {
            m_stderr_thread = std::thread([this] { this->readerLoop(m_stderr_read_handle, m_orig_stderr_handle, StreamKind::eStderr); });
        }

        if (m_redirect_stdin and forward_original_stdin and m_orig_stdin_handle and m_orig_stdin_handle != INVALID_HANDLE_VALUE) {
            DWORD mode = 0;
            if (GetConsoleMode(m_orig_stdin_handle, &mode)) {
                m_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                if (m_stop_event) {
                    m_parent_stdin_thread = std::thread([this] { this->parentConsoleStdinLoop(); });
                }
            }
        }

        return {};
    }

    void detach() noexcept override
    {
        if (not m_attached.exchange(false, std::memory_order_acq_rel)
            and not m_stdout_read_handle and not m_stderr_read_handle and not m_stdin_write_handle) {
            return;
        }

        std::cout.flush();
        std::cerr.flush();
        std::fflush(stdout);
        std::fflush(stderr);

        if (m_stop_event) { SetEvent(m_stop_event); }
        if (m_parent_stdin_thread.joinable()) { m_parent_stdin_thread.join(); }
        if (m_stop_event) { CloseHandle(m_stop_event); m_stop_event = nullptr; }

        if (m_redirect_stdout) {
            // Restoring fd 1 closes the pipe write end, cleanly signaling EOF to the reader thread.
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

        if (m_stdout_thread.joinable()) { m_stdout_thread.join(); }
        if (m_stderr_thread.joinable()) { m_stderr_thread.join(); }

        if (m_stdout_read_handle) { CloseHandle(m_stdout_read_handle); m_stdout_read_handle = nullptr; }
        if (m_stderr_read_handle) { CloseHandle(m_stderr_read_handle); m_stderr_read_handle = nullptr; }
        m_orig_stdout_handle = nullptr;
        m_orig_stderr_handle = nullptr;
        m_orig_stdin_handle = nullptr;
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
private:
    void readerLoop(HANDLE read_handle, HANDLE mirror_handle, StreamKind stream) noexcept
    {
        std::array<char, 4096> buf {};
        for (;;) {
            DWORD nread = 0;
            if (not ReadFile(read_handle, buf.data(), static_cast<DWORD>(buf.size()), &nread, nullptr) or nread == 0u) { break; }
            const std::string_view chunk {buf.data(), nread};
            if (m_callbacks.m_on_output) { m_callbacks.m_on_output(m_callbacks.m_context_p, stream, chunk); }
            if (m_mirror.load(std::memory_order_acquire)) { write_all_handle(mirror_handle, chunk); }
        }
    }

    void parentConsoleStdinLoop() noexcept
    {
        std::string pending_line;
        wchar_t high_surrogate = 0;
        const std::array<HANDLE, 2> wait_handles {m_stop_event, m_orig_stdin_handle};
        std::array<INPUT_RECORD, 32> records {};

        for (;;) {
            const DWORD wait_res = WaitForMultipleObjects(2u, wait_handles.data(), FALSE, INFINITE);
            if (wait_res != WAIT_OBJECT_0 + 1u) { break; }
            DWORD count = 0;
            if (not ReadConsoleInputW(m_orig_stdin_handle, records.data(), static_cast<DWORD>(records.size()), &count)) { break; }
            for (DWORD i = 0; i < count; ++i) {
                if (records[i].EventType != KEY_EVENT) { continue; }
                const KEY_EVENT_RECORD & ke = records[i].Event.KeyEvent;
                if (not ke.bKeyDown) { continue; }
                const wchar_t ch = ke.uChar.UnicodeChar;
                if (ch == L'\r') {
                    if (m_mirror.load(std::memory_order_acquire)) { write_all_handle(m_orig_stdout_handle, "\r\n"); }
                    if (m_callbacks.m_on_parent_stdin) { m_callbacks.m_on_parent_stdin(m_callbacks.m_context_p, pending_line); }
                    pending_line.clear();
                    high_surrogate = 0;
                } else if (ch == L'\b') {
                    if (not pending_line.empty()) {
                        do { pending_line.pop_back(); } while (not pending_line.empty() and (static_cast<unsigned char>(pending_line.back()) & 0xC0u) == 0x80u);
                        if (m_mirror.load(std::memory_order_acquire)) { write_all_handle(m_orig_stdout_handle, "\b \b"); }
                    }
                    high_surrogate = 0;
                } else if (ch >= 0xD800u and ch <= 0xDBFFu) {
                    high_surrogate = ch;
                } else if (ch >= 0xDC00u and ch <= 0xDFFFu) {
                    if (high_surrogate != 0) {
                        const char32_t cp = 0x10000u + (((static_cast<char32_t>(high_surrogate) - 0xD800u) << 10u) | (static_cast<char32_t>(ch) - 0xDC00u));
                        high_surrogate = 0;
                        const std::size_t prev_sz = pending_line.size();
                        encode_codepoint_utf8(cp, pending_line);
                        if (m_mirror.load(std::memory_order_acquire)) {
                            write_all_handle(m_orig_stdout_handle, std::string_view {pending_line}.substr(prev_sz));
                        }
                    }
                } else if (ch >= 0x20u and ch != 0x7Fu) {
                    high_surrogate = 0;
                    const std::size_t prev_sz = pending_line.size();
                    encode_codepoint_utf8(static_cast<char32_t>(ch), pending_line);
                    if (m_mirror.load(std::memory_order_acquire)) {
                        write_all_handle(m_orig_stdout_handle, std::string_view {pending_line}.substr(prev_sz));
                    }
                }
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
    int m_orig_stdout_fd = -1;
    int m_orig_stderr_fd = -1;
    int m_orig_stdin_fd = -1;
    HANDLE m_orig_stdout_handle = nullptr;
    HANDLE m_orig_stderr_handle = nullptr;
    HANDLE m_orig_stdin_handle = nullptr;
    UINT m_orig_stdout_cp = 0;
    bool m_restored_cp = false;
    HANDLE m_stdout_read_handle = nullptr;
    HANDLE m_stderr_read_handle = nullptr;
    HANDLE m_stdin_write_handle = nullptr;
    HANDLE m_stop_event = nullptr;
    std::mutex m_stdin_mutex {};
    std::thread m_stdout_thread {};
    std::thread m_stderr_thread {};
    std::thread m_parent_stdin_thread {};
};

} // namespace

std::unique_ptr<IoRedirector> IoRedirector::create()
{
    return std::make_unique<Win32IoRedirector>();
}

} // namespace lcf::console::details
