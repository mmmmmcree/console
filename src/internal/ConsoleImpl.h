#pragma once

#include <console/console.h>

#include "internal/AnsiStreamParser.h"
#include "internal/IoRedirector.h"
#include "internal/LineEditor.h"
#include "internal/StringRing.h"
#include "internal/StyledLineBuffer.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <string_view>
#include <system_error>

namespace lcf::console::details {

struct ConsoleState
{
    ConsoleState(std::pmr::memory_resource * resource_p, const ConsoleOptions & options);

    std::pmr::memory_resource * m_resource_p = nullptr;
    mutable std::mutex m_mutex {};
    mutable std::mutex m_callback_mutex {};
    StyledLineBuffer m_buffer;
    LineEditor m_editor;
    StringRing m_submitted;
    std::array<AnsiStreamParser, 2> m_parsers {};
    std::pmr::string m_prompt;
    bool m_echo_submitted_input = true;
    bool m_mirror_to_original_streams = true;
    bool m_forward_original_stdin = true;
    AnyWakeableRef m_wake_target {};
    AnyWakeableRef m_input_wake_target {};
    Console::completion_callback_t m_completion_callback {};
    Console::line_callback_t m_line_callback {};
    std::unique_ptr<IoRedirector> m_redirector {};
    std::atomic<std::uint64_t> m_revision {0};
    std::atomic<bool> m_stop_requested {false};
};

void notify_wake_target(std::mutex & mtx, const AnyWakeableRef & target_member) noexcept;
void write_unlocked(ConsoleState & state, std::string_view utf8_ansi, StreamKind stream) noexcept;
std::error_code submit_line_internal(ConsoleState & state, std::string_view utf8_line, bool add_to_history) noexcept;

} // namespace lcf::console::details

namespace lcf::console {

struct Console::Impl : details::ConsoleState
{
    using ConsoleState::ConsoleState;
};

} // namespace lcf::console
