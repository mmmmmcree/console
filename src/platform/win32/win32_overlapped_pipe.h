#pragma once

#include <windows.h>

#include <array>
#include <cstdint>
#include <string_view>

namespace lcf::console::details {

enum class OverlappedPipeState : std::uint8_t
{
    eIdle = 0,
    ePending,
    eImmediate,
    eEof,
};

bool create_overlapped_pipe_pair(HANDLE & out_read, HANDLE & out_write) noexcept;

class OverlappedPipeReader
{
public:
    bool init(HANDLE read_handle) noexcept;
    void arm() noexcept;
    bool isReady() const noexcept;
    bool tryRead(std::string_view & out_chunk) noexcept;
    void cancelAndClose() noexcept;

    HANDLE getEvent() const noexcept { return m_event; }
    bool isPending() const noexcept { return m_state == OverlappedPipeState::ePending; }
    bool isWaitable() const noexcept { return m_event != nullptr and m_state != OverlappedPipeState::eEof; }
private:
    HANDLE m_read_handle = nullptr;
    HANDLE m_event = nullptr;
    OVERLAPPED m_overlapped {};
    std::array<char, 4096> m_buf {};
    DWORD m_immediate_bytes = 0;
    OverlappedPipeState m_state = OverlappedPipeState::eIdle;
};

} // namespace lcf::console::details
