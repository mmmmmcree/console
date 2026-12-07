#include "platform/win32/win32_overlapped_pipe.h"

#include <atomic>
#include <cstdio>
#include <cstring>

namespace lcf::console::details {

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

    if (connect_err == ERROR_IO_PENDING) {
        DWORD ignored = 0;
        (void)GetOverlappedResult(server_h, &connect_ov, &ignored, TRUE);
    }
    CloseHandle(connect_ev);
    out_read = server_h;
    out_write = client_h;
    return true;
}

bool OverlappedPipeReader::init(HANDLE read_handle) noexcept
{
    m_read_handle = read_handle;
    m_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (not m_event) {
        m_read_handle = nullptr;
        return false;
    }
    m_immediate_bytes = 0;
    m_state = OverlappedPipeState::eIdle;
    this->arm();
    return true;
}

void OverlappedPipeReader::arm() noexcept
{
    if (not m_read_handle or m_state != OverlappedPipeState::eIdle) { return; }
    ResetEvent(m_event);
    std::memset(&m_overlapped, 0, sizeof(m_overlapped));
    m_overlapped.hEvent = m_event;
    DWORD bytes = 0;
    if (ReadFile(m_read_handle, m_buf.data(), static_cast<DWORD>(m_buf.size()), &bytes, &m_overlapped)) {
        if (bytes > 0u) {
            m_immediate_bytes = bytes;
            m_state = OverlappedPipeState::eImmediate;
            SetEvent(m_event);
        } else {
            m_state = OverlappedPipeState::eEof;
        }
        return;
    }
    if (GetLastError() == ERROR_IO_PENDING) {
        m_state = OverlappedPipeState::ePending;
    } else {
        m_state = OverlappedPipeState::eEof;
    }
}

bool OverlappedPipeReader::isReady() const noexcept
{
    if (not m_read_handle) { return false; }
    if (m_state == OverlappedPipeState::eImmediate) { return true; }
    if (m_state != OverlappedPipeState::ePending) { return false; }
    return WaitForSingleObject(m_event, 0u) == WAIT_OBJECT_0;
}

bool OverlappedPipeReader::tryRead(std::string_view & out_chunk) noexcept
{
    if (not m_read_handle or m_state == OverlappedPipeState::eEof) { return false; }
    if (m_state == OverlappedPipeState::eIdle) { this->arm(); }
    if (m_state == OverlappedPipeState::eImmediate) {
        out_chunk = {m_buf.data(), m_immediate_bytes};
        m_immediate_bytes = 0;
        m_state = OverlappedPipeState::eIdle;
        return true;
    }
    if (m_state != OverlappedPipeState::ePending) { return false; }

    DWORD bytes = 0;
    if (GetOverlappedResult(m_read_handle, &m_overlapped, &bytes, FALSE)) {
        if (bytes > 0u) {
            m_state = OverlappedPipeState::eIdle;
            out_chunk = {m_buf.data(), bytes};
            return true;
        }
        m_state = OverlappedPipeState::eEof;
        return false;
    }
    if (GetLastError() != ERROR_IO_INCOMPLETE) {
        m_state = OverlappedPipeState::eEof;
    }
    return false;
}

void OverlappedPipeReader::cancelAndClose() noexcept
{
    if (m_read_handle and m_state == OverlappedPipeState::ePending) {
        CancelIoEx(m_read_handle, &m_overlapped);
        DWORD ignored = 0;
        (void)GetOverlappedResult(m_read_handle, &m_overlapped, &ignored, TRUE);
    }
    if (m_event) { CloseHandle(m_event); m_event = nullptr; }
    if (m_read_handle) { CloseHandle(m_read_handle); m_read_handle = nullptr; }
    m_immediate_bytes = 0;
    m_state = OverlappedPipeState::eIdle;
}

} // namespace lcf::console::details
