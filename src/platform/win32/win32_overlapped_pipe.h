#pragma once

#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <system_error>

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

[[nodiscard]] std::expected<PipeHandlePair, std::error_code> create_overlapped_pipe_pair() noexcept;

class OverlappedPipeReader
{
public:
    OverlappedPipeReader() noexcept = default;
    ~OverlappedPipeReader() noexcept { this->cancelAndClose(); }
    OverlappedPipeReader(const OverlappedPipeReader &) = delete;
    OverlappedPipeReader & operator=(const OverlappedPipeReader &) = delete;
    OverlappedPipeReader(OverlappedPipeReader &&) = delete;
    OverlappedPipeReader & operator=(OverlappedPipeReader &&) = delete;
public:
    [[nodiscard]] std::error_code init(HANDLE read_handle) noexcept;
    void arm() noexcept;
    [[nodiscard]] bool isReady() const noexcept;
    [[nodiscard]] bool waitPending(DWORD timeout_ms) const noexcept;
    [[nodiscard]] std::optional<std::string_view> tryRead() noexcept;
    void cancelAndClose() noexcept;

    [[nodiscard]] HANDLE getEvent() const noexcept { return m_event; }
    [[nodiscard]] bool isWaitable() const noexcept { return m_event != nullptr and m_state != OverlappedPipeState::eEof; }
private:
    [[nodiscard]] std::optional<std::string_view> completePendingRead() noexcept;
private:
    HANDLE m_read_handle = nullptr;
    HANDLE m_event = nullptr;
    OVERLAPPED m_overlapped {};
    std::array<char, k_pipe_read_buffer_bytes> m_buffer {};
    DWORD m_immediate_bytes = 0;
    OverlappedPipeState m_state = OverlappedPipeState::eIdle;
};

} // namespace lcf::console::details
