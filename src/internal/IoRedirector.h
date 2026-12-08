#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include <chrono>
#include <memory>
#include <string_view>
#include <system_error>
#include <utility>

namespace lcf::console::details {

static_assert(std::to_underlying(StreamKind::eStdout) == 0u and std::to_underlying(StreamKind::eStderr) == 1u);
static_assert(std::to_underlying(ConsoleFlags::eRedirectStdout) == (1u << 0u));
static_assert(std::to_underlying(ConsoleFlags::eRedirectStderr) == (1u << 1u));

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
    virtual std::error_code attach(ConsoleFlags flags, IoRedirectCallbacks callbacks) noexcept = 0;
    virtual void detach() noexcept = 0;
    virtual bool isAttached() const noexcept = 0;
    virtual void setMirrorToOriginal(bool enabled) noexcept = 0;
    virtual bool isMirroringOriginal() const noexcept = 0;
    virtual std::error_code writeStdin(std::string_view utf8_bytes) noexcept = 0;

    virtual bool pollOne() noexcept = 0;
    virtual bool hasPending() const noexcept = 0;
    virtual std::error_code waitUntil(clock_t::time_point deadline) noexcept = 0;
    virtual void wake() noexcept = 0;
    virtual bool consumeWakeFlag() noexcept = 0;
};

} // namespace lcf::console::details
