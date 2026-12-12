// Included after the platform-specific IoRedirector::Backend definition.
IoRedirector::IoRedirector() : m_backend_up(std::make_unique<Backend>()) {}

IoRedirector::~IoRedirector() noexcept
{
    this->detach();
}

std::error_code IoRedirector::attach(StandardStreamFlags streams, ConsoleFlags behavior_flags, IoRedirectCallbacks callbacks) noexcept
{
    if (this->isAttached()) { return make_error_code(errc::already_attached); }
    m_callbacks = std::move(callbacks);
    m_state.fetch_and(static_cast<std::uint8_t>(~std::to_underlying(IoStateFlags::eBehaviorMask)), std::memory_order_acq_rel);
    this->addFlags(behavior_flags);
    flush_standard_output_streams();

    for (const OutputChannelSpec & spec : k_output_channel_specs) {
        if (not has_flags(streams, spec.m_stream_flag)) { continue; }
        if (const std::error_code ec = m_backend_up->attachOutput(spec.m_index)) {
            this->detach();
            return ec;
        }
        m_active_streams |= spec.m_stream_flag;
    }

    if (has_flags(streams, StandardStreamFlags::eStdin)) {
        if (const std::error_code ec = m_backend_up->attachStdin()) {
            this->detach();
            return ec;
        }
        m_active_streams |= StandardStreamFlags::eStdin;
    }

    m_state.fetch_or(std::to_underlying(IoStateFlags::eAttached), std::memory_order_acq_rel);
    return {};
}

void IoRedirector::detach() noexcept
{
    constexpr std::uint8_t k_attached_bit = std::to_underlying(IoStateFlags::eAttached);
    const std::uint8_t prev = m_state.fetch_and(static_cast<std::uint8_t>(~k_attached_bit), std::memory_order_acq_rel);
    if ((prev & k_attached_bit) == 0u and m_active_streams == StandardStreamFlags::eNone) { return; }
    const StandardStreamFlags active = std::exchange(m_active_streams, StandardStreamFlags::eNone);
    m_backend_up->detach(active, m_stdin_mutex, m_callbacks, static_cast<IoStateFlags>(prev));
    this->wake();
}

std::error_code IoRedirector::writeStdin(std::string_view utf8_bytes) noexcept
{
    if (utf8_bytes.empty()) { return {}; }
    std::scoped_lock lock {m_stdin_mutex};
    return m_backend_up->writeStdin(utf8_bytes);
}

bool IoRedirector::drainReadyIo() noexcept
{
    m_backend_up->resetWake();
    m_state.fetch_and(static_cast<std::uint8_t>(~std::to_underlying(IoStateFlags::eWakePending)), std::memory_order_acq_rel);
    bool processed = false;
    while (true) {
        const auto state = static_cast<IoStateFlags>(m_state.load(std::memory_order_acquire));
        if (not m_backend_up->readReadyIo(m_callbacks, state)) { break; }
        processed = true;
    }
    return processed;
}

bool IoRedirector::hasPendingIo() const noexcept
{
    const auto state = static_cast<IoStateFlags>(m_state.load(std::memory_order_acquire));
    return m_backend_up->hasPendingIo(state);
}

bool IoRedirector::canWait() const noexcept
{
    const auto state = static_cast<IoStateFlags>(m_state.load(std::memory_order_acquire));
    return not has_flags(state, IoStateFlags::eWakePending) and not m_backend_up->hasPendingIo(state);
}

std::error_code IoRedirector::waitUntil(clock_t::time_point deadline) noexcept
{
    constexpr std::uint8_t k_wake_bit = std::to_underlying(IoStateFlags::eWakePending);
    m_backend_up->resetWake();
    const std::uint8_t prev = m_state.fetch_and(static_cast<std::uint8_t>(~k_wake_bit), std::memory_order_acq_rel);
    const auto state = static_cast<IoStateFlags>(prev & ~k_wake_bit);
    if ((prev & k_wake_bit) != 0u or m_backend_up->hasPendingIo(state)) { return {}; }
    const auto wait_result = m_backend_up->waitUntil(deadline, state);
    if (not wait_result) { return wait_result.error(); }
    if (*wait_result) {
        m_backend_up->resetWake();
        m_state.fetch_and(static_cast<std::uint8_t>(~k_wake_bit), std::memory_order_acq_rel);
    }
    return {};
}

void IoRedirector::wake() noexcept
{
    m_state.fetch_or(std::to_underlying(IoStateFlags::eWakePending), std::memory_order_acq_rel);
    m_backend_up->signalWake();
}
