#pragma once

#include <console/declarations/enums.h>
#include <console/utils/enum_flags.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <system_error>
#include <utility>

namespace lcf::console::details {

enum class IoStateFlags : std::uint8_t
{
    eNone = 0x0u,
    eMirrorOriginalStreams = std::to_underlying(ConsoleFlags::eMirrorOriginalStreams),
    eForwardOriginalStdin = std::to_underlying(ConsoleFlags::eForwardOriginalStdin),
    eBehaviorMask = eMirrorOriginalStreams | eForwardOriginalStdin,
    eAttached = 0x1u << 2,
    eWakePending = 0x1u << 3,
};

} // namespace lcf::console::details

namespace lcf::console {

template <>
inline constexpr bool is_enum_flags_v<details::IoStateFlags> = true;

} // namespace lcf::console

namespace lcf::console::details {

struct IoRedirectCallbacks
{
    void emitOutput(StreamKind stream_kind, std::string_view chunk) const noexcept
    { if (m_on_output) { m_on_output(stream_kind, chunk); } }

    void emitOriginalStdin(std::string_view line) const noexcept
    { if (m_on_original_stdin) { m_on_original_stdin(line); } }

    std::move_only_function<void(StreamKind, std::string_view) const noexcept> m_on_output {};
    std::move_only_function<void(std::string_view) const noexcept> m_on_original_stdin {};
};

// Zero-thread externally driven OS stream redirector and wakeup primitive.
// Implemented per platform without virtual dispatch via encapsulated Backend.
class IoRedirector
{
public:
    using clock_t = std::chrono::steady_clock;
public:
    IoRedirector();
    ~IoRedirector() noexcept;
    IoRedirector(const IoRedirector &) = delete;
    IoRedirector & operator=(const IoRedirector &) = delete;
public:
    [[nodiscard]] std::error_code attach(StandardStreamFlags streams, ConsoleFlags behavior_flags, IoRedirectCallbacks callbacks) noexcept;
    void detach() noexcept;
    [[nodiscard]] bool isAttached() const noexcept
    { return has_flags(static_cast<IoStateFlags>(m_state.load(std::memory_order_acquire)), IoStateFlags::eAttached); }
    void addFlags(ConsoleFlags flags) noexcept
    { m_state.fetch_or(static_cast<std::uint8_t>(std::to_underlying(flags) & std::to_underlying(IoStateFlags::eBehaviorMask)), std::memory_order_acq_rel); }
    void removeFlags(ConsoleFlags flags) noexcept
    { m_state.fetch_and(static_cast<std::uint8_t>(~(std::to_underlying(flags) & std::to_underlying(IoStateFlags::eBehaviorMask))), std::memory_order_acq_rel); }
    [[nodiscard]] std::error_code writeStdin(std::string_view utf8_bytes) noexcept;
    bool drainReadyIo() noexcept;
    [[nodiscard]] bool hasPendingIo() const noexcept;
    [[nodiscard]] bool canWait() const noexcept;
    [[nodiscard]] std::error_code waitUntil(clock_t::time_point deadline) noexcept;
    void wake() noexcept;
private:
    class Backend;
private:
    IoRedirectCallbacks m_callbacks {};
    std::atomic<std::uint8_t> m_state {0u};
    StandardStreamFlags m_active_streams = StandardStreamFlags::eNone;
    std::mutex m_stdin_mutex {};
    std::unique_ptr<Backend> m_backend_up {};
};

} // namespace lcf::console::details
