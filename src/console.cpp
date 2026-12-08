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
#include <optional>
#include <shared_mutex>
#include <span>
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
    static constexpr std::size_t k_wake_target_count = 2u;
    using clock_t = Console::clock_t;
    using completion_callback_t = Console::completion_callback_t;
    using line_callback_t = Console::line_callback_t;
public:
    [[nodiscard]] static StorageRequirements storage_requirements(const ConsoleOptions & options) noexcept;
    [[nodiscard]] static std::expected<ConsoleImpl *, std::error_code> create(const ConsoleOptions & options) noexcept;
    static void destroy(ConsoleImpl * impl_p) noexcept;
public:
    ConsoleImpl(std::pmr::memory_resource & resource, const ConsoleOptions & options);
    ConsoleImpl(const ConsoleImpl &) = delete;
    ConsoleImpl & operator=(const ConsoleImpl &) = delete;
    ~ConsoleImpl() noexcept { this->detachStandardStreams(); }
public:
    void write(std::string_view utf8_ansi, StreamKind stream) noexcept;
    void writeLine(std::string_view utf8_ansi, StreamKind stream) noexcept;
    void clear(ConsoleClearFlags targets) noexcept;

    [[nodiscard]] std::error_code attachStandardStreams(StandardStreamFlags streams) noexcept;
    void detachStandardStreams() noexcept;
    [[nodiscard]] StandardStreamFlags getAttachedStandardStreams() const noexcept;
    [[nodiscard]] bool isStandardStreamsAttached() const noexcept { return m_redirector.isAttached(); }
    [[nodiscard]] ConsoleFlags getFlags() const noexcept;
    void addFlags(ConsoleFlags flags) noexcept;
    void removeFlags(ConsoleFlags flags) noexcept;

    [[nodiscard]] StepReport pump(std::size_t max_count) noexcept;
    [[nodiscard]] std::error_code waitUntil(clock_t::time_point deadline) noexcept;
    [[nodiscard]] bool canWait() const noexcept;
    [[nodiscard]] bool hasPending() const noexcept { return m_redirector.hasPending(); }
    void wake() noexcept { m_redirector.wake(); }
    void requestStop() noexcept;
    [[nodiscard]] bool isStopRequested() const noexcept { return m_stop_requested.load(std::memory_order_acquire); }

    [[nodiscard]] std::error_code submitLine(std::string_view utf8_line) noexcept;
    [[nodiscard]] std::optional<std::string> tryPopSubmittedLine();
    [[nodiscard]] std::error_code writeStdinBytes(std::string_view utf8_bytes) noexcept { return m_redirector.writeStdin(utf8_bytes); }
    void feedText(std::string_view utf8_text) noexcept;
    void feedKey(EditKey key) noexcept;
    void setInputText(std::string_view utf8_text) noexcept;

    void setWakeTarget(WakeTargetKind kind, AnyWakeableRef wake_target) noexcept;
    void setCompletionCallback(completion_callback_t callback) noexcept;
    void setLineCallback(line_callback_t callback) noexcept;

    [[nodiscard]] std::uint64_t getRevision() const noexcept { return m_revision.load(std::memory_order_acquire); }
    [[nodiscard]] ConsoleSnapshot getSnapshot() const noexcept;
    [[nodiscard]] std::optional<std::string> copyLineText(std::size_t index) const;
    [[nodiscard]] InputState copyInputState() const;
    [[nodiscard]] bool syncReadBuffer(ReadBufferSyncTarget & target) const;
private:
    template <WakeTargetKind kind>
    void notifyWakeTarget() const noexcept;
    void writeUnlocked(std::string_view utf8_ansi, StreamKind stream) noexcept;
    void echoSubmittedLineUnlocked(std::string_view utf8_line) noexcept;
    void invokeLineCallback(std::string_view utf8_line) const noexcept;
    [[nodiscard]] std::error_code finishSubmitLine(std::string_view utf8_line) noexcept;
    void submitEditorLine() noexcept;
    void completeEditorLine() noexcept;
    void updateRuntimeFlags(ConsoleFlags flags, bool enable) noexcept;
private:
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
    StandardStreamFlags m_attached_streams = StandardStreamFlags::eNone;
    ConsoleFlags m_flags = config::k_default_console_flags;
    std::array<AnyWakeableRef, k_wake_target_count> m_wake_targets {};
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
std::error_code Console::attachStandardStreams(StandardStreamFlags streams) noexcept { assert(m_impl_up != nullptr); return m_impl_up->attachStandardStreams(streams); }
void Console::detachStandardStreams() noexcept { assert(m_impl_up != nullptr); m_impl_up->detachStandardStreams(); }
StandardStreamFlags Console::getAttachedStandardStreams() const noexcept { assert(m_impl_up != nullptr); return m_impl_up->getAttachedStandardStreams(); }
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
std::optional<std::string> Console::tryPopSubmittedLine() { assert(m_impl_up != nullptr); return m_impl_up->tryPopSubmittedLine(); }
std::error_code Console::writeStdinBytes(std::string_view utf8_bytes) noexcept { assert(m_impl_up != nullptr); return m_impl_up->writeStdinBytes(utf8_bytes); }
void Console::feedText(std::string_view utf8_text) noexcept { assert(m_impl_up != nullptr); m_impl_up->feedText(utf8_text); }
void Console::feedKey(EditKey key) noexcept { assert(m_impl_up != nullptr); m_impl_up->feedKey(key); }
void Console::setInputText(std::string_view utf8_text) noexcept { assert(m_impl_up != nullptr); m_impl_up->setInputText(utf8_text); }
void Console::setWakeTarget(WakeTargetKind kind, AnyWakeableRef wake_target) noexcept { assert(m_impl_up != nullptr); m_impl_up->setWakeTarget(kind, wake_target); }
void Console::setCompletionCallback(completion_callback_t callback) noexcept { assert(m_impl_up != nullptr); m_impl_up->setCompletionCallback(std::move(callback)); }
void Console::setLineCallback(line_callback_t callback) noexcept { assert(m_impl_up != nullptr); m_impl_up->setLineCallback(std::move(callback)); }
std::uint64_t Console::getRevision() const noexcept { assert(m_impl_up != nullptr); return m_impl_up->getRevision(); }
ConsoleSnapshot Console::getSnapshot() const noexcept { assert(m_impl_up != nullptr); return m_impl_up->getSnapshot(); }
std::optional<std::string> Console::copyLineText(std::size_t index) const { assert(m_impl_up != nullptr); return m_impl_up->copyLineText(index); }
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

constexpr std::size_t k_prompt_storage_slack = 32u;
constexpr std::uint8_t k_prompt_color_index = 14u; // ANSI bright cyan
constexpr std::uint8_t k_echo_color_index = 15u; // ANSI bright white
constexpr std::size_t k_stdin_stack_buffer_bytes = 512u;

std::atomic<std::uint64_t> g_next_console_id {1};

[[nodiscard]] constexpr StyledLineBufferSpec make_line_buffer_spec(const ConsoleOptions & options) noexcept
{
    return {
        .m_max_lines = options.getMaxLines(),
        .m_max_runs = options.getMaxRuns(),
        .m_text_bytes = options.getTextBufferBytes(),
    };
}

[[nodiscard]] bool has_valid_options(const ConsoleOptions & options) noexcept
{
    return options.getMaxLines() > 0u and
        options.getMaxRuns() > 0u and
        options.getTextBufferBytes() > 0u and
        options.getMaxInputBytes() > 0u;
}

[[nodiscard]] std::error_code forward_line_to_stdin(IoRedirector & redirector, std::string_view utf8_line) noexcept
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

[[nodiscard]] std::optional<std::string_view> copy_input_line(
    std::string_view source, std::span<char> stack_buf, std::string & heap_buf) noexcept
{
    if (source.size() <= stack_buf.size()) {
        if (not source.empty()) { std::memcpy(stack_buf.data(), source.data(), source.size()); }
        return std::string_view {stack_buf.data(), source.size()};
    }
    try {
        heap_buf.assign(source);
    } catch (const std::exception &) {
        return std::nullopt;
    }
    return std::string_view {heap_buf};
}

} // namespace

StorageRequirements ConsoleImpl::storage_requirements(const ConsoleOptions & options) noexcept
{
    return StorageRequirements::for_type<ConsoleImpl>() +
        StyledLineBuffer::storage_requirements(make_line_buffer_spec(options)) +
        LineEditor::storage_requirements(options.getMaxInputBytes(), options.getHistoryCapacity()) +
        StringRing::storage_requirements(options.getSubmittedQueueCapacity(), options.getMaxInputBytes()) +
        StorageRequirements::for_type<char>(options.getInputPrompt().size() + k_prompt_storage_slack);
}

std::expected<ConsoleImpl *, std::error_code> ConsoleImpl::create(const ConsoleOptions & options) noexcept
{
    if (not has_valid_options(options)) { return std::unexpected(make_error_code(errc::invalid_argument)); }
    std::pmr::memory_resource & resource = options.getMemoryResource();

    ConsoleImpl * impl_p = nullptr;
    try {
        std::pmr::polymorphic_allocator<ConsoleImpl> allocator {std::addressof(resource)};
        impl_p = allocator.new_object<ConsoleImpl>(resource, options);
    } catch (const std::exception &) {
        return std::unexpected(make_error_code(errc::allocation_failed));
    }

    const StandardStreamFlags redirect_streams = options.getRedirectStreams();
    if (redirect_streams == StandardStreamFlags::eNone) { return impl_p; }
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

ConsoleImpl::ConsoleImpl(std::pmr::memory_resource & resource, const ConsoleOptions & options) :
    m_instance_id(g_next_console_id.fetch_add(1u, std::memory_order_relaxed)),
    m_resource_p(std::addressof(resource)),
    m_buffer(resource, make_line_buffer_spec(options)),
    m_editor(resource, options.getMaxInputBytes(), options.getHistoryCapacity()),
    m_submitted(resource, options.getSubmittedQueueCapacity(), options.getMaxInputBytes()),
    m_prompt(options.getInputPrompt(), std::addressof(resource)),
    m_flags(options.getFlags()),
    m_wake_targets {
        options.getWakeTarget<WakeTargetKind::eOutput>(),
        options.getWakeTarget<WakeTargetKind::eInput>(),
    }
{}

void ConsoleImpl::write(std::string_view utf8_ansi, StreamKind stream) noexcept
{
    if (utf8_ansi.empty()) { return; }
    {
        std::scoped_lock lock {m_mutex};
        this->writeUnlocked(utf8_ansi, stream);
    }
    this->notifyWakeTarget<WakeTargetKind::eOutput>();
}

void ConsoleImpl::writeLine(std::string_view utf8_ansi, StreamKind stream) noexcept
{
    {
        std::scoped_lock lock {m_mutex};
        if (not utf8_ansi.empty()) { this->writeUnlocked(utf8_ansi, stream); }
        m_buffer.newline(stream);
        m_revision.store(m_buffer.getRevision(), std::memory_order_release);
    }
    this->notifyWakeTarget<WakeTargetKind::eOutput>();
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
    if (clear_output) { this->notifyWakeTarget<WakeTargetKind::eOutput>(); }
}

std::error_code ConsoleImpl::attachStandardStreams(StandardStreamFlags streams) noexcept
{
    if (streams == StandardStreamFlags::eNone) { return make_error_code(errc::invalid_argument); }
    ConsoleFlags behavior_flags = ConsoleFlags::eNone;
    {
        std::shared_lock lock {m_mutex};
        behavior_flags = m_flags;
    }
    IoRedirectCallbacks callbacks {
        .m_on_output = [this](StreamKind stream, std::string_view chunk) noexcept { this->write(chunk, stream); },
        .m_on_parent_stdin = [this](std::string_view line) noexcept { (void)this->submitLine(line); },
    };
    const std::error_code ec = m_redirector.attach(streams, behavior_flags, std::move(callbacks));
    if (ec) { return ec; }
    std::scoped_lock lock {m_mutex};
    m_attached_streams = streams;
    return {};
}

void ConsoleImpl::detachStandardStreams() noexcept
{
    m_redirector.detach();
    std::scoped_lock lock {m_mutex};
    m_attached_streams = StandardStreamFlags::eNone;
}

StandardStreamFlags ConsoleImpl::getAttachedStandardStreams() const noexcept
{
    std::shared_lock lock {m_mutex};
    return m_attached_streams;
}

ConsoleFlags ConsoleImpl::getFlags() const noexcept
{
    std::shared_lock lock {m_mutex};
    return m_flags;
}

void ConsoleImpl::addFlags(ConsoleFlags flags) noexcept
{
    this->updateRuntimeFlags(flags, true);
}

void ConsoleImpl::removeFlags(ConsoleFlags flags) noexcept
{
    this->updateRuntimeFlags(flags, false);
}

StepReport ConsoleImpl::pump(std::size_t max_count) noexcept
{
    std::uint64_t processed = 0;
    while (processed < max_count) {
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
        this->echoSubmittedLineUnlocked(utf8_line);
    }
    return this->finishSubmitLine(utf8_line);
}

std::optional<std::string> ConsoleImpl::tryPopSubmittedLine()
{
    std::scoped_lock lock {m_mutex};
    const auto item = m_submitted.front();
    if (not item) { return std::nullopt; }
    std::string out {*item};
    m_submitted.popFront();
    return out;
}

void ConsoleImpl::feedText(std::string_view utf8_text) noexcept
{
    std::scoped_lock lock {m_mutex};
    m_editor.feedText(utf8_text);
}

void ConsoleImpl::feedKey(EditKey key) noexcept
{
    switch (key) {
        case EditKey::eEnter: { this->submitEditorLine(); } break;
        case EditKey::eTab: { this->completeEditorLine(); } break;
        default: {
            std::scoped_lock lock {m_mutex};
            m_editor.feedKey(key);
        } break;
    }
}

void ConsoleImpl::setInputText(std::string_view utf8_text) noexcept
{
    std::scoped_lock lock {m_mutex};
    m_editor.setText(utf8_text);
}

void ConsoleImpl::setWakeTarget(WakeTargetKind kind, AnyWakeableRef wake_target) noexcept
{
    const std::size_t index = std::to_underlying(kind);
    assert(index < m_wake_targets.size());
    std::scoped_lock lock {m_callback_mutex};
    m_wake_targets[index] = wake_target;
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
        .m_attached_streams = m_attached_streams,
        .m_flags = m_flags,
        .m_stop_requested = m_stop_requested.load(std::memory_order_acquire),
    };
}

std::optional<std::string> ConsoleImpl::copyLineText(std::size_t index) const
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

template <WakeTargetKind kind>
void ConsoleImpl::notifyWakeTarget() const noexcept
{
    AnyWakeableRef target {};
    {
        std::scoped_lock lock {m_callback_mutex};
        target = std::get<std::to_underlying(kind)>(m_wake_targets);
    }
    target.wake();
}

void ConsoleImpl::writeUnlocked(std::string_view utf8_ansi, StreamKind stream) noexcept
{
    switch (stream) {
        case StreamKind::eStdout: { m_stdout_parser.feed(utf8_ansi, stream, m_buffer); } break;
        case StreamKind::eStderr: { m_stderr_parser.feed(utf8_ansi, stream, m_buffer); } break;
        case StreamKind::eSystem:
        case StreamKind::eInputEcho: {
            AnsiStreamParser transient {};
            transient.feed(utf8_ansi, stream, m_buffer);
        } break;
    }
    m_revision.store(m_buffer.getRevision(), std::memory_order_release);
}

void ConsoleImpl::echoSubmittedLineUnlocked(std::string_view utf8_line) noexcept
{
    if (not has_flags(m_flags, ConsoleFlags::eEchoSubmittedInput)) { return; }
    if (not m_prompt.empty()) {
        m_buffer.appendText(
            m_prompt,
            TextStyle {.m_foreground = Color::indexed(k_prompt_color_index), .m_flags = TextStyleFlags::eBold},
            StreamKind::eInputEcho);
    }
    if (not utf8_line.empty()) {
        m_buffer.appendText(utf8_line, TextStyle {.m_foreground = Color::indexed(k_echo_color_index)}, StreamKind::eInputEcho);
    }
    m_buffer.newline(StreamKind::eInputEcho);
    m_revision.store(m_buffer.getRevision(), std::memory_order_release);
}

void ConsoleImpl::invokeLineCallback(std::string_view utf8_line) const noexcept
{
    line_callback_t callback {};
    {
        std::scoped_lock lock {m_callback_mutex};
        callback = m_line_callback;
    }
    if (not callback) { return; }
    try { callback(utf8_line); } catch (...) {}
}

std::error_code ConsoleImpl::finishSubmitLine(std::string_view utf8_line) noexcept
{
    std::error_code ec {};
    if (m_redirector.isAttached()) { ec = forward_line_to_stdin(m_redirector, utf8_line); }
    this->invokeLineCallback(utf8_line);
    this->notifyWakeTarget<WakeTargetKind::eInput>();
    this->notifyWakeTarget<WakeTargetKind::eOutput>();
    return ec;
}

void ConsoleImpl::submitEditorLine() noexcept
{
    std::array<char, k_stdin_stack_buffer_bytes> stack_buf {};
    std::string heap_buf {};
    std::optional<std::string_view> submitted {};
    {
        std::scoped_lock lock {m_mutex};
        submitted = copy_input_line(m_editor.getInputView(), stack_buf, heap_buf);
        if (not submitted) { return; }
        m_editor.feedKey(EditKey::eEnter);
        m_submitted.push(*submitted);
        this->echoSubmittedLineUnlocked(*submitted);
    }
    (void)this->finishSubmitLine(*submitted);
}

void ConsoleImpl::completeEditorLine() noexcept
{
    completion_callback_t completer {};
    {
        std::scoped_lock lock {m_callback_mutex};
        completer = m_completion_callback;
    }
    if (not completer) { return; }

    std::array<char, k_stdin_stack_buffer_bytes> stack_buf {};
    std::string heap_buf {};
    std::optional<std::string_view> current_input {};
    {
        std::shared_lock lock {m_mutex};
        current_input = copy_input_line(m_editor.getInputView(), stack_buf, heap_buf);
    }
    if (not current_input) { return; }

    std::optional<std::string> completed {};
    try { completed = completer(*current_input); }
    catch (...) { return; }
    if (not completed) { return; }

    std::scoped_lock lock {m_mutex};
    if (m_editor.getInputView() == *current_input) { m_editor.setText(*completed); }
}

void ConsoleImpl::updateRuntimeFlags(ConsoleFlags flags, bool enable) noexcept
{
    if (flags == ConsoleFlags::eNone) { return; }
    ConsoleFlags updated = ConsoleFlags::eNone;
    {
        std::scoped_lock lock {m_mutex};
        updated = enable ? (m_flags |= flags) : (m_flags &= ~flags);
    }
    m_redirector.setMirrorToOriginal(has_flags(updated, ConsoleFlags::eMirrorOriginalStreams));
    m_redirector.setForwardParentStdin(has_flags(updated, ConsoleFlags::eForwardOriginalStdin));
}

} // namespace lcf::console::details
