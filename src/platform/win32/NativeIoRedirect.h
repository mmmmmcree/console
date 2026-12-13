#pragma once

#include "platform/io_redirect_common.h"
#include "platform/win32/win32_overlapped_pipe.h"

#include <console/declarations/enums.h>
#include <console/utils/enum_flags.h>

#include <array>
#include <utility>

namespace lcf::console::details {

struct SavedConsoleOutput
{
    void enableUtf8Vt(HANDLE console_handle) noexcept
    {
        if (not console_handle or console_handle == INVALID_HANDLE_VALUE) { return; }
        if (not GetConsoleMode(console_handle, &m_mode)) { return; }
        m_codepage = GetConsoleOutputCP();
        m_handle = console_handle;
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleMode(console_handle, m_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }

    void restore() noexcept
    {
        if (not m_handle) { return; }
        SetConsoleOutputCP(m_codepage);
        SetConsoleMode(std::exchange(m_handle, nullptr), m_mode);
    }

    UINT m_codepage = 0;
    DWORD m_mode = 0;
    HANDLE m_handle = nullptr;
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

struct OriginalConsoleInput
{
    PendingLineBuffer m_pending_line {};
    wchar_t m_high_surrogate = 0;
};

struct Win32StdinChannel
{
    int m_orig_fd = -1;
    HANDLE m_orig_handle = nullptr;
    HANDLE m_write_handle = nullptr;
    bool m_original_available = false;
    OriginalConsoleInput m_original_input {};
};

struct NativeIoRedirect
{
    [[nodiscard]] bool canReadHostInput(ConsoleFlags console_flags) const noexcept
    { return not has_flags(console_flags, ConsoleFlags::eNoHostInput) and m_stdin.m_original_available and m_stdin.m_orig_handle != nullptr; }
    [[nodiscard]] bool readOutputPipe(
        Win32OutputChannel & channel, StreamKind stream_kind,
        const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept;
    void drainOutputPipeOnClose(
        Win32OutputChannel & channel, StreamKind stream_kind,
        const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept;
    [[nodiscard]] bool readHostInput(const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept;
    void appendAndMirrorCodepoint(char32_t codepoint, HANDLE orig_stdout, bool mirror_host_output) noexcept;
    void handleHostEnter(HANDLE orig_stdout, const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept;
    void handleHostBackspace(HANDLE orig_stdout, bool mirror_host_output) noexcept;
    void handleHostLowSurrogate(wchar_t low_unit, HANDLE orig_stdout, bool mirror_host_output) noexcept;
    void handleHostKeyChar(wchar_t ch, HANDLE orig_stdout, const IoRedirectCallbacks & callbacks, bool mirror_host_output) noexcept;
    std::array<Win32OutputChannel, k_output_channel_count> m_outputs {};
    SavedConsoleOutput m_saved_output {};
    Win32StdinChannel m_stdin {};
    HANDLE m_wake_event = nullptr;
};

} // namespace lcf::console::details
