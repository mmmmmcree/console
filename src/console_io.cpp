#include "internal/ConsoleImpl.h"

namespace lcf::console {

namespace {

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

std::error_code Console::attachStandardStreams(ConsoleFlags streams) noexcept
{
    if (not m_impl_up or not m_impl_up->m_redirector) { return make_error_code(errc::invalid_argument); }
    const ConsoleFlags target_streams = streams & ConsoleFlags::eRedirectAllStandardStreams;
    if (target_streams == ConsoleFlags::eNone) { return make_error_code(errc::invalid_argument); }
    const ConsoleFlags io_flags = target_streams
        | (m_impl_up->m_flags & (ConsoleFlags::eMirrorOriginalStreams | ConsoleFlags::eForwardOriginalStdin));
    const details::IoRedirectCallbacks cbs {
        .m_context_p = static_cast<details::ConsoleState *>(m_impl_up.get()),
        .m_on_output = &on_redirected_output,
        .m_on_parent_stdin = &on_parent_stdin_line,
    };
    return m_impl_up->m_redirector->attach(io_flags, cbs);
}

void Console::detachStandardStreams() noexcept
{
    if (m_impl_up and m_impl_up->m_redirector) { m_impl_up->m_redirector->detach(); }
}

bool Console::isStandardStreamsAttached() const noexcept
{
    return m_impl_up and m_impl_up->m_redirector and m_impl_up->m_redirector->isAttached();
}

void Console::setMirrorOriginalStreams(bool enabled) noexcept
{
    if (not m_impl_up) { return; }
    if (enabled) { m_impl_up->m_flags |= ConsoleFlags::eMirrorOriginalStreams; }
    else { m_impl_up->m_flags &= ~ConsoleFlags::eMirrorOriginalStreams; }
    if (m_impl_up->m_redirector) { m_impl_up->m_redirector->setMirrorToOriginal(enabled); }
}

bool Console::isMirroringOriginalStreams() const noexcept
{
    return m_impl_up and has_flags(m_impl_up->m_flags, ConsoleFlags::eMirrorOriginalStreams);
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
