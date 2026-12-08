#pragma once

#include <console/config/macros.h>
#include <console/utils/enum_flags.h>

#include <cstdint>
#include <utility>

LCF_CONSOLE_EXPORT
namespace lcf::console {

enum class StreamKind : std::uint8_t
{
    eStdout = 0,
    eStderr,
    eSystem,
    eInputEcho,
};

enum class ConsoleFlags : std::uint8_t
{
    eNone = 0x0u,
    eRedirectStdout = 0x1u << std::to_underlying(StreamKind::eStdout),
    eRedirectStderr = 0x1u << std::to_underlying(StreamKind::eStderr),
    eRedirectStdin = 0x1u << 2,
    eMirrorOriginalStreams = 0x1u << 3,
    eForwardOriginalStdin = 0x1u << 4,
    eEchoSubmittedInput = 0x1u << 5,
    eRedirectAllStandardStreams = (0x1u << 0) | (0x1u << 1) | (0x1u << 2),
};

template <>
inline constexpr bool is_enum_flags_v<ConsoleFlags> = true;

enum class ColorKind : std::uint8_t
{
    eDefault = 0,
    eIndexed,
    eRgb,
};

enum class TextStyleFlags : std::uint8_t
{
    eNone = 0x0u,
    eBold = 0x1u << 0,
    eDim = 0x1u << 1,
    eItalic = 0x1u << 2,
    eUnderline = 0x1u << 3,
    eInverse = 0x1u << 4,
    eStrikethrough = 0x1u << 5,
};

template <>
inline constexpr bool is_enum_flags_v<TextStyleFlags> = true;

enum class StepStatus : std::uint8_t
{
    eIdle = 0,
    eSucceeded,
    eStopped,
    eFailed,
};

enum class EditKey : std::uint8_t
{
    eBackspace = 0,
    eDelete,
    eLeft,
    eRight,
    eHome,
    eEnd,
    eUp,
    eDown,
    eEnter,
    eTab,
    eEscape,
};

} // namespace lcf::console
