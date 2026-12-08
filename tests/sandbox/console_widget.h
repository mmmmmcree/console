#pragma once

#include <console/Console.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace lcf::console_sandbox {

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
    std::array<char, k_input_buffer_bytes> m_input_buffer {};
    std::array<char, k_filter_buffer_bytes> m_filter_buffer {};
    bool m_auto_scroll = true;
    bool m_focus_input_next = true;
    std::uint64_t m_last_total_lines = 0;
};

} // namespace lcf::console_sandbox
