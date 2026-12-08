#include <console/Console.h>

#include "internal/AnsiStreamParser.h"
#include "internal/IoRedirector.h"
#include "internal/LineEditor.h"
#include "internal/StringRing.h"
#include "internal/StyledLineBuffer.h"

#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <expected>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace lcf::console::details {

struct ReadBufferSyncTarget
{
    std::uint64_t & m_source_id;
    std::uint64_t & m_revision;
    std::uint64_t & m_total_line_count;
    SnapshotBuffers m_buffers;
};

struct ConsoleImpl
{
    using clock_t = Console::clock_t;
    using completion_callback_t = Console::completion_callback_t;
    using line_callback_t = Console::line_callback_t;

    static StorageRequirements storage_requirements(const ConsoleOptions & options) noexcept;
    static std::expected<ConsoleImpl *, std::error_code> create(const ConsoleOptions & options) noexcept;
    static void destroy(ConsoleImpl * impl_p) noexcept;

    ConsoleImpl(std::pmr::memory_resource * resource_p, const ConsoleOptions & options);
    ConsoleImpl(const ConsoleImpl &) = delete;
    ConsoleImpl & operator=(const ConsoleImpl &) = delete;
    ~ConsoleImpl() noexcept { this->detachStandardStreams(); }

    void write(std::string_view utf8_ansi, StreamKind stream) noexcept;
    void writeLine(std::string_view utf8_ansi, StreamKind stream) noexcept;
    void clear(ConsoleClearFlags targets) noexcept;

    std::error_code attachStandardStreams(ConsoleFlags streams) noexcept;
    void detachStandardStreams() noexcept;
    bool isStandardStreamsAttached() const noexcept { return m_redirector.isAttached(); }
    ConsoleFlags getFlags() const noexcept;
    void addFlags(ConsoleFlags flags) noexcept;
    void removeFlags(ConsoleFlags flags) noexcept;

    StepReport pump(std::size_t max_count) noexcept;
    std::error_code waitUntil(clock_t::time_point deadline) noexcept;
    bool canWait() const noexcept;
    bool hasPending() const noexcept { return m_redirector.hasPending(); }
    void wake() noexcept { m_redirector.wake(); }
    void requestStop() noexcept;
    bool isStopRequested() const noexcept { return m_stop_requested.load(std::memory_order_acquire); }

    std::error_code submitLine(std::string_view utf8_line) noexcept;
    bool tryPopSubmittedLine(std::string & out) noexcept;
    std::error_code writeStdinBytes(std::string_view utf8_bytes) noexcept { return m_redirector.writeStdin(utf8_bytes); }
    void feedText(std::string_view utf8_text) noexcept;
    void feedKey(EditKey key) noexcept;
    void setInputText(std::string_view utf8_text) noexcept;

    void setWakeTarget(AnyWakeableRef wake_target, WakeTargetKind kind) noexcept;
    void setCompletionCallback(completion_callback_t callback) noexcept;
    void setLineCallback(line_callback_t callback) noexcept;

    std::uint64_t getRevision() const noexcept { return m_revision.load(std::memory_order_acquire); }
    ConsoleSnapshot getSnapshot() const noexcept;
    std::string copyLineText(std::size_t index) const;
    InputState copyInputState() const;
    bool syncReadBuffer(ReadBufferSyncTarget & target) const;

    std::uint64_t m_instance_id = 0;
    std::pmr::memory_resource * m_resource_p = nullptr;
    mutable std::shared_mutex m_mutex {};
    mutable std::mutex m_callback_mutex {};
    StyledLineBuffer m_buffer;
    LineEditor m_editor;
    StringRing m_submitted;
    AnsiStreamParser m_stdout_parser {};
    AnsiStreamParser m_stderr_parser {};
    std::pmr::string m_prompt;
    ConsoleFlags m_flags = config::k_default_console_flags;
    AnyWakeableRef m_output_wake_target {};
    AnyWakeableRef m_input_wake_target {};
    completion_callback_t m_completion_callback {};
    line_callback_t m_line_callback {};
    IoRedirector m_redirector {};
    std::atomic<std::uint64_t> m_revision {0};
    std::atomic<bool> m_stop_requested {false};
};

} // namespace lcf::console::details

namespace lcf::console {

namespace {
constexpr int k_library_version = 1;
} // namespace

StorageRequirements ReadBuffer::get_storage_requirements(const ConsoleOptions & options) noexcept
{
    return StorageRequirements::for_type<char>(options.getTextBufferBytes()) +
        StorageRequirements::for_type<StyledRun>(options.getMaxRuns()) +
        StorageRequirements::for_type<StyledLine>(options.getMaxLines());
}

ReadBuffer & ReadBuffer::operator=(ReadBuffer && other) noexcept
{
    if (this == &other) { return *this; }
    // Reconstruct vectors in place to adopt other's memory_resource without copying or invalidating spans.
    std::destroy_at(&m_lines);
    std::destroy_at(&m_runs);
    std::destroy_at(&m_text);
    m_resource_p = other.m_resource_p;
    m_source_id = std::exchange(other.m_source_id, 0u);
    m_revision = std::exchange(other.m_revision, 0u);
    m_total_line_count = std::exchange(other.m_total_line_count, 0u);
    std::construct_at(&m_text, std::move(other.m_text));
    std::construct_at(&m_runs, std::move(other.m_runs));
    std::construct_at(&m_lines, std::move(other.m_lines));
    return *this;
}

void ReadBuffer::reserve(const ConsoleOptions & options)
{
    m_text.reserve(options.getTextBufferBytes());
    m_runs.reserve(options.getMaxRuns());
    m_lines.reserve(options.getMaxLines());
}

bool ReadBuffer::sync(const Console & console)
{
    assert(console.m_impl_up != nullptr);
    details::ReadBufferSyncTarget target {
        .m_source_id = m_source_id,
        .m_revision = m_revision,
        .m_total_line_count = m_total_line_count,
        .m_buffers = {.m_text = m_text, .m_runs = m_runs, .m_lines = m_lines},
    };
    try {
        return console.m_impl_up->syncReadBuffer(target);
    } catch (...) {
        this->clear();
        throw;
    }
}

void Console::ImplDeleter::operator()(details::ConsoleImpl * impl_p) const noexcept
{
    details::ConsoleImpl::destroy(impl_p);
}

StorageRequirements ConsoleOptions::getStorageRequirements() const noexcept
{
    return Console::get_storage_requirements(*this);
}

StorageRequirements Console::get_storage_requirements(const ConsoleOptions & options) noexcept
{
    return details::ConsoleImpl::storage_requirements(options);
}

std::expected<Console, std::error_code> Console::create(const ConsoleOptions & options) noexcept
{
    auto impl_result = details::ConsoleImpl::create(options);
    if (not impl_result) { return std::unexpected(impl_result.error()); }
    return Console {std::unique_ptr<details::ConsoleImpl, ImplDeleter> {*impl_result}};
}

Console::Console(std::unique_ptr<details::ConsoleImpl, ImplDeleter> impl_up) noexcept : m_impl_up(std::move(impl_up)) {}
Console::~Console() noexcept = default;
Console::Console(Console &&) noexcept = default;
Console & Console::operator=(Console &&) noexcept = default;

void Console::write(std::string_view utf8_ansi, StreamKind stream) noexcept { assert(m_impl_up != nullptr); m_impl_up->write(utf8_ansi, stream); }
void Console::writeLine(std::string_view utf8_ansi, StreamKind stream) noexcept { assert(m_impl_up != nullptr); m_impl_up->writeLine(utf8_ansi, stream); }
void Console::clear(ConsoleClearFlags targets) noexcept { assert(m_impl_up != nullptr); m_impl_up->clear(targets); }
std::error_code Console::attachStandardStreams(ConsoleFlags streams) noexcept { assert(m_impl_up != nullptr); return m_impl_up->attachStandardStreams(streams); }
void Console::detachStandardStreams() noexcept { assert(m_impl_up != nullptr); m_impl_up->detachStandardStreams(); }
bool Console::isStandardStreamsAttached() const noexcept { assert(m_impl_up != nullptr); return m_impl_up->isStandardStreamsAttached(); }
ConsoleFlags Console::getFlags() const noexcept { assert(m_impl_up != nullptr); return m_impl_up->getFlags(); }
void Console::addFlags(ConsoleFlags flags) noexcept { assert(m_impl_up != nullptr); m_impl_up->addFlags(flags); }
void Console::removeFlags(ConsoleFlags flags) noexcept { assert(m_impl_up != nullptr); m_impl_up->removeFlags(flags); }
StepReport Console::driveOne() noexcept { assert(m_impl_up != nullptr); return m_impl_up->pump(1u); }
StepReport Console::pump(std::size_t max_count) noexcept { assert(m_impl_up != nullptr); return m_impl_up->pump(max_count); }
std::error_code Console::waitUntil(clock_t::time_point deadline) noexcept { assert(m_impl_up != nullptr); return m_impl_up->waitUntil(deadline); }
bool Console::canWait() const noexcept { assert(m_impl_up != nullptr); return m_impl_up->canWait(); }
bool Console::hasPending() const noexcept { assert(m_impl_up != nullptr); return m_impl_up->hasPending(); }
void Console::wake() noexcept { assert(m_impl_up != nullptr); m_impl_up->wake(); }
void Console::requestStop() noexcept { assert(m_impl_up != nullptr); m_impl_up->requestStop(); }
bool Console::isStopRequested() const noexcept { assert(m_impl_up != nullptr); return m_impl_up->isStopRequested(); }
std::error_code Console::submitLine(std::string_view utf8_line) noexcept { assert(m_impl_up != nullptr); return m_impl_up->submitLine(utf8_line); }
bool Console::tryPopSubmittedLine(std::string & out) noexcept { assert(m_impl_up != nullptr); return m_impl_up->tryPopSubmittedLine(out); }
std::error_code Console::writeStdinBytes(std::string_view utf8_bytes) noexcept { assert(m_impl_up != nullptr); return m_impl_up->writeStdinBytes(utf8_bytes); }
void Console::feedText(std::string_view utf8_text) noexcept { assert(m_impl_up != nullptr); m_impl_up->feedText(utf8_text); }
void Console::feedKey(EditKey key) noexcept { assert(m_impl_up != nullptr); m_impl_up->feedKey(key); }
void Console::setInputText(std::string_view utf8_text) noexcept { assert(m_impl_up != nullptr); m_impl_up->setInputText(utf8_text); }
void Console::setWakeTarget(AnyWakeableRef wake_target, WakeTargetKind kind) noexcept { assert(m_impl_up != nullptr); m_impl_up->setWakeTarget(wake_target, kind); }
void Console::setCompletionCallback(completion_callback_t callback) noexcept { assert(m_impl_up != nullptr); m_impl_up->setCompletionCallback(std::move(callback)); }
void Console::setLineCallback(line_callback_t callback) noexcept { assert(m_impl_up != nullptr); m_impl_up->setLineCallback(std::move(callback)); }
std::uint64_t Console::getRevision() const noexcept { assert(m_impl_up != nullptr); return m_impl_up->getRevision(); }
ConsoleSnapshot Console::getSnapshot() const noexcept { assert(m_impl_up != nullptr); return m_impl_up->getSnapshot(); }
std::string Console::copyLineText(std::size_t index) const { assert(m_impl_up != nullptr); return m_impl_up->copyLineText(index); }
InputState Console::copyInputState() const { assert(m_impl_up != nullptr); return m_impl_up->copyInputState(); }

ReadBuffer Console::readLines(std::pmr::memory_resource & resource) const
{
    ReadBuffer buffer {resource};
    (void)buffer.sync(*this);
    return buffer;
}

int version() noexcept { return k_library_version; }

} // namespace lcf::console

namespace lcf::console::details {

namespace {

constexpr ConsoleFlags k_runtime_behavior_flags =
    ConsoleFlags::eMirrorOriginalStreams |
    ConsoleFlags::eForwardOriginalStdin |
    ConsoleFlags::eEchoSubmittedInput;
constexpr std::size_t k_prompt_storage_slack = 32u;
constexpr std::uint8_t k_prompt_color_index = 14u; // ANSI bright cyan
constexpr std::uint8_t k_echo_color_index = 15u; // ANSI bright white
constexpr std::size_t k_stdin_stack_buffer_bytes = 512u;

std::atomic<std::uint64_t> g_next_console_id {1};

bool has_valid_options(const ConsoleOptions & options) noexcept
{
    return options.getMaxLines() > 0u and
        options.getMaxRuns() > 0u and
        options.getTextBufferBytes() > 0u and
        options.getMaxInputBytes() > 0u;
}

AnyWakeableRef * find_wake_target_slot(ConsoleImpl & impl, WakeTargetKind kind) noexcept
{
    switch (kind) {
        case WakeTargetKind::eOutput: { return &impl.m_output_wake_target; }
        case WakeTargetKind::eInput: { return &impl.m_input_wake_target; }
    }
    return nullptr;
}

void notify_wake_target(ConsoleImpl & impl, WakeTargetKind kind) noexcept
{
    AnyWakeableRef * slot_p = find_wake_target_slot(impl, kind);
    if (not slot_p) { return; }
    AnyWakeableRef target {};
    {
        std::scoped_lock lock {impl.m_callback_mutex};
        target = *slot_p;
    }
    target.wake();
}

void write_unlocked(ConsoleImpl & impl, std::string_view utf8_ansi, StreamKind stream) noexcept
{
    switch (stream) {
        case StreamKind::eStdout: { impl.m_stdout_parser.feed(utf8_ansi, stream, impl.m_buffer); } break;
        case StreamKind::eStderr: { impl.m_stderr_parser.feed(utf8_ansi, stream, impl.m_buffer); } break;
        case StreamKind::eSystem:
        case StreamKind::eInputEcho: {
            AnsiStreamParser transient {};
            transient.feed(utf8_ansi, stream, impl.m_buffer);
        } break;
    }
    impl.m_revision.store(impl.m_buffer.getRevision(), std::memory_order_release);
}

void echo_submitted_line_unlocked(ConsoleImpl & impl, std::string_view utf8_line) noexcept
{
    if (not has_flags(impl.m_flags, ConsoleFlags::eEchoSubmittedInput)) { return; }
    if (not impl.m_prompt.empty()) {
        impl.m_buffer.appendText(
            impl.m_prompt,
            TextStyle {.m_foreground = Color::indexed(k_prompt_color_index), .m_flags = TextStyleFlags::eBold},
            StreamKind::eInputEcho);
    }
    if (not utf8_line.empty()) {
        impl.m_buffer.appendText(utf8_line, TextStyle {.m_foreground = Color::indexed(k_echo_color_index)}, StreamKind::eInputEcho);
    }
    impl.m_buffer.newline(StreamKind::eInputEcho);
    impl.m_revision.store(impl.m_buffer.getRevision(), std::memory_order_release);
}

std::error_code forward_line_to_stdin(IoRedirector & redirector, std::string_view utf8_line) noexcept
{
    std::array<char, k_stdin_stack_buffer_bytes> stack_buf {};
    if (utf8_line.size() < stack_buf.size()) {
        if (not utf8_line.empty()) { std::memcpy(stack_buf.data(), utf8_line.data(), utf8_line.size()); }
        stack_buf[utf8_line.size()] = '\n';
        const std::error_code ec = redirector.writeStdin({stack_buf.data(), utf8_line.size() + 1u});
        return (ec == errc::not_attached) ? std::error_code {} : ec;
    }
    std::string line_with_newline;
    try {
        line_with_newline.reserve(utf8_line.size() + 1u);
        line_with_newline.append(utf8_line);
        line_with_newline.push_back('\n');
    } catch (const std::exception &) {
        return make_error_code(errc::allocation_failed);
    }
    const std::error_code ec = redirector.writeStdin(line_with_newline);
    return (ec == errc::not_attached) ? std::error_code {} : ec;
}

void invoke_line_callback(ConsoleImpl & impl, std::string_view utf8_line) noexcept
{
    ConsoleImpl::line_callback_t callback {};
    {
        std::scoped_lock lock {impl.m_callback_mutex};
        callback = impl.m_line_callback;
    }
    if (not callback) { return; }
    try { callback(utf8_line); } catch (...) {}
}

std::error_code finish_submit_line(ConsoleImpl & impl, std::string_view utf8_line) noexcept
{
    std::error_code ec {};
    if (impl.m_redirector.isAttached()) { ec = forward_line_to_stdin(impl.m_redirector, utf8_line); }
    invoke_line_callback(impl, utf8_line);
    notify_wake_target(impl, WakeTargetKind::eInput);
    notify_wake_target(impl, WakeTargetKind::eOutput);
    return ec;
}

bool copy_input_line(
    std::string_view source, std::span<char> stack_buf, std::string & heap_buf, std::string_view & out_view) noexcept
{
    if (source.size() <= stack_buf.size()) {
        if (not source.empty()) { std::memcpy(stack_buf.data(), source.data(), source.size()); }
        out_view = {stack_buf.data(), source.size()};
        return true;
    }
    try {
        heap_buf.assign(source);
    } catch (const std::exception &) {
        return false;
    }
    out_view = heap_buf;
    return true;
}

void submit_editor_line(ConsoleImpl & impl) noexcept
{
    std::array<char, k_stdin_stack_buffer_bytes> stack_buf {};
    std::string heap_buf {};
    std::string_view submitted {};
    {
        std::scoped_lock lock {impl.m_mutex};
        if (not copy_input_line(impl.m_editor.getInputView(), stack_buf, heap_buf, submitted)) { return; }
        impl.m_editor.feedKey(EditKey::eEnter, {});
        impl.m_submitted.push(submitted);
        echo_submitted_line_unlocked(impl, submitted);
    }
    (void)finish_submit_line(impl, submitted);
}

void update_runtime_flags(ConsoleImpl & impl, ConsoleFlags flags, bool enable) noexcept
{
    const ConsoleFlags delta = flags & k_runtime_behavior_flags;
    if (delta == ConsoleFlags::eNone) { return; }
    ConsoleFlags updated = ConsoleFlags::eNone;
    {
        std::scoped_lock lock {impl.m_mutex};
        updated = enable ? (impl.m_flags |= delta) : (impl.m_flags &= ~delta);
    }
    impl.m_redirector.setMirrorToOriginal(has_flags(updated, ConsoleFlags::eMirrorOriginalStreams));
}

void on_redirected_output(void * context_p, StreamKind stream, std::string_view chunk) noexcept
{
    static_cast<ConsoleImpl *>(context_p)->write(chunk, stream);
}

void on_parent_stdin_line(void * context_p, std::string_view line) noexcept
{
    (void)static_cast<ConsoleImpl *>(context_p)->submitLine(line);
}

} // namespace

StorageRequirements ConsoleImpl::storage_requirements(const ConsoleOptions & options) noexcept
{
    return StorageRequirements::for_type<ConsoleImpl>() +
        StyledLineBuffer::storage_requirements(options.getMaxLines(), options.getMaxRuns(), options.getTextBufferBytes()) +
        LineEditor::storage_requirements(options.getMaxInputBytes(), options.getHistoryCapacity()) +
        StringRing::storage_requirements(options.getSubmittedQueueCapacity(), options.getMaxInputBytes()) +
        StorageRequirements::for_type<char>(options.getInputPrompt().size() + k_prompt_storage_slack);
}

std::expected<ConsoleImpl *, std::error_code> ConsoleImpl::create(const ConsoleOptions & options) noexcept
{
    if (not has_valid_options(options)) { return std::unexpected(make_error_code(errc::invalid_argument)); }
    std::pmr::memory_resource * resource_p = std::addressof(options.getMemoryResource());

    ConsoleImpl * impl_p = nullptr;
    try {
        std::pmr::polymorphic_allocator<ConsoleImpl> allocator {resource_p};
        impl_p = allocator.new_object<ConsoleImpl>(resource_p, options);
    } catch (const std::exception &) {
        return std::unexpected(make_error_code(errc::allocation_failed));
    }

    const ConsoleFlags redirect_streams = options.getFlags() & ConsoleFlags::eRedirectAllStandardStreams;
    if (redirect_streams == ConsoleFlags::eNone) { return impl_p; }
    if (const auto ec = impl_p->attachStandardStreams(redirect_streams)) {
        ConsoleImpl::destroy(impl_p);
        return std::unexpected(ec);
    }
    return impl_p;
}

void ConsoleImpl::destroy(ConsoleImpl * impl_p) noexcept
{
    if (not impl_p) { return; }
    std::pmr::polymorphic_allocator<ConsoleImpl> allocator {impl_p->m_resource_p};
    allocator.delete_object(impl_p);
}

ConsoleImpl::ConsoleImpl(std::pmr::memory_resource * resource_p, const ConsoleOptions & options) :
    m_instance_id(g_next_console_id.fetch_add(1u, std::memory_order_relaxed)),
    m_resource_p(resource_p),
    m_buffer(resource_p, options.getMaxLines(), options.getMaxRuns(), options.getTextBufferBytes()),
    m_editor(resource_p, options.getMaxInputBytes(), options.getHistoryCapacity()),
    m_submitted(resource_p, options.getSubmittedQueueCapacity(), options.getMaxInputBytes()),
    m_prompt(options.getInputPrompt(), resource_p),
    m_flags(options.getFlags() & ~ConsoleFlags::eRedirectAllStandardStreams),
    m_output_wake_target(options.getWakeTarget(WakeTargetKind::eOutput)),
    m_input_wake_target(options.getWakeTarget(WakeTargetKind::eInput))
{}

void ConsoleImpl::write(std::string_view utf8_ansi, StreamKind stream) noexcept
{
    if (utf8_ansi.empty()) { return; }
    {
        std::scoped_lock lock {m_mutex};
        write_unlocked(*this, utf8_ansi, stream);
    }
    notify_wake_target(*this, WakeTargetKind::eOutput);
}

void ConsoleImpl::writeLine(std::string_view utf8_ansi, StreamKind stream) noexcept
{
    {
        std::scoped_lock lock {m_mutex};
        if (not utf8_ansi.empty()) { write_unlocked(*this, utf8_ansi, stream); }
        m_buffer.newline(stream);
        m_revision.store(m_buffer.getRevision(), std::memory_order_release);
    }
    notify_wake_target(*this, WakeTargetKind::eOutput);
}

void ConsoleImpl::clear(ConsoleClearFlags targets) noexcept
{
    if (targets == ConsoleClearFlags::eNone) { return; }
    const bool clear_output = has_flags(targets, ConsoleClearFlags::eOutput);
    const bool clear_input = has_flags(targets, ConsoleClearFlags::eInput);
    {
        std::scoped_lock lock {m_mutex};
        if (clear_output) {
            m_buffer.clear();
            m_revision.store(m_buffer.getRevision(), std::memory_order_release);
        }
        if (clear_input) { m_editor.clear(); }
    }
    if (clear_output) { notify_wake_target(*this, WakeTargetKind::eOutput); }
}

std::error_code ConsoleImpl::attachStandardStreams(ConsoleFlags streams) noexcept
{
    const ConsoleFlags target_streams = streams & ConsoleFlags::eRedirectAllStandardStreams;
    if (target_streams == ConsoleFlags::eNone) { return make_error_code(errc::invalid_argument); }
    ConsoleFlags io_behavior_flags = ConsoleFlags::eNone;
    {
        std::shared_lock lock {m_mutex};
        io_behavior_flags = m_flags & (ConsoleFlags::eMirrorOriginalStreams | ConsoleFlags::eForwardOriginalStdin);
    }
    const IoRedirectCallbacks callbacks {
        .m_context_p = this,
        .m_on_output = &on_redirected_output,
        .m_on_parent_stdin = &on_parent_stdin_line,
    };
    const std::error_code ec = m_redirector.attach(target_streams | io_behavior_flags, callbacks);
    if (ec) { return ec; }
    std::scoped_lock lock {m_mutex};
    m_flags = (m_flags & ~ConsoleFlags::eRedirectAllStandardStreams) | target_streams;
    return {};
}

void ConsoleImpl::detachStandardStreams() noexcept
{
    m_redirector.detach();
    std::scoped_lock lock {m_mutex};
    m_flags &= ~ConsoleFlags::eRedirectAllStandardStreams;
}

ConsoleFlags ConsoleImpl::getFlags() const noexcept
{
    std::shared_lock lock {m_mutex};
    return m_flags;
}

void ConsoleImpl::addFlags(ConsoleFlags flags) noexcept
{
    update_runtime_flags(*this, flags, true);
}

void ConsoleImpl::removeFlags(ConsoleFlags flags) noexcept
{
    update_runtime_flags(*this, flags, false);
}

StepReport ConsoleImpl::pump(std::size_t max_count) noexcept
{
    std::uint64_t processed = 0;
    while (max_count == 0u or processed < max_count) {
        if (not m_redirector.pollOne()) { break; }
        ++processed;
    }
    if (processed > 0u) { return StepReport::make_from_succeeded(processed); }
    (void)m_redirector.consumeWakeFlag();
    if (m_stop_requested.load(std::memory_order_acquire)) { return StepReport::make_from_stopped(); }
    return StepReport::make_from_idle();
}

std::error_code ConsoleImpl::waitUntil(clock_t::time_point deadline) noexcept
{
    if (m_stop_requested.load(std::memory_order_acquire)) { return {}; }
    return m_redirector.waitUntil(deadline);
}

bool ConsoleImpl::canWait() const noexcept
{
    if (m_stop_requested.load(std::memory_order_acquire)) { return false; }
    return not m_redirector.hasPending();
}

void ConsoleImpl::requestStop() noexcept
{
    m_stop_requested.store(true, std::memory_order_release);
    this->wake();
}

std::error_code ConsoleImpl::submitLine(std::string_view utf8_line) noexcept
{
    {
        std::scoped_lock lock {m_mutex};
        m_editor.pushHistory(utf8_line);
        m_submitted.push(utf8_line);
        echo_submitted_line_unlocked(*this, utf8_line);
    }
    return finish_submit_line(*this, utf8_line);
}

bool ConsoleImpl::tryPopSubmittedLine(std::string & out) noexcept
{
    std::scoped_lock lock {m_mutex};
    return m_submitted.tryPop(out);
}

void ConsoleImpl::feedText(std::string_view utf8_text) noexcept
{
    std::scoped_lock lock {m_mutex};
    m_editor.feedText(utf8_text);
}

void ConsoleImpl::feedKey(EditKey key) noexcept
{
    switch (key) {
        case EditKey::eEnter: { submit_editor_line(*this); } break;
        case EditKey::eTab: {
            completion_callback_t completer {};
            {
                std::scoped_lock lock {m_callback_mutex};
                completer = m_completion_callback;
            }
            std::scoped_lock lock {m_mutex};
            m_editor.feedKey(EditKey::eTab, completer);
        } break;
        default: {
            std::scoped_lock lock {m_mutex};
            m_editor.feedKey(key, {});
        } break;
    }
}

void ConsoleImpl::setInputText(std::string_view utf8_text) noexcept
{
    std::scoped_lock lock {m_mutex};
    m_editor.setText(utf8_text);
}

void ConsoleImpl::setWakeTarget(AnyWakeableRef wake_target, WakeTargetKind kind) noexcept
{
    AnyWakeableRef * slot_p = find_wake_target_slot(*this, kind);
    if (not slot_p) { return; }
    std::scoped_lock lock {m_callback_mutex};
    *slot_p = wake_target;
}

void ConsoleImpl::setCompletionCallback(completion_callback_t callback) noexcept
{
    std::scoped_lock lock {m_callback_mutex};
    m_completion_callback = std::move(callback);
}

void ConsoleImpl::setLineCallback(line_callback_t callback) noexcept
{
    std::scoped_lock lock {m_callback_mutex};
    m_line_callback = std::move(callback);
}

ConsoleSnapshot ConsoleImpl::getSnapshot() const noexcept
{
    std::shared_lock lock {m_mutex};
    return ConsoleSnapshot {
        .m_revision = m_buffer.getRevision(),
        .m_total_line_count = m_buffer.getTotalLineCount(),
        .m_line_count = m_buffer.getLineCount(),
        .m_history_count = m_editor.getHistoryCount(),
        .m_pending_submitted_line_count = m_submitted.size(),
        .m_flags = m_flags,
        .m_stop_requested = m_stop_requested.load(std::memory_order_acquire),
    };
}

std::string ConsoleImpl::copyLineText(std::size_t index) const
{
    std::shared_lock lock {m_mutex};
    return m_buffer.copyLineText(index);
}

InputState ConsoleImpl::copyInputState() const
{
    std::shared_lock lock {m_mutex};
    return m_editor.copyState();
}

bool ConsoleImpl::syncReadBuffer(ReadBufferSyncTarget & target) const
{
    if (target.m_source_id == m_instance_id and target.m_revision == this->getRevision()) { return false; }
    std::shared_lock lock {m_mutex};
    const std::uint64_t current_rev = m_buffer.getRevision();
    if (target.m_source_id == m_instance_id and target.m_revision == current_rev) { return false; }
    m_buffer.copySnapshot(target.m_buffers);
    target.m_source_id = m_instance_id;
    target.m_revision = current_rev;
    target.m_total_line_count = m_buffer.getTotalLineCount();
    return true;
}

} // namespace lcf::console::details
