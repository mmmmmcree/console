#pragma once

#include <console/Console.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace lcf::console_example {

inline constexpr std::size_t k_input_buffer_bytes = 1024u;
inline constexpr std::size_t k_filter_buffer_bytes = 128u;

struct ConsoleWidgetActions
{
    bool m_request_toggle_detach = false;
    bool m_request_close_overlay = false;
};

class ConsoleWidget
{
public:
    ConsoleWidgetActions draw(lcf::console::Console & console, bool is_detached);
private:
    lcf::console::ReadBuffer m_read_buffer {};
    lcf::console::CompletionResult m_completion {};
    std::array<char, k_input_buffer_bytes> m_input_buffer {};
    std::array<char, k_filter_buffer_bytes> m_filter_buffer {};
    std::size_t m_selected_candidate = 0;
    std::optional<std::size_t> m_pending_candidate_apply {};
    bool m_pending_accept_hint = false;
    bool m_pending_clear_input = false;
    bool m_completion_dismissed = false;
    bool m_cursor_at_end = true;
    bool m_auto_scroll = true;
    bool m_focus_input_next = true;
    std::uint64_t m_last_total_lines = 0;
};

} // namespace lcf::console_example
