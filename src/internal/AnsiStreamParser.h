#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace lcf::console::details {

class StyledLineBuffer;

class AnsiStreamParser
{
    static constexpr std::size_t k_max_csi_params = 16u;
    static constexpr unsigned k_csi_param_max = 65535u;
    static constexpr unsigned k_decimal_base = 10u;

    enum class Mode : std::uint8_t
    {
        eGround = 0,
        eOsc,
        eOscEscape,
        eEscape,
        eCsi,
    };

    struct CsiAccumulator
    {
        void reset() noexcept { *this = {}; }

        void appendDigit(unsigned digit) noexcept
        {
            m_current = static_cast<std::uint16_t>(std::min(k_csi_param_max, m_current * k_decimal_base + digit));
            m_has_current = true;
        }

        void pushParam() noexcept
        {
            if (m_count < m_params.size()) { m_params[m_count++] = m_current; }
            m_current = 0;
            m_has_current = false;
        }

        void finalize() noexcept
        {
            if (m_has_current or m_count > 0u) { this->pushParam(); }
        }

        void markPrivate() noexcept { m_private = true; }
        [[nodiscard]] bool isPrivate() const noexcept { return m_private; }
        [[nodiscard]] std::span<const std::uint16_t> params() const noexcept { return {m_params.data(), m_count}; }
        [[nodiscard]] unsigned paramOr(std::size_t index, unsigned fallback) const noexcept { return (index < m_count) ? m_params[index] : fallback; }

        std::array<std::uint16_t, k_max_csi_params> m_params {};
        std::size_t m_count = 0;
        std::uint16_t m_current = 0;
        bool m_has_current = false;
        bool m_private = false;
    };
public:
    void feed(std::string_view bytes, StreamKind stream, StyledLineBuffer & buffer) noexcept;
    void resetStyle() noexcept { m_style = {}; }
private:
    void stepGround(
        std::size_t & span_start, std::size_t index,
        std::string_view bytes, StreamKind stream, StyledLineBuffer & buffer) noexcept;
    void stepEscape(char ch) noexcept;
    void stepCsi(char ch, StyledLineBuffer & buffer) noexcept;
    void stepOsc(char ch) noexcept;
    void stepOscEscape(char ch) noexcept;
    void dispatchCsi(char final_byte, StyledLineBuffer & buffer) noexcept;
private:
    Mode m_mode = Mode::eGround;
    TextStyle m_style {};
    CsiAccumulator m_csi {};
};

} // namespace lcf::console::details
