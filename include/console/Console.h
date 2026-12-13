#pragma once

#include <console/config/macros.h>
#include <console/declarations/enums.h>
#include <console/declarations/structs.h>
#include <console/export.h>
#include <console/options.h>
#include <console/ReadBuffer.h>
#include <console/utils/AnyWakeableRef.h>

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

LCF_CONSOLE_EXPORT
namespace lcf::console {

class Console
{
    friend LCF_CONSOLE_API std::expected<Console, std::error_code> make_console(const ConsoleOptions &) noexcept;
public:
    using clock_t = std::chrono::steady_clock;
    using completion_provider_t = std::function<CompletionResult(CompletionContext)>;
    using interrupt_callback_t = std::function<void()>;
    using line_callback_t = std::function<void(std::string_view)>;
public:
    LCF_CONSOLE_API ~Console() noexcept;
    Console() noexcept = default;
    Console(const Console &) = delete;
    LCF_CONSOLE_API Console(Console &&) noexcept;
    Console & operator=(const Console &) = delete;
    LCF_CONSOLE_API Console & operator=(Console &&) noexcept;
    [[nodiscard]] explicit operator bool() const noexcept { return m_impl_up != nullptr; }
public:
    LCF_CONSOLE_API void write(StreamKind stream_kind, std::string_view utf8_ansi) noexcept;
    LCF_CONSOLE_API void writeLine(StreamKind stream_kind, std::string_view utf8_ansi) noexcept;
    LCF_CONSOLE_API void clear(ConsoleClearFlags clear_flags) noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::error_code attachStandardStreams(StandardStreamFlags standard_stream_flags) noexcept;
    LCF_CONSOLE_API void detachStandardStreams() noexcept;
    [[nodiscard]] LCF_CONSOLE_API StandardStreamFlags getAttachedStandardStreams() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API ConsoleFlags getFlags() const noexcept;
    LCF_CONSOLE_API void addFlags(ConsoleFlags flags) noexcept;
    LCF_CONSOLE_API void removeFlags(ConsoleFlags flags) noexcept;
    LCF_CONSOLE_API bool drainReadyIo() noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::error_code wait() noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::error_code waitUntil(clock_t::time_point deadline) noexcept;
    [[nodiscard]] LCF_CONSOLE_API bool canWait() const noexcept;
    LCF_CONSOLE_API void wake() noexcept;
    LCF_CONSOLE_API void requestStop() noexcept;
    [[nodiscard]] LCF_CONSOLE_API bool isStopRequested() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::error_code submitLine(std::string_view utf8_line) noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::optional<std::string> tryPopSubmittedLine();
    [[nodiscard]] LCF_CONSOLE_API std::error_code writeStdinBytes(std::string_view utf8_bytes) noexcept;
    LCF_CONSOLE_API void feedText(std::string_view utf8_text) noexcept;
    LCF_CONSOLE_API void applyAction(EditAction action) noexcept;
    LCF_CONSOLE_API void setInputText(std::string_view utf8_text) noexcept;
    LCF_CONSOLE_API void setInputCursor(std::size_t cursor_byte_offset) noexcept;
    LCF_CONSOLE_API void replaceInputRange(std::size_t begin_byte, std::size_t end_byte, std::string_view replacement) noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::error_code setInputPrompt(std::string_view utf8_prompt) noexcept;
    LCF_CONSOLE_API void pushHistory(std::string_view utf8_line) noexcept;
    template <typename Visitor>
    requires std::invocable<Visitor &, std::string_view>
    void forEachHistory(Visitor && visitor) const noexcept
    {
        this->visitHistory(std::addressof(visitor), [](void * context_p, std::string_view entry) noexcept -> bool {
            try {
                auto & fn = *static_cast<std::remove_reference_t<Visitor> *>(context_p);
                if constexpr (std::convertible_to<std::invoke_result_t<Visitor &, std::string_view>, bool>) {
                    return static_cast<bool>(std::invoke(fn, entry));
                } else {
                    std::invoke(fn, entry);
                    return true;
                }
            } catch (...) {
                return false;
            }
        });
    }
    LCF_CONSOLE_API void setWakeTarget(WakeTargetKind wake_target_kind, AnyWakeableRef wake_target) noexcept;
    LCF_CONSOLE_API void setCompletionProvider(completion_provider_t provider) noexcept;
    [[nodiscard]] LCF_CONSOLE_API CompletionResult queryCompletions() const noexcept;
    LCF_CONSOLE_API void setInterruptCallback(interrupt_callback_t callback) noexcept;
    LCF_CONSOLE_API void triggerInterrupt() noexcept;
    LCF_CONSOLE_API void setLineCallback(line_callback_t callback) noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::uint64_t getRevision() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API ConsoleSnapshot getSnapshot() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API InputState copyInputState() const;
    [[nodiscard]] LCF_CONSOLE_API ReadBufferCapacity getReadBufferCapacity() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::expected<bool, std::error_code> readLines(ReadBuffer & target) const noexcept;
private:
    struct ImplDeleter { LCF_CONSOLE_API void operator()(details::ConsoleImpl * impl_p) const noexcept; };
    using history_visitor_fn_t = bool(*)(void *, std::string_view) noexcept;
private:
    [[nodiscard]] details::ConsoleImpl & getImpl() const noexcept;
    LCF_CONSOLE_API void visitHistory(void * context_p, history_visitor_fn_t visitor_fn) const noexcept;
private:
    std::unique_ptr<details::ConsoleImpl, ImplDeleter> m_impl_up {};
};

[[nodiscard]] LCF_CONSOLE_API std::expected<Console, std::error_code> make_console(const ConsoleOptions & options = {}) noexcept;

} // namespace lcf::console
