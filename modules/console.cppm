module;

#include <console/Console.h>
#include <console/error.h>
#include <console/utils/color.h>
#include <console/utils/storage.h>

export module lcf.console;

export namespace lcf::console {

namespace config {
using lcf::console::config::k_default_max_lines;
using lcf::console::config::k_default_text_buffer_bytes;
using lcf::console::config::k_default_max_segments;
using lcf::console::config::k_default_history_capacity;
using lcf::console::config::k_default_max_input_bytes;
using lcf::console::config::k_default_submitted_queue_capacity;
using lcf::console::config::k_default_redirect_streams;
using lcf::console::config::k_default_console_flags;
using lcf::console::config::k_default_input_prompt;
} // namespace config

using lcf::console::is_enum_flags_v;
using lcf::console::enum_flags_c;
using lcf::console::operator|;
using lcf::console::operator&;
using lcf::console::operator^;
using lcf::console::operator~;
using lcf::console::operator|=;
using lcf::console::operator&=;
using lcf::console::operator^=;
using lcf::console::has_flags;
using lcf::console::has_any_flags;

using lcf::console::wakeable_c;
using lcf::console::AnyWakeableRef;
using lcf::console::unique_handle_traits_c;
using lcf::console::UniqueHandle;

using lcf::console::errc;
using lcf::console::console_category;
using lcf::console::make_error_code;

using lcf::console::StreamKind;
using lcf::console::StandardStreamFlags;
using lcf::console::ConsoleFlags;
using lcf::console::ConsoleClearFlags;
using lcf::console::WakeTargetKind;
using lcf::console::ColorKind;
using lcf::console::IndexedColor;
using lcf::console::TextStyleFlags;
using lcf::console::EditAction;

using lcf::console::Rgb;
using lcf::console::Color;
using lcf::console::xterm_color_to_rgb;
using lcf::console::to_rgb;
using lcf::console::resolve_rgb;
using lcf::console::TextStyle;
using lcf::console::TextSegment;
using lcf::console::StyledLine;
using lcf::console::InputState;
using lcf::console::CompletionContext;
using lcf::console::CompletionCandidate;
using lcf::console::CompletionResult;
using lcf::console::ConsoleSnapshot;
using lcf::console::HistoryBufferCapacity;
using lcf::console::ReadBufferCapacity;
using lcf::console::StorageRequirements;
using lcf::console::storage_requirements_of;
using lcf::console::operator+;

using lcf::console::ConsoleOptions;
using lcf::console::HistoryBuffer;
using lcf::console::ReadBuffer;
using lcf::console::Console;
using lcf::console::make_console;

} // namespace lcf::console
