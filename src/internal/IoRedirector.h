#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>
#include <console/utils/enum_flags.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <string_view>
#include <system_error>
#include <utility>

namespace lcf::console::details {

static_assert(std::to_underlying(StreamKind::eStdout) == 0u and std::to_underlying(StreamKind::eStderr) == 1u);

enum class RedirectMask : std::uint8_t
{
    eNone = 0u,
    eStdout = 1u << std::to_underlying(StreamKind::eStdout),
    eStderr = 1u << std::to_underlying(StreamKind::eStderr),
    eStdin = 1u << 2u,
    eMirrorOriginal = 1u << 3u,
    eForwardParentStdin = 1u << 4u,
};

struct IoRedirectCallbacks
{
    void * m_context_p = nullptr;
    void(*m_on_output)(void *, StreamKind, std::string_view) noexcept = nullptr;
    void(*m_on_parent_stdin)(void *, std::string_view) noexcept = nullptr;
};

// Zero-thread externally driven OS stream redirector and wakeup primitive.
class IoRedirector
{
public:
    using clock_t = std::chrono::steady_clock;
public:
    static std::unique_ptr<IoRedirector> create();
public:
    virtual ~IoRedirector() noexcept = default;
    virtual std::error_code attach(RedirectMask mask, IoRedirectCallbacks callbacks) noexcept = 0;
    virtual void detach() noexcept = 0;
    virtual bool isAttached() const noexcept = 0;
    virtual void setMirrorToOriginal(bool enabled) noexcept = 0;
    virtual bool mirrorsToOriginal() const noexcept = 0;
    virtual std::error_code writeStdin(std::string_view utf8_bytes) noexcept = 0;

    virtual bool pollOne() noexcept = 0;
    virtual bool hasPending() const noexcept = 0;
    virtual std::error_code waitUntil(clock_t::time_point deadline) noexcept = 0;
    virtual void wake() noexcept = 0;
    virtual bool consumeWakeFlag() noexcept = 0;
};

} // namespace lcf::console::details

namespace lcf::console {

template <>
inline constexpr bool is_enum_flags_v<details::RedirectMask> = true;

} // namespace lcf::console
