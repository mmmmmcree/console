#pragma once

#include <console/config/macros.h>
#include <console/declarations/enums.h>

#include <cstddef>
#include <string_view>

LCF_CONSOLE_EXPORT
namespace lcf::console::config {

inline constexpr std::size_t k_default_max_lines = 4096u;
inline constexpr std::size_t k_default_text_buffer_bytes = 512u * 1024u;
inline constexpr std::size_t k_default_max_runs = 16384u;
inline constexpr std::size_t k_default_history_capacity = 256u;
inline constexpr std::size_t k_default_max_input_bytes = 4096u;
inline constexpr std::size_t k_default_submitted_queue_capacity = 64u;
inline constexpr ConsoleFlags k_default_console_flags =
    ConsoleFlags::eEchoSubmittedInput |
    ConsoleFlags::eMirrorOriginalStreams |
    ConsoleFlags::eForwardOriginalStdin;
inline constexpr std::string_view k_default_input_prompt = "> ";

} // namespace lcf::console::config
