#include "internal/IoRedirector.h"

#include "platform/io_redirect_common.h"

#include <console/error.h>
#include <console/utils/enum_flags.h>

#include <mutex>

namespace lcf::console::details {

std::error_code IoRedirector::attach(StandardStreamFlags standard_stream_flags, IoRedirectCallbacks callbacks) noexcept
{
    if (this->isAttached()) { return make_error_code(errc::already_attached); }
    m_callbacks = callbacks;
    flush_standard_output_streams();
    auto attached = StandardStreamFlags::eNone;
    std::error_code ec;
    for (const OutputChannelSpec & spec : k_output_channel_specs) {
        if (not has_flags(standard_stream_flags, spec.m_stream_flag)) { continue; }
        ec = m_backend.attachOutput(spec.m_index);
        if (ec) { break; }
        attached |= spec.m_stream_flag;
    }
    if (not ec and has_flags(standard_stream_flags, StandardStreamFlags::eStdin)) {
        std::scoped_lock lock {m_stdin_mutex};
        ec = m_backend.attachStdin();
    }
    if (ec) { m_backend.detach(attached, m_stdin_mutex, m_callbacks, this->getFlags()); }
    else { m_active_stream_flags.store(standard_stream_flags); }
    return ec;
}

void IoRedirector::detach() noexcept
{
    const auto active_stream_flags = m_active_stream_flags.exchange(StandardStreamFlags::eNone);
    if (active_stream_flags == StandardStreamFlags::eNone) { return; }
    flush_standard_output_streams();
    m_backend.detach(active_stream_flags, m_stdin_mutex, m_callbacks, this->getFlags());
    this->wake();
}

std::error_code IoRedirector::writeStdin(std::string_view utf8_bytes, bool append_newline) noexcept
{
    if (utf8_bytes.empty() and not append_newline) { return {}; }
    std::scoped_lock lock {m_stdin_mutex};
    if (not utf8_bytes.empty()) {
        if (const auto ec = m_backend.writeStdin(utf8_bytes)) { return ec; }
    }
    if (not append_newline) { return {}; }
    return m_backend.writeStdin("\n");
}

bool IoRedirector::drainReadyIo() noexcept
{
    m_backend.resetWake();
    m_wake_pending.store(false);
    bool processed = false;
    while (m_backend.readReadyIo(m_callbacks, this->getFlags())) { processed = true; }
    return processed;
}

bool IoRedirector::hasPendingIo() const noexcept { return m_backend.hasPendingIo(this->getFlags()); }
bool IoRedirector::canWait() const noexcept { return not m_wake_pending.load() and not this->hasPendingIo(); }
std::error_code IoRedirector::wait() noexcept { return this->waitImpl(std::nullopt); }
std::error_code IoRedirector::waitUntil(clock_t::time_point deadline) noexcept { return this->waitImpl(deadline); }

std::error_code IoRedirector::waitImpl(std::optional<clock_t::time_point> deadline) noexcept
{
    m_backend.resetWake();
    if (m_wake_pending.exchange(false) or this->hasPendingIo()) { return {}; }
    const auto wait_result = m_backend.wait(deadline, this->getFlags());
    if (not wait_result) { return wait_result.error(); }
    if (*wait_result) {
        m_backend.resetWake();
        m_wake_pending.store(false);
    }
    return {};
}

void IoRedirector::wake() noexcept
{
    m_wake_pending.store(true);
    m_backend.signalWake();
}

} // namespace lcf::console::details
