#pragma once

#include <console/config/macros.h>
#include <console/declarations/enums.h>
#include <console/declarations/structs.h>
#include <console/export.h>
#include <console/HistoryBuffer.h>
#include <console/options.h>
#include <console/ReadBuffer.h>
#include <console/utils/AnyWakeableRef.h>
#include <console/utils/UniqueHandle.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

LCF_CONSOLE_EXPORT
namespace lcf::console {

namespace details {

struct ConsoleImpl;

struct ConsoleImplHandleTraits
{
    static constexpr ConsoleImpl * invalid() noexcept { return nullptr; }
    LCF_CONSOLE_API static void close(ConsoleImpl * impl_p) noexcept;
};

} // namespace details

class Console
{
    friend LCF_CONSOLE_API std::expected<Console, std::error_code> make_console(const ConsoleOptions &) noexcept;
public:
    using clock_t = std::chrono::steady_clock;
    using completion_provider_t = std::function<CompletionResult(CompletionContext)>;
    using interrupt_callback_t = std::function<void()>;
    using line_callback_t = std::function<void(std::string_view)>;
public:
    ~Console() noexcept = default;
    Console() noexcept = default;
    Console(const Console &) = delete;
    Console(Console &&) noexcept = default;
    Console & operator=(const Console &) = delete;
    Console & operator=(Console &&) noexcept = default;
    explicit operator bool() const noexcept { return static_cast<bool>(m_impl); }
public:
    LCF_CONSOLE_API void write(StreamKind stream_kind, std::string_view utf8_ansi) noexcept;
    LCF_CONSOLE_API void writeLine(StreamKind stream_kind, std::string_view utf8_ansi) noexcept;
    LCF_CONSOLE_API void clear(ConsoleClearFlags clear_flags) noexcept;
    LCF_CONSOLE_API std::error_code attachStandardStreams(StandardStreamFlags standard_stream_flags) noexcept;
    LCF_CONSOLE_API void detachStandardStreams() noexcept;
    LCF_CONSOLE_API StandardStreamFlags getAttachedStandardStreams() const noexcept;
    LCF_CONSOLE_API ConsoleFlags getFlags() const noexcept;
    LCF_CONSOLE_API void addFlags(ConsoleFlags flags) noexcept;
    LCF_CONSOLE_API void removeFlags(ConsoleFlags flags) noexcept;
    LCF_CONSOLE_API bool drainReadyIo() noexcept;
    LCF_CONSOLE_API std::error_code wait() noexcept;
    LCF_CONSOLE_API std::error_code waitUntil(clock_t::time_point deadline) noexcept;
    LCF_CONSOLE_API bool canWait() const noexcept;
    LCF_CONSOLE_API void wake() noexcept;
    LCF_CONSOLE_API void requestStop() noexcept;
    LCF_CONSOLE_API bool isStopRequested() const noexcept;
    LCF_CONSOLE_API std::error_code submitLine(std::string_view utf8_line) noexcept;
    LCF_CONSOLE_API std::optional<std::string> tryPopSubmittedLine();
    LCF_CONSOLE_API std::error_code writeStdinBytes(std::string_view utf8_bytes) noexcept;
    LCF_CONSOLE_API void feedText(std::string_view utf8_text) noexcept;
    LCF_CONSOLE_API void applyAction(EditAction action) noexcept;
    LCF_CONSOLE_API void setInputText(std::string_view utf8_text) noexcept;
    LCF_CONSOLE_API void setInputCursor(std::size_t cursor_byte_offset) noexcept;
    LCF_CONSOLE_API void replaceInputRange(std::size_t begin_byte, std::size_t end_byte, std::string_view replacement) noexcept;
    LCF_CONSOLE_API std::error_code setInputPrompt(std::string_view utf8_prompt) noexcept;
    LCF_CONSOLE_API void pushHistory(std::string_view utf8_line) noexcept;
    LCF_CONSOLE_API void setWakeTarget(WakeTargetKind wake_target_kind, AnyWakeableRef wake_target) noexcept;
    LCF_CONSOLE_API void setCompletionProvider(completion_provider_t provider) noexcept;
    LCF_CONSOLE_API CompletionResult queryCompletions() const noexcept;
    LCF_CONSOLE_API void setInterruptCallback(interrupt_callback_t callback) noexcept;
    LCF_CONSOLE_API void triggerInterrupt() noexcept;
    LCF_CONSOLE_API void setLineCallback(line_callback_t callback) noexcept;
    LCF_CONSOLE_API std::uint64_t getRevision() const noexcept;
    LCF_CONSOLE_API ConsoleSnapshot getSnapshot() const noexcept;
    LCF_CONSOLE_API InputState copyInputState() const;
    LCF_CONSOLE_API HistoryBufferCapacity getHistoryBufferCapacity() const noexcept;
    LCF_CONSOLE_API std::expected<bool, std::error_code> readHistory(HistoryBuffer & target) const noexcept;
    LCF_CONSOLE_API ReadBufferCapacity getReadBufferCapacity() const noexcept;
    LCF_CONSOLE_API std::expected<bool, std::error_code> readLines(ReadBuffer & target) const noexcept;
private:
    details::ConsoleImpl & getImpl() const noexcept;
private:
    UniqueHandle<details::ConsoleImpl *, details::ConsoleImplHandleTraits> m_impl {};
};

[[nodiscard]] LCF_CONSOLE_API std::expected<Console, std::error_code> make_console(const ConsoleOptions & options = {}) noexcept;

} // namespace lcf::console
