#pragma once

#include <console/console.h>

#include <array>
#include <cstdint>

namespace lcf::console_sandbox {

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
    std::array<char, 1024> m_input_buf {};
    std::array<char, 128> m_filter_buf {};
    bool m_auto_scroll = true;
    bool m_focus_input_next = true;
    std::uint64_t m_last_total_lines = 0;
};

} // namespace lcf::console_sandbox
