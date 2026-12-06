#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace lcf::console::details {

class StyledLineBuffer;

class AnsiStreamParser
{
public:
    void feed(std::string_view bytes, StreamKind stream, StyledLineBuffer & buffer) noexcept;
    void resetStyle() noexcept { m_style = {}; }
private:
    enum class State : std::uint8_t
    {
        eGround = 0,
        eEscape,
        eCsi,
        eOsc,
        eOscEscape,
    };

    void handleCsi(char final_byte, StyledLineBuffer & buffer) noexcept;
    void handleSgr() noexcept;
private:
    State m_state = State::eGround;
    TextStyle m_style {};
    std::array<int, 16> m_params {};
    std::size_t m_param_count = 0;
    int m_current_param = -1;
    bool m_csi_private = false;
};

} // namespace lcf::console::details
