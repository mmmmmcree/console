#include "internal/ConsoleImpl.h"

#include <utility>

namespace lcf::console {

namespace {

constexpr details::RedirectMask build_redirect_mask(
    bool redirect_stdin, bool redirect_stdout, bool redirect_stderr,
    bool mirror_original, bool forward_parent_stdin) noexcept
{
    static_assert(std::to_underlying(details::RedirectMask::eStdout) == (1u << 0u));
    static_assert(std::to_underlying(details::RedirectMask::eStderr) == (1u << 1u));
    static_assert(std::to_underlying(details::RedirectMask::eStdin) == (1u << 2u));
    static_assert(std::to_underlying(details::RedirectMask::eMirrorOriginal) == (1u << 3u));
    static_assert(std::to_underlying(details::RedirectMask::eForwardParentStdin) == (1u << 4u));
    const auto bits = static_cast<std::uint8_t>(
        (static_cast<unsigned>(redirect_stdout) << 0u) |
        (static_cast<unsigned>(redirect_stderr) << 1u) |
        (static_cast<unsigned>(redirect_stdin) << 2u) |
        (static_cast<unsigned>(mirror_original) << 3u) |
        (static_cast<unsigned>(forward_parent_stdin) << 4u));
    return static_cast<details::RedirectMask>(bits);
}

void on_redirected_output(void * ctx, StreamKind stream, std::string_view chunk) noexcept
{
    auto * state_p = static_cast<details::ConsoleState *>(ctx);
    {
        std::scoped_lock lock {state_p->m_mutex};
        details::write_unlocked(*state_p, chunk, stream);
    }
    details::notify_wake_target(state_p->m_callback_mutex, state_p->m_wake_target);
}

void on_parent_stdin_line(void * ctx, std::string_view line) noexcept
{
    auto * state_p = static_cast<details::ConsoleState *>(ctx);
    (void)details::submit_line_internal(*state_p, line, true);
}

} // namespace

std::error_code Console::attachStandardStreams(bool redirect_stdin, bool redirect_stdout, bool redirect_stderr) noexcept
{
    if (not m_impl_up or not m_impl_up->m_redirector) { return make_error_code(errc::invalid_argument); }
    if (not redirect_stdin and not redirect_stdout and not redirect_stderr) { return make_error_code(errc::invalid_argument); }
    const details::RedirectMask mask = build_redirect_mask(
        redirect_stdin, redirect_stdout, redirect_stderr,
        m_impl_up->m_mirror_to_original_streams,
        m_impl_up->m_forward_original_stdin);
    const details::IoRedirectCallbacks cbs {
        .m_context_p = static_cast<details::ConsoleState *>(m_impl_up.get()),
        .m_on_output = &on_redirected_output,
        .m_on_parent_stdin = &on_parent_stdin_line,
    };
    return m_impl_up->m_redirector->attach(mask, cbs);
}

void Console::detachStandardStreams() noexcept
{
    if (m_impl_up and m_impl_up->m_redirector) { m_impl_up->m_redirector->detach(); }
}

bool Console::isStandardStreamsAttached() const noexcept
{
    return m_impl_up and m_impl_up->m_redirector and m_impl_up->m_redirector->isAttached();
}

void Console::setMirrorToOriginalStreams(bool enabled) noexcept
{
    if (not m_impl_up) { return; }
    m_impl_up->m_mirror_to_original_streams = enabled;
    if (m_impl_up->m_redirector) { m_impl_up->m_redirector->setMirrorToOriginal(enabled); }
}

bool Console::mirrorsToOriginalStreams() const noexcept
{
    return m_impl_up and m_impl_up->m_mirror_to_original_streams;
}

StepReport Console::driveOne() noexcept
{
    return this->pump(1u);
}

StepReport Console::pump(std::size_t max_count) noexcept
{
    if (not m_impl_up or not m_impl_up->m_redirector) { return StepReport::make_from_idle(); }
    std::uint64_t processed = 0;
    while (max_count == 0u or processed < max_count) {
        if (not m_impl_up->m_redirector->pollOne()) { break; }
        ++processed;
    }
    if (processed > 0u) { return StepReport::make_from_succeeded(processed); }
    (void)m_impl_up->m_redirector->consumeWakeFlag();
    if (m_impl_up->m_stop_requested.load(std::memory_order_acquire)) { return StepReport::make_from_stopped(); }
    return StepReport::make_from_idle();
}

std::error_code Console::waitUntil(clock_t::time_point deadline) noexcept
{
    if (not m_impl_up or not m_impl_up->m_redirector) { return {}; }
    if (m_impl_up->m_stop_requested.load(std::memory_order_acquire)) { return {}; }
    return m_impl_up->m_redirector->waitUntil(deadline);
}

bool Console::canWait() const noexcept
{
    if (not m_impl_up or not m_impl_up->m_redirector) { return false; }
    if (m_impl_up->m_stop_requested.load(std::memory_order_acquire)) { return false; }
    return not m_impl_up->m_redirector->hasPending();
}

bool Console::hasPending() const noexcept
{
    return m_impl_up and m_impl_up->m_redirector and m_impl_up->m_redirector->hasPending();
}

void Console::wake() noexcept
{
    if (m_impl_up and m_impl_up->m_redirector) { m_impl_up->m_redirector->wake(); }
}

void Console::requestStop() noexcept
{
    if (not m_impl_up) { return; }
    m_impl_up->m_stop_requested.store(true, std::memory_order_release);
    this->wake();
}

bool Console::isStopRequested() const noexcept
{
    return m_impl_up and m_impl_up->m_stop_requested.load(std::memory_order_acquire);
}

} // namespace lcf::console
