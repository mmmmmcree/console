#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace lcf::console::details {

class StyledLineBuffer;

enum class AnsiParserMode : std::uint8_t
{
    eGround = 0,
    eOsc = 1,
    eOscEscape,
    eEscape,
    eCsi,
};

struct CsiAccumulator
{
    std::array<std::uint16_t, 16> m_params {};
    std::size_t m_count = 0;
    std::uint16_t m_current = 0;
    bool m_has_current = false;
    bool m_private = false;
};

struct AnsiParserState
{
    AnsiParserMode m_mode = AnsiParserMode::eGround;
    TextStyle m_style {};
    CsiAccumulator m_csi {};
};

class AnsiStreamParser
{
public:
    void feed(std::string_view bytes, StreamKind stream, StyledLineBuffer & buffer) noexcept;
    void resetStyle() noexcept { m_state.m_style = {}; }
private:
    AnsiParserState m_state {};
};

} // namespace lcf::console::details
