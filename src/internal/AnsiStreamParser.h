#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace lcf::console::details {

class StyledLineBuffer;

enum class AnsiMode : std::uint8_t
{
    eGround,
    eOsc,
    eOscEscape,
    eEscape,
    eCsi,
};

struct CsiAccumulator
{
    static constexpr std::size_t k_max_params = 16u;
    std::array<std::uint16_t, k_max_params> m_params {};
    std::size_t m_param_index = 0;
    bool m_private = false;
};

class AnsiStreamParser
{
public:
    void feed(std::string_view bytes, StreamKind stream_kind, StyledLineBuffer & buffer) noexcept;
private:
    AnsiMode m_mode = AnsiMode::eGround;
    TextStyle m_style {};
    CsiAccumulator m_csi {};
};

} // namespace lcf::console::details
