#pragma once

#include <console/config/defaults.h>
#include <console/config/macros.h>
#include <console/declarations/concepts.h>
#include <console/declarations/enums.h>
#include <console/declarations/structs.h>
#include <console/error.h>
#include <console/export.h>
#include <console/options.h>
#include <console/ReadBuffer.h>
#include <console/utils/AnyWakeableRef.h>
#include <console/utils/enum_flags.h>

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

LCF_CONSOLE_EXPORT
namespace lcf::console {

namespace details {
struct ConsoleImpl;
} // namespace details

// Zero-thread externally driven console core.
// When standard streams are attached, drive driveOne()/pump()/waitUntil() from a dedicated
// host thread or event loop distinct from heavy stdout/stderr writers so OS pipe buffers stay drained.
class Console
{
public:
    using clock_t = std::chrono::steady_clock;
    using completion_callback_t = std::function<std::string(std::string_view)>;
    using line_callback_t = std::function<void(std::string_view)>;
public:
    LCF_CONSOLE_API static StorageRequirements get_storage_requirements(const ConsoleOptions & options) noexcept;
    LCF_CONSOLE_API static std::expected<Console, std::error_code> create(const ConsoleOptions & options = {}) noexcept;
public:
    LCF_CONSOLE_API ~Console() noexcept;
    Console() noexcept = default;
    Console(const Console &) = delete;
    LCF_CONSOLE_API Console(Console &&) noexcept;
    Console & operator=(const Console &) = delete;
    LCF_CONSOLE_API Console & operator=(Console &&) noexcept;
    explicit operator bool() const noexcept { return m_impl_up != nullptr; }
public:
    LCF_CONSOLE_API void write(std::string_view utf8_ansi, StreamKind stream = StreamKind::eStdout) noexcept;
    LCF_CONSOLE_API void writeLine(std::string_view utf8_ansi, StreamKind stream = StreamKind::eStdout) noexcept;
    LCF_CONSOLE_API void clear(ConsoleClearFlags targets = ConsoleClearFlags::eOutput) noexcept;
    LCF_CONSOLE_API std::error_code attachStandardStreams(ConsoleFlags streams = ConsoleFlags::eRedirectAllStandardStreams) noexcept;
    LCF_CONSOLE_API void detachStandardStreams() noexcept;
    LCF_CONSOLE_API bool isStandardStreamsAttached() const noexcept;
    LCF_CONSOLE_API ConsoleFlags getFlags() const noexcept;
    LCF_CONSOLE_API void addFlags(ConsoleFlags flags) noexcept;
    LCF_CONSOLE_API void removeFlags(ConsoleFlags flags) noexcept;
    LCF_CONSOLE_API StepReport driveOne() noexcept;
    LCF_CONSOLE_API StepReport pump(std::size_t max_count = 0) noexcept;
    LCF_CONSOLE_API std::error_code waitUntil(clock_t::time_point deadline = clock_t::time_point::max()) noexcept;
    LCF_CONSOLE_API bool canWait() const noexcept;
    LCF_CONSOLE_API bool hasPending() const noexcept;
    LCF_CONSOLE_API void wake() noexcept;
    LCF_CONSOLE_API void requestStop() noexcept;
    LCF_CONSOLE_API bool isStopRequested() const noexcept;
    LCF_CONSOLE_API std::error_code submitLine(std::string_view utf8_line) noexcept;
    LCF_CONSOLE_API bool tryPopSubmittedLine(std::string & out) noexcept;
    LCF_CONSOLE_API std::error_code writeStdinBytes(std::string_view utf8_bytes) noexcept;
    LCF_CONSOLE_API void feedText(std::string_view utf8_text) noexcept;
    LCF_CONSOLE_API void feedKey(EditKey key) noexcept;
    LCF_CONSOLE_API void setInputText(std::string_view utf8_text) noexcept;
    LCF_CONSOLE_API void setWakeTarget(WakeTargetKind kind, AnyWakeableRef wake_target) noexcept;
    template <wakeable_c Target>
    requires (not std::same_as<std::remove_cv_t<Target>, AnyWakeableRef>) and (not std::is_const_v<Target>)
    void setWakeTarget(WakeTargetKind kind, Target & wake_target) noexcept { this->setWakeTarget(kind, AnyWakeableRef {wake_target}); }
    template <WakeTargetKind kind>
    void setWakeTarget(AnyWakeableRef wake_target) noexcept { this->setWakeTarget(kind, wake_target); }
    template <WakeTargetKind kind, wakeable_c Target>
    requires (not std::same_as<std::remove_cv_t<Target>, AnyWakeableRef>) and (not std::is_const_v<Target>)
    void setWakeTarget(Target & wake_target) noexcept { this->setWakeTarget(kind, AnyWakeableRef {wake_target}); }
    LCF_CONSOLE_API void setCompletionCallback(completion_callback_t callback) noexcept;
    LCF_CONSOLE_API void setLineCallback(line_callback_t callback) noexcept;
    LCF_CONSOLE_API std::uint64_t getRevision() const noexcept;
    LCF_CONSOLE_API ConsoleSnapshot getSnapshot() const noexcept;
    LCF_CONSOLE_API std::string copyLineText(std::size_t index) const;
    LCF_CONSOLE_API InputState copyInputState() const;
    LCF_CONSOLE_API ReadBuffer readLines(std::pmr::memory_resource & resource = *std::pmr::get_default_resource()) const;
private:
    friend bool ReadBuffer::sync(const Console &);
    struct ImplDeleter { LCF_CONSOLE_API void operator()(details::ConsoleImpl * impl_p) const noexcept; };
private:
    explicit Console(std::unique_ptr<details::ConsoleImpl, ImplDeleter> impl_up) noexcept;
private:
    std::unique_ptr<details::ConsoleImpl, ImplDeleter> m_impl_up {};
};

LCF_CONSOLE_API int version() noexcept;

} // namespace lcf::console
