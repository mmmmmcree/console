#pragma once

#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace lcf::console::details {

inline constexpr std::size_t k_pipe_read_buffer_bytes = 4096u;

enum class OverlappedPipeState : std::uint8_t
{
    eIdle = 0,
    ePending,
    eImmediate,
    eEof,
};

struct PipeHandlePair
{
    HANDLE m_read = nullptr;
    HANDLE m_write = nullptr;
};

std::optional<PipeHandlePair> create_overlapped_pipe_pair() noexcept;

class OverlappedPipeReader
{
public:
    bool init(HANDLE read_handle) noexcept;
    void arm() noexcept;
    bool isReady() const noexcept;
    bool waitPending(DWORD timeout_ms) const noexcept;
    bool tryRead(std::string_view & out_chunk) noexcept;
    void cancelAndClose() noexcept;

    HANDLE getEvent() const noexcept { return m_event; }
    bool isWaitable() const noexcept { return m_event != nullptr and m_state != OverlappedPipeState::eEof; }
private:
    bool completePendingRead(std::string_view & out_chunk) noexcept;
private:
    HANDLE m_read_handle = nullptr;
    HANDLE m_event = nullptr;
    OVERLAPPED m_overlapped {};
    std::array<char, k_pipe_read_buffer_bytes> m_buffer {};
    DWORD m_immediate_bytes = 0;
    OverlappedPipeState m_state = OverlappedPipeState::eIdle;
};

} // namespace lcf::console::details
