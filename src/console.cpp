#include "internal/ConsoleImpl.h"

#include <new>
#include <utility>

namespace lcf::console {

namespace details {

ConsoleState::ConsoleState(std::pmr::memory_resource * resource_p, const ConsoleOptions & options) :
    m_resource_p(resource_p),
    m_buffer(resource_p, options.getMaxLines(), options.getMaxRuns(), options.getTextBufferBytes()),
    m_editor(resource_p, options.getMaxInputBytes(), options.getHistoryCapacity()),
    m_submitted(resource_p, options.getSubmittedQueueCapacity(), options.getMaxInputBytes()),
    m_prompt(options.getInputPrompt(), resource_p),
    m_echo_submitted_input(options.echoesSubmittedInput()),
    m_mirror_to_original_streams(options.mirrorsToOriginalStreams()),
    m_forward_original_stdin(options.forwardsOriginalStdin()),
    m_wake_target(options.getWakeTarget()),
    m_input_wake_target(options.getInputWakeTarget()),
    m_redirector(IoRedirector::create())
{}

void notify_wake_target(std::mutex & mtx, const AnyWakeableRef & target_member) noexcept
{
    AnyWakeableRef target {};
    {
        std::scoped_lock lock {mtx};
        target = target_member;
    }
    target.wake();
}

void write_unlocked(ConsoleState & state, std::string_view utf8_ansi, StreamKind stream) noexcept
{
    static_assert(std::to_underlying(StreamKind::eStdout) == 0u and std::to_underlying(StreamKind::eStderr) == 1u);
    const auto parser_idx = static_cast<std::size_t>(std::to_underlying(stream));
    if (parser_idx < state.m_parsers.size()) {
        state.m_parsers[parser_idx].feed(utf8_ansi, stream, state.m_buffer);
    } else {
        AnsiStreamParser transient {};
        transient.feed(utf8_ansi, stream, state.m_buffer);
    }
    state.m_revision.store(state.m_buffer.getRevision(), std::memory_order_release);
}

} // namespace details

void Console::ImplDeleter::operator()(Impl * impl_p) const noexcept
{
    if (not impl_p) { return; }
    if (impl_p->m_redirector) { impl_p->m_redirector->detach(); }
    std::pmr::memory_resource * resource_p = impl_p->m_resource_p;
    std::destroy_at(impl_p);
    resource_p->deallocate(impl_p, sizeof(Impl), alignof(Impl));
}

StorageRequirements ConsoleOptions::getStorageRequirements() const noexcept
{
    return Console::get_storage_requirements(*this);
}

StorageRequirements Console::get_storage_requirements(const ConsoleOptions & options) noexcept
{
    return StorageRequirements::for_type<Console::Impl>()
        + details::StyledLineBuffer::storage_requirements(options.getMaxLines(), options.getMaxRuns(), options.getTextBufferBytes())
        + details::LineEditor::storage_requirements(options.getMaxInputBytes(), options.getHistoryCapacity())
        + details::StringRing::storage_requirements(options.getSubmittedQueueCapacity(), options.getMaxInputBytes())
        + StorageRequirements::for_type<char>(options.getInputPrompt().size() + 32u);
}

std::expected<Console, std::error_code> Console::create(ConsoleOptions options) noexcept
{
    if (options.getMaxLines() == 0u or options.getMaxRuns() == 0u or options.getTextBufferBytes() == 0u or options.getMaxInputBytes() == 0u) {
        return std::unexpected(make_error_code(errc::invalid_argument));
    }
    std::pmr::memory_resource * resource_p = options.getMemoryResource();
    if (not resource_p) { resource_p = std::pmr::get_default_resource(); }

    Impl * raw_p = nullptr;
    try {
        void * mem = resource_p->allocate(sizeof(Impl), alignof(Impl));
        try {
            raw_p = ::new (mem) Impl {resource_p, options};
        } catch (...) {
            resource_p->deallocate(mem, sizeof(Impl), alignof(Impl));
            throw;
        }
    } catch (...) {
        return std::unexpected(make_error_code(errc::allocation_failed));
    }

    Console console {std::unique_ptr<Impl, ImplDeleter> {raw_p}};
    if (options.redirectsStdin() or options.redirectsStdout() or options.redirectsStderr()) {
        if (const auto ec = console.attachStandardStreams(options.redirectsStdin(), options.redirectsStdout(), options.redirectsStderr())) {
            return std::unexpected(ec);
        }
    }
    return console;
}

Console::Console(std::unique_ptr<Impl, ImplDeleter> impl_up) noexcept : m_impl_up(std::move(impl_up)) {}
Console::~Console() noexcept = default;
Console::Console(Console &&) noexcept = default;
Console & Console::operator=(Console &&) noexcept = default;

void Console::write(std::string_view utf8_ansi, StreamKind stream) noexcept
{
    if (not m_impl_up or utf8_ansi.empty()) { return; }
    {
        std::scoped_lock lock {m_impl_up->m_mutex};
        details::write_unlocked(*m_impl_up, utf8_ansi, stream);
    }
    details::notify_wake_target(m_impl_up->m_callback_mutex, m_impl_up->m_wake_target);
}

void Console::writeLine(std::string_view utf8_ansi, StreamKind stream) noexcept
{
    if (not m_impl_up) { return; }
    {
        std::scoped_lock lock {m_impl_up->m_mutex};
        if (not utf8_ansi.empty()) { details::write_unlocked(*m_impl_up, utf8_ansi, stream); }
        m_impl_up->m_buffer.newline(stream);
        m_impl_up->m_revision.store(m_impl_up->m_buffer.getRevision(), std::memory_order_release);
    }
    details::notify_wake_target(m_impl_up->m_callback_mutex, m_impl_up->m_wake_target);
}

void Console::clear() noexcept
{
    if (not m_impl_up) { return; }
    {
        std::scoped_lock lock {m_impl_up->m_mutex};
        m_impl_up->m_buffer.clear();
        m_impl_up->m_revision.store(m_impl_up->m_buffer.getRevision(), std::memory_order_release);
    }
    details::notify_wake_target(m_impl_up->m_callback_mutex, m_impl_up->m_wake_target);
}

void Console::setWakeTarget(AnyWakeableRef wake_target) noexcept
{
    if (not m_impl_up) { return; }
    std::scoped_lock lock {m_impl_up->m_callback_mutex};
    m_impl_up->m_wake_target = wake_target;
}

void Console::setInputWakeTarget(AnyWakeableRef wake_target) noexcept
{
    if (not m_impl_up) { return; }
    std::scoped_lock lock {m_impl_up->m_callback_mutex};
    m_impl_up->m_input_wake_target = wake_target;
}

void Console::setCompletionCallback(completion_callback_t callback) noexcept
{
    if (not m_impl_up) { return; }
    std::scoped_lock lock {m_impl_up->m_callback_mutex};
    m_impl_up->m_completion_callback = std::move(callback);
}

void Console::setLineCallback(line_callback_t callback) noexcept
{
    if (not m_impl_up) { return; }
    std::scoped_lock lock {m_impl_up->m_callback_mutex};
    m_impl_up->m_line_callback = std::move(callback);
}

std::uint64_t Console::getRevision() const noexcept
{
    return m_impl_up ? m_impl_up->m_revision.load(std::memory_order_acquire) : 0u;
}

std::size_t Console::getLineCount() const noexcept
{
    if (not m_impl_up) { return 0u; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    return m_impl_up->m_buffer.getLineCount();
}

std::uint64_t Console::getTotalLineCount() const noexcept
{
    if (not m_impl_up) { return 0u; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    return m_impl_up->m_buffer.getTotalLineCount();
}

std::string Console::copyLineText(std::size_t index) const
{
    if (not m_impl_up) { return {}; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    return m_impl_up->m_buffer.copyLineText(index);
}

void Console::visitLinesImpl(std::size_t start_index, std::size_t max_count, void * ctx, void(*fn)(void *, const StyledLine &)) const
{
    if (not m_impl_up) { return; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    m_impl_up->m_buffer.visitLines(start_index, max_count, ctx, fn);
}

int version() noexcept { return 1; }

} // namespace lcf::console
