#pragma once

#include <console/config/macros.h>
#include <console/utils/enum_flags.h>

#include <cstdint>

LCF_CONSOLE_EXPORT
namespace lcf::console {

enum class StreamKind : std::uint8_t
{
    eStdout = 0,
    eStderr = 1,
    eSystem = 2,
    eInputEcho = 3,
};

enum class StandardStreamFlags : std::uint8_t
{
    eNone = 0x0u,
    eStdout = 0x1u << 0,
    eStderr = 0x1u << 1,
    eStdin = 0x1u << 2,
    eAll = eStdout | eStderr | eStdin,
};

template <>
inline constexpr bool is_enum_flags_v<StandardStreamFlags> = true;

enum class ConsoleFlags : std::uint8_t
{
    eNone = 0x0u,
    eNoHostOutput = 0x1u << 0,
    eNoHostInput = 0x1u << 1,
    eNoInputEcho = 0x1u << 2,
};

template <>
inline constexpr bool is_enum_flags_v<ConsoleFlags> = true;

enum class ConsoleClearFlags : std::uint8_t
{
    eNone = 0x0u,
    eOutput = 0x1u << 0,
    eInput = 0x1u << 1,
    eAll = eOutput | eInput,
};

template <>
inline constexpr bool is_enum_flags_v<ConsoleClearFlags> = true;

enum class WakeTargetKind : std::uint8_t
{
    eOutput = 0,
    eInput = 1,
};

enum class ColorKind : std::uint8_t
{
    eDefault = 0,
    eIndexed,
    eRgb,
};

enum class IndexedColor : std::uint8_t {};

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

enum class EditAction : std::uint8_t
{
    eCursorLeft = 0,
    eCursorRight,
    eWordLeft,
    eWordRight,
    eLineStart,
    eLineEnd,
    eDeleteBackChar,
    eDeleteForwardChar,
    eDeleteBackWord,
    eDeleteToLineStart,
    eDeleteToLineEnd,
    eHistoryPrev,
    eHistoryNext,
    eInsertNewline,
    eSubmit,
    eClear,
};

} // namespace lcf::console
