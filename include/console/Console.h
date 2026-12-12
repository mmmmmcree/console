#pragma once

#include <console/config/defaults.h>
#include <console/config/macros.h>
#include <console/declarations/enums.h>
#include <console/declarations/structs.h>
#include <console/error.h>
#include <console/export.h>
#include <console/options.h>
#include <console/ReadBuffer.h>
#include <console/utils/AnyWakeableRef.h>
#include <console/utils/color.h>
#include <console/utils/enum_flags.h>
#include <console/utils/storage.h>

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

LCF_CONSOLE_EXPORT
namespace lcf::console {

// Zero-thread externally driven console core.
// When standard streams are attached, drive drainReadyIo()/waitUntil() from a dedicated
// host thread or event loop distinct from heavy stdout/stderr writers so OS pipe buffers stay drained.
class Console
{
public:
    using clock_t = std::chrono::steady_clock;
    using completion_callback_t = std::function<std::optional<std::string>(std::string_view)>;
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
    LCF_CONSOLE_API void write(std::string_view utf8_ansi, StreamKind stream_kind = StreamKind::eStdout) noexcept;
    LCF_CONSOLE_API void writeLine(std::string_view utf8_ansi, StreamKind stream_kind = StreamKind::eStdout) noexcept;
    LCF_CONSOLE_API void clear(ConsoleClearFlags clear_flags = ConsoleClearFlags::eOutput) noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::error_code attachStandardStreams(StandardStreamFlags standard_stream_flags = StandardStreamFlags::eAll) noexcept;
    LCF_CONSOLE_API void detachStandardStreams() noexcept;
    [[nodiscard]] LCF_CONSOLE_API StandardStreamFlags getAttachedStandardStreams() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API bool hasAttachedStandardStreams() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API ConsoleFlags getFlags() const noexcept;
    LCF_CONSOLE_API void addFlags(ConsoleFlags flags) noexcept;
    LCF_CONSOLE_API void removeFlags(ConsoleFlags flags) noexcept;
    LCF_CONSOLE_API bool drainReadyIo() noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::error_code waitUntil(clock_t::time_point deadline = clock_t::time_point::max()) noexcept;
    [[nodiscard]] LCF_CONSOLE_API bool canWait() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API bool hasPendingIo() const noexcept;
    LCF_CONSOLE_API void wake() noexcept;
    LCF_CONSOLE_API void requestStop() noexcept;
    [[nodiscard]] LCF_CONSOLE_API bool isStopRequested() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::error_code submitLine(std::string_view utf8_line) noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::optional<std::string> tryPopSubmittedLine();
    [[nodiscard]] LCF_CONSOLE_API std::error_code writeStdinBytes(std::string_view utf8_bytes) noexcept;
    LCF_CONSOLE_API void feedText(std::string_view utf8_text) noexcept;
    LCF_CONSOLE_API void feedKey(EditKey edit_key) noexcept;
    LCF_CONSOLE_API void setInputText(std::string_view utf8_text) noexcept;
    LCF_CONSOLE_API void setWakeTarget(WakeTargetKind wake_target_kind, AnyWakeableRef wake_target) noexcept;
    template <WakeTargetKind wake_target_kind>
    void setWakeTarget(AnyWakeableRef wake_target) noexcept { this->setWakeTarget(wake_target_kind, wake_target); }
    LCF_CONSOLE_API void setCompletionCallback(completion_callback_t callback) noexcept;
    LCF_CONSOLE_API void setLineCallback(line_callback_t callback) noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::uint64_t getRevision() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API ConsoleSnapshot getSnapshot() const noexcept;
    [[nodiscard]] LCF_CONSOLE_API std::optional<std::string> copyLineText(std::size_t index) const;
    [[nodiscard]] LCF_CONSOLE_API InputState copyInputState() const;
    [[nodiscard]] LCF_CONSOLE_API ReadBuffer readLines(std::pmr::memory_resource & resource = *std::pmr::get_default_resource()) const;
private:
    friend bool ReadBuffer::sync(const Console &);
    friend LCF_CONSOLE_API std::expected<Console, std::error_code> make_console(const ConsoleOptions &) noexcept;
    struct ImplDeleter { LCF_CONSOLE_API void operator()(details::ConsoleImpl * impl_p) const noexcept; };
private:
    [[nodiscard]] details::ConsoleImpl & getImpl() const noexcept;
    bool syncReadBuffer(ReadBuffer & target) const;
private:
    std::unique_ptr<details::ConsoleImpl, ImplDeleter> m_impl_up {};
};

[[nodiscard]] LCF_CONSOLE_API std::expected<Console, std::error_code> make_console(const ConsoleOptions & options = {}) noexcept;
[[nodiscard]] LCF_CONSOLE_API StorageRequirements get_storage_requirements(const ConsoleOptions & options) noexcept;

template <typename Target>
requires std::same_as<Target, Console> or std::same_as<Target, ReadBuffer>
[[nodiscard]] StorageRequirements get_storage_requirements(const ConsoleOptions & options) noexcept
{
    if constexpr (std::same_as<Target, Console>) { return get_storage_requirements(options); }
    else {
        return details::container_overhead(3u) + storage_requirements_for<char>(options.getTextBufferBytes()) +
            storage_requirements_for<StyledRun>(options.getMaxRuns()) +
            storage_requirements_for<StyledLine>(options.getMaxLines());
    }
}

[[nodiscard]] LCF_CONSOLE_API int version() noexcept;

} // namespace lcf::console
