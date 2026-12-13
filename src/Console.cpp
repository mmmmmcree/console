#include <console/Console.h>
#include <console/error.h>
#include <console/utils/color.h>
#include <console/utils/enum_flags.h>
#include <console/utils/storage.h>

#include "internal/AnsiStreamParser.h"
#include "internal/IoRedirector.h"
#include "internal/LineEditor.h"
#include "internal/StringRing.h"
#include "internal/StyledLineBuffer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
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
#include <vector>

namespace lcf::console::details {

namespace stdr = std::ranges;

struct ConsoleImpl
{
    static constexpr std::size_t k_wake_target_count = 2u;
    using clock_t = Console::clock_t;
    using completion_provider_t = Console::completion_provider_t;
    using interrupt_callback_t = Console::interrupt_callback_t;
    using line_callback_t = Console::line_callback_t;
public:
    ConsoleImpl(std::pmr::memory_resource & resource, const ConsoleOptions & options);
    ConsoleImpl(const ConsoleImpl &) = delete;
    ConsoleImpl & operator=(const ConsoleImpl &) = delete;
    ~ConsoleImpl() noexcept { this->detachStandardStreams(); }
public:
    [[nodiscard]] std::pmr::memory_resource & getMemoryResource() const noexcept { return m_resource; }
    void write(StreamKind stream_kind, std::string_view utf8_ansi, bool newline = false) noexcept;
    void clear(ConsoleClearFlags clear_flags) noexcept;

    [[nodiscard]] std::error_code attachStandardStreams(StandardStreamFlags standard_stream_flags) noexcept;
    void detachStandardStreams() noexcept;
    [[nodiscard]] StandardStreamFlags getAttachedStandardStreams() const noexcept;
    [[nodiscard]] ConsoleFlags getFlags() const noexcept { return static_cast<ConsoleFlags>(m_flags.load(std::memory_order_acquire)); }
    void addFlags(ConsoleFlags flags) noexcept
    {
        m_flags.fetch_or(std::to_underlying(flags), std::memory_order_acq_rel);
    }
    void removeFlags(ConsoleFlags flags) noexcept
    {
        m_flags.fetch_and(static_cast<std::uint8_t>(~std::to_underlying(flags)), std::memory_order_acq_rel);
    }

    bool drainReadyIo() noexcept { return m_redirector.drainReadyIo(); }
    [[nodiscard]] std::error_code wait() noexcept;
    [[nodiscard]] std::error_code waitUntil(clock_t::time_point deadline) noexcept;
    [[nodiscard]] bool canWait() const noexcept;
    void wake() noexcept { m_redirector.wake(); }
    void requestStop() noexcept;
    [[nodiscard]] bool isStopRequested() const noexcept { return m_stop_requested.load(std::memory_order_acquire); }

    [[nodiscard]] std::error_code submitLine(std::string_view utf8_line) noexcept;
    [[nodiscard]] std::optional<std::string> tryPopSubmittedLine();
    [[nodiscard]] std::error_code writeStdinBytes(std::string_view utf8_bytes) noexcept { return m_redirector.writeStdin(utf8_bytes); }
    void feedText(std::string_view utf8_text) noexcept;
    void applyAction(EditAction action) noexcept;
    void setInputText(std::string_view utf8_text) noexcept;
    void setInputCursor(std::size_t cursor_byte_offset) noexcept;
    void replaceInputRange(std::size_t begin_byte, std::size_t end_byte, std::string_view replacement) noexcept;
    [[nodiscard]] std::error_code setInputPrompt(std::string_view utf8_prompt) noexcept;
    void pushHistory(std::string_view utf8_line) noexcept;

    void setWakeTarget(WakeTargetKind wake_target_kind, AnyWakeableRef wake_target) noexcept;
    void setCompletionProvider(completion_provider_t provider) noexcept;
    [[nodiscard]] CompletionResult queryCompletions() const noexcept;
    void setInterruptCallback(interrupt_callback_t callback) noexcept;
    void triggerInterrupt() noexcept;
    void setLineCallback(line_callback_t callback) noexcept;

    [[nodiscard]] std::uint64_t getRevision() const noexcept { return m_revision.load(std::memory_order_acquire); }
    [[nodiscard]] ConsoleSnapshot getSnapshot() const noexcept;
    [[nodiscard]] InputState copyInputState() const;
    [[nodiscard]] HistoryBufferCapacity getHistoryBufferCapacity() const noexcept { return m_editor.getHistoryBufferCapacity(); }
    [[nodiscard]] std::expected<bool, std::error_code> readHistory(HistoryBuffer & target) const noexcept;
    [[nodiscard]] ReadBufferCapacity getReadBufferCapacity() const noexcept { return m_buffer.getCapacity(); }
    [[nodiscard]] std::expected<bool, std::error_code> readLines(ReadBuffer & target) const noexcept;
private:
    template <WakeTargetKind wake_target_kind>
    void notifyWakeTarget() const noexcept;
    void echoSubmittedLineUnlocked(std::string_view utf8_line) noexcept;
    void invokeLineCallback(std::string_view utf8_line) const noexcept;
    [[nodiscard]] std::error_code finishLineSubmission(std::string_view utf8_line) noexcept;
    void submitEditorLine() noexcept;
private:
    std::uint64_t m_instance_id = 0;
    std::pmr::memory_resource & m_resource;
    mutable std::shared_mutex m_mutex {};
    mutable std::mutex m_callback_mutex {};
    StyledLineBuffer m_buffer;
    LineEditor m_editor;
    StringRing m_submitted;
    AnsiStreamParser m_stdout_parser {};
    AnsiStreamParser m_stderr_parser {};
    std::pmr::string m_prompt;
    mutable std::pmr::vector<char> m_input_snapshot;
    mutable std::atomic_flag m_snapshot_in_use {};
    std::atomic<std::uint8_t> m_flags {std::to_underlying(config::k_default_console_flags)};
    std::array<AnyWakeableRef, k_wake_target_count> m_wake_targets {};
    completion_provider_t m_completion_provider {};
    interrupt_callback_t m_interrupt_callback {};
    line_callback_t m_line_callback {};
    IoRedirector m_redirector {m_flags};
    std::atomic<std::uint64_t> m_revision {0};
    std::atomic<std::uint64_t> m_history_revision {0};
    std::atomic<bool> m_stop_requested {false};
};

namespace {

constexpr std::size_t k_prompt_reserve_slack = 32u;
constexpr std::size_t k_prompt_storage_slack = 64u;
constexpr std::uint8_t k_prompt_color_index = 14u; // ANSI bright cyan
constexpr std::uint8_t k_echo_color_index = 15u; // ANSI bright white
constexpr std::size_t k_inline_input_bytes = 512u;

[[nodiscard]] constexpr std::size_t snapshot_capacity(const ConsoleOptions & options) noexcept
{ return static_cast<std::size_t>(options.getMaxInputBytes() > k_inline_input_bytes) * options.getMaxInputBytes(); }

std::atomic<std::uint64_t> g_next_console_id {1};

[[nodiscard]] constexpr bool has_valid_options(const ConsoleOptions & options) noexcept
{
    constexpr auto fits = [](std::size_t size) { return size > 0u and size <= UINT32_MAX; };
    return fits(options.getMaxLines()) and fits(options.getMaxRuns()) and fits(options.getTextBufferBytes()) and
        fits(options.getMaxInputBytes()) and options.getHistoryCapacity() <= UINT32_MAX and
        options.getSubmittedQueueCapacity() <= UINT32_MAX and has_flags(StandardStreamFlags::eAll, options.getRedirectStreams());
}

class InputSnapshot
{
public:
    ~InputSnapshot() noexcept { if (m_in_use_p) { m_in_use_p->clear(); } }
    [[nodiscard]] std::optional<std::string_view> copy(
        std::string_view input, std::pmr::vector<char> & storage, std::atomic_flag & in_use) noexcept;
private:
    std::array<char, k_inline_input_bytes> m_inline;
    std::atomic_flag * m_in_use_p = nullptr;
    std::optional<std::pmr::string> m_nested;
};

} // namespace

} // namespace lcf::console::details

namespace lcf::console {

void Console::ImplDeleter::operator()(details::ConsoleImpl * impl_p) const noexcept
{
    std::pmr::polymorphic_allocator<details::ConsoleImpl> allocator {std::addressof(impl_p->getMemoryResource())};
    allocator.delete_object(impl_p);
}

Console::~Console() noexcept = default;
Console::Console(Console &&) noexcept = default;
Console & Console::operator=(Console &&) noexcept = default;

details::ConsoleImpl & Console::getImpl() const noexcept
{
    assert(m_impl_up != nullptr);
    return *m_impl_up;
}

void Console::write(StreamKind stream_kind, std::string_view utf8_ansi) noexcept { this->getImpl().write(stream_kind, utf8_ansi); }
void Console::writeLine(StreamKind stream_kind, std::string_view utf8_ansi) noexcept { this->getImpl().write(stream_kind, utf8_ansi, true); }
void Console::clear(ConsoleClearFlags clear_flags) noexcept { this->getImpl().clear(clear_flags); }
std::error_code Console::attachStandardStreams(StandardStreamFlags standard_stream_flags) noexcept { return this->getImpl().attachStandardStreams(standard_stream_flags); }
void Console::detachStandardStreams() noexcept { this->getImpl().detachStandardStreams(); }
StandardStreamFlags Console::getAttachedStandardStreams() const noexcept { return this->getImpl().getAttachedStandardStreams(); }
ConsoleFlags Console::getFlags() const noexcept { return this->getImpl().getFlags(); }
void Console::addFlags(ConsoleFlags flags) noexcept { this->getImpl().addFlags(flags); }
void Console::removeFlags(ConsoleFlags flags) noexcept { this->getImpl().removeFlags(flags); }
bool Console::drainReadyIo() noexcept { return this->getImpl().drainReadyIo(); }
std::error_code Console::wait() noexcept { return this->getImpl().wait(); }
std::error_code Console::waitUntil(clock_t::time_point deadline) noexcept { return this->getImpl().waitUntil(deadline); }
bool Console::canWait() const noexcept { return this->getImpl().canWait(); }
void Console::wake() noexcept { this->getImpl().wake(); }
void Console::requestStop() noexcept { this->getImpl().requestStop(); }
bool Console::isStopRequested() const noexcept { return this->getImpl().isStopRequested(); }
std::error_code Console::submitLine(std::string_view utf8_line) noexcept { return this->getImpl().submitLine(utf8_line); }
std::optional<std::string> Console::tryPopSubmittedLine() { return this->getImpl().tryPopSubmittedLine(); }
std::error_code Console::writeStdinBytes(std::string_view utf8_bytes) noexcept { return this->getImpl().writeStdinBytes(utf8_bytes); }
void Console::feedText(std::string_view utf8_text) noexcept { this->getImpl().feedText(utf8_text); }
void Console::applyAction(EditAction action) noexcept { this->getImpl().applyAction(action); }
void Console::setInputText(std::string_view utf8_text) noexcept { this->getImpl().setInputText(utf8_text); }
void Console::setInputCursor(std::size_t cursor_byte_offset) noexcept { this->getImpl().setInputCursor(cursor_byte_offset); }
void Console::replaceInputRange(std::size_t begin_byte, std::size_t end_byte, std::string_view replacement) noexcept
{ this->getImpl().replaceInputRange(begin_byte, end_byte, replacement); }
std::error_code Console::setInputPrompt(std::string_view utf8_prompt) noexcept { return this->getImpl().setInputPrompt(utf8_prompt); }
void Console::pushHistory(std::string_view utf8_line) noexcept { this->getImpl().pushHistory(utf8_line); }
void Console::setWakeTarget(WakeTargetKind wake_target_kind, AnyWakeableRef wake_target) noexcept { this->getImpl().setWakeTarget(wake_target_kind, wake_target); }
void Console::setCompletionProvider(completion_provider_t provider) noexcept { this->getImpl().setCompletionProvider(std::move(provider)); }
CompletionResult Console::queryCompletions() const noexcept { return this->getImpl().queryCompletions(); }
void Console::setInterruptCallback(interrupt_callback_t callback) noexcept { this->getImpl().setInterruptCallback(std::move(callback)); }
void Console::triggerInterrupt() noexcept { this->getImpl().triggerInterrupt(); }
void Console::setLineCallback(line_callback_t callback) noexcept { this->getImpl().setLineCallback(std::move(callback)); }
std::uint64_t Console::getRevision() const noexcept { return this->getImpl().getRevision(); }
ConsoleSnapshot Console::getSnapshot() const noexcept { return this->getImpl().getSnapshot(); }
InputState Console::copyInputState() const { return this->getImpl().copyInputState(); }
HistoryBufferCapacity Console::getHistoryBufferCapacity() const noexcept { return this->getImpl().getHistoryBufferCapacity(); }
std::expected<bool, std::error_code> Console::readHistory(HistoryBuffer & target) const noexcept { return this->getImpl().readHistory(target); }
ReadBufferCapacity Console::getReadBufferCapacity() const noexcept { return this->getImpl().getReadBufferCapacity(); }

std::expected<bool, std::error_code> Console::readLines(ReadBuffer & target) const noexcept
{ return this->getImpl().readLines(target); }

std::expected<Console, std::error_code> make_console(const ConsoleOptions & options) noexcept
{
    if (not details::has_valid_options(options)) { return std::unexpected(make_error_code(errc::invalid_argument)); }
    Console console;
    auto & resource = options.getMemoryResource();
    try {
        std::pmr::polymorphic_allocator<details::ConsoleImpl> allocator {std::addressof(resource)};
        console.m_impl_up.reset(allocator.new_object<details::ConsoleImpl>(resource, options));
    } catch (const std::exception &) {
        return std::unexpected(make_error_code(errc::allocation_failed));
    }
    const auto redirect_stream_flags = options.getRedirectStreams();
    if (redirect_stream_flags != StandardStreamFlags::eNone) {
        if (const auto ec = console.attachStandardStreams(redirect_stream_flags)) { return std::unexpected(ec); }
    }
    return console;
}

template <>
StorageRequirements storage_requirements_of<Console>(const ConsoleOptions & options) noexcept
{
    if (not details::has_valid_options(options)) { return {}; }
    return storage_requirements_of<details::ConsoleImpl>() +
        details::StyledLineBuffer::getStorageRequirements(options.getReadBufferCapacity()) +
        details::LineEditor::getStorageRequirements(options.getMaxInputBytes(), options.getHistoryCapacity()) +
        details::StringRing::getStorageRequirements(options.getSubmittedQueueCapacity(), options.getMaxInputBytes()) +
        details::container_overhead(2u) + storage_requirements_of<char>(options.getInputPrompt().size() + details::k_prompt_storage_slack) +
        storage_requirements_of<char>(details::snapshot_capacity(options));
}

} // namespace lcf::console

namespace lcf::console::details {

ConsoleImpl::ConsoleImpl(std::pmr::memory_resource & resource, const ConsoleOptions & options) :
    m_instance_id(g_next_console_id.fetch_add(1u, std::memory_order_relaxed)),
    m_resource(resource),
    m_buffer(resource, options.getReadBufferCapacity()),
    m_editor(resource, options.getMaxInputBytes(), options.getHistoryCapacity()),
    m_submitted(resource, options.getSubmittedQueueCapacity(), options.getMaxInputBytes()),
    m_prompt(std::addressof(resource)),
    m_input_snapshot(snapshot_capacity(options), '\0', std::addressof(resource)),
    m_flags(std::to_underlying(options.getFlags())),
    m_wake_targets {
        options.getWakeTarget(WakeTargetKind::eOutput),
        options.getWakeTarget(WakeTargetKind::eInput),
    }
{
    m_prompt.reserve(options.getInputPrompt().size() + k_prompt_reserve_slack);
    m_prompt.assign(options.getInputPrompt());
}

void ConsoleImpl::write(StreamKind stream_kind, std::string_view utf8_ansi, bool newline) noexcept
{
    if (utf8_ansi.empty() and not newline) { return; }
    {
        std::scoped_lock lock {m_mutex};
        switch (stream_kind) {
            case StreamKind::eStdout: { m_stdout_parser.feed(utf8_ansi, stream_kind, m_buffer); } break;
            case StreamKind::eStderr: { m_stderr_parser.feed(utf8_ansi, stream_kind, m_buffer); } break;
            case StreamKind::eSystem:
            case StreamKind::eInputEcho: { AnsiStreamParser {}.feed(utf8_ansi, stream_kind, m_buffer); } break;
        }
        if (newline) { m_buffer.newline(stream_kind); }
        m_revision.store(m_buffer.getRevision(), std::memory_order_release);
    }
    this->notifyWakeTarget<WakeTargetKind::eOutput>();
}

void ConsoleImpl::clear(ConsoleClearFlags clear_flags) noexcept
{
    if (clear_flags == ConsoleClearFlags::eNone) { return; }
    const bool clear_output = has_flags(clear_flags, ConsoleClearFlags::eOutput);
    const bool clear_input = has_flags(clear_flags, ConsoleClearFlags::eInput);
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

std::error_code ConsoleImpl::attachStandardStreams(StandardStreamFlags standard_stream_flags) noexcept
{
    if (standard_stream_flags == StandardStreamFlags::eNone or not has_flags(StandardStreamFlags::eAll, standard_stream_flags)) {
        return make_error_code(errc::invalid_argument);
    }
    IoRedirectCallbacks callbacks {
        .m_context_p = this,
        .m_on_output = [](void * context_p, StreamKind stream_kind, std::string_view chunk) noexcept {
            static_cast<ConsoleImpl *>(context_p)->write(stream_kind, chunk);
        },
        .m_on_host_input = [](void * context_p, std::string_view line) noexcept {
            (void)static_cast<ConsoleImpl *>(context_p)->submitLine(line);
        },
    };
    return m_redirector.attach(standard_stream_flags, callbacks);
}

void ConsoleImpl::detachStandardStreams() noexcept { m_redirector.detach(); }

StandardStreamFlags ConsoleImpl::getAttachedStandardStreams() const noexcept
{ return m_redirector.getAttachedStandardStreams(); }

std::error_code ConsoleImpl::wait() noexcept
{
    if (this->isStopRequested()) { return {}; }
    return m_redirector.wait();
}

std::error_code ConsoleImpl::waitUntil(clock_t::time_point deadline) noexcept
{
    if (this->isStopRequested()) { return {}; }
    return m_redirector.waitUntil(deadline);
}

bool ConsoleImpl::canWait() const noexcept
{
    return not this->isStopRequested() and m_redirector.canWait();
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
        m_history_revision.store(m_editor.getHistoryRevision(), std::memory_order_release);
        m_submitted.push(utf8_line);
        this->echoSubmittedLineUnlocked(utf8_line);
    }
    return this->finishLineSubmission(utf8_line);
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

void ConsoleImpl::applyAction(EditAction action) noexcept
{
    if (action == EditAction::eSubmit) { this->submitEditorLine(); return; }
    std::scoped_lock lock {m_mutex};
    m_editor.applyAction(action);
}

void ConsoleImpl::setInputText(std::string_view utf8_text) noexcept
{
    std::scoped_lock lock {m_mutex};
    m_editor.setText(utf8_text);
}

void ConsoleImpl::setInputCursor(std::size_t cursor_byte_offset) noexcept
{
    std::scoped_lock lock {m_mutex};
    m_editor.setCursor(cursor_byte_offset);
}

void ConsoleImpl::replaceInputRange(std::size_t begin_byte, std::size_t end_byte, std::string_view replacement) noexcept
{
    std::scoped_lock lock {m_mutex};
    m_editor.replaceRange(begin_byte, end_byte, replacement);
}

std::error_code ConsoleImpl::setInputPrompt(std::string_view utf8_prompt) noexcept
{
    {
        std::scoped_lock lock {m_mutex};
        try { m_prompt.assign(utf8_prompt); }
        catch (...) { return make_error_code(errc::allocation_failed); }
    }
    this->notifyWakeTarget<WakeTargetKind::eOutput>();
    return {};
}

void ConsoleImpl::pushHistory(std::string_view utf8_line) noexcept
{
    std::scoped_lock lock {m_mutex};
    m_editor.pushHistory(utf8_line);
    m_history_revision.store(m_editor.getHistoryRevision(), std::memory_order_release);
}

void ConsoleImpl::setWakeTarget(WakeTargetKind wake_target_kind, AnyWakeableRef wake_target) noexcept
{
    const std::size_t index = std::to_underlying(wake_target_kind);
    assert(index < m_wake_targets.size());
    std::scoped_lock lock {m_callback_mutex};
    m_wake_targets[index] = wake_target;
}

void ConsoleImpl::setCompletionProvider(completion_provider_t provider) noexcept
{
    std::scoped_lock lock {m_callback_mutex};
    m_completion_provider.swap(provider);
}

CompletionResult ConsoleImpl::queryCompletions() const noexcept
{
    completion_provider_t provider {};
    try {
        std::scoped_lock lock {m_callback_mutex};
        provider = m_completion_provider;
    } catch (...) { return {}; }
    if (not provider) { return {}; }

    InputSnapshot snapshot;
    std::optional<std::string_view> current_input {};
    std::size_t cursor = 0;
    {
        std::shared_lock lock {m_mutex};
        current_input = snapshot.copy(m_editor.getInputView(), m_input_snapshot, m_snapshot_in_use);
        cursor = m_editor.getCursorByteOffset();
    }
    if (not current_input) { return {}; }

    try { return provider(CompletionContext {.m_input = *current_input, .m_cursor_byte_offset = cursor}); }
    catch (...) { return {}; }
}

void ConsoleImpl::setInterruptCallback(interrupt_callback_t callback) noexcept
{
    std::scoped_lock lock {m_callback_mutex};
    m_interrupt_callback.swap(callback);
}

void ConsoleImpl::triggerInterrupt() noexcept
{
    interrupt_callback_t callback {};
    try {
        std::scoped_lock lock {m_callback_mutex};
        callback = m_interrupt_callback;
    } catch (...) { return; }
    if (not callback) { return; }
    try { callback(); } catch (...) {}
}

void ConsoleImpl::setLineCallback(line_callback_t callback) noexcept
{
    std::scoped_lock lock {m_callback_mutex};
    m_line_callback.swap(callback);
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
        .m_attached_streams = this->getAttachedStandardStreams(),
        .m_flags = this->getFlags(),
        .m_stop_requested = this->isStopRequested(),
    };
}

InputState ConsoleImpl::copyInputState() const
{
    std::shared_lock lock {m_mutex};
    return m_editor.copyState(m_prompt);
}

std::expected<bool, std::error_code> ConsoleImpl::readHistory(HistoryBuffer & target) const noexcept
{
    if (target.m_source_id == m_instance_id and target.m_revision == m_history_revision.load(std::memory_order_acquire)) { return false; }
    std::shared_lock lock {m_mutex};
    const std::uint64_t current_rev = m_editor.getHistoryRevision();
    if (target.m_source_id == m_instance_id and target.m_revision == current_rev) { return false; }
    try {
        m_editor.copyHistorySnapshot(target.m_text, target.m_entries);
    } catch (...) {
        target.clear();
        return std::unexpected(make_error_code(errc::allocation_failed));
    }
    target.m_source_id = m_instance_id;
    target.m_revision = current_rev;
    return true;
}

std::expected<bool, std::error_code> ConsoleImpl::readLines(ReadBuffer & target) const noexcept
{
    if (target.m_source_id == m_instance_id and target.m_revision == this->getRevision()) { return false; }
    std::shared_lock lock {m_mutex};
    const std::uint64_t current_rev = m_buffer.getRevision();
    if (target.m_source_id == m_instance_id and target.m_revision == current_rev) { return false; }
    try {
        m_buffer.copySnapshot({target.m_text, target.m_runs, target.m_lines});
    } catch (...) {
        target.clear();
        return std::unexpected(make_error_code(errc::allocation_failed));
    }
    target.m_source_id = m_instance_id;
    target.m_revision = current_rev;
    target.m_total_line_count = m_buffer.getTotalLineCount();
    return true;
}

template <WakeTargetKind wake_target_kind>
void ConsoleImpl::notifyWakeTarget() const noexcept
{
    AnyWakeableRef target {};
    {
        std::scoped_lock lock {m_callback_mutex};
        target = std::get<std::to_underlying(wake_target_kind)>(m_wake_targets);
    }
    target.wake();
}

void ConsoleImpl::echoSubmittedLineUnlocked(std::string_view utf8_line) noexcept
{
    if (has_flags(this->getFlags(), ConsoleFlags::eNoInputEcho)) { return; }
    if (not m_prompt.empty()) {
        m_buffer.appendText(
            m_prompt,
            TextStyle {.m_foreground = make_indexed_color(k_prompt_color_index), .m_flags = TextStyleFlags::eBold},
            StreamKind::eInputEcho);
    }
    if (not utf8_line.empty()) {
        m_buffer.appendText(utf8_line, TextStyle {.m_foreground = make_indexed_color(k_echo_color_index)}, StreamKind::eInputEcho);
    }
    m_buffer.newline(StreamKind::eInputEcho);
    m_revision.store(m_buffer.getRevision(), std::memory_order_release);
}

void ConsoleImpl::invokeLineCallback(std::string_view utf8_line) const noexcept
{
    line_callback_t callback {};
    try {
        std::scoped_lock lock {m_callback_mutex};
        callback = m_line_callback;
    } catch (...) { return; }
    if (not callback) { return; }
    try { callback(utf8_line); } catch (...) {}
}

std::error_code ConsoleImpl::finishLineSubmission(std::string_view utf8_line) noexcept
{
    std::error_code ec {};
    if (has_flags(this->getAttachedStandardStreams(), StandardStreamFlags::eStdin)) {
        ec = m_redirector.writeStdin(utf8_line, true);
        if (ec == errc::not_attached) { ec.clear(); }
    }
    this->invokeLineCallback(utf8_line);
    this->notifyWakeTarget<WakeTargetKind::eInput>();
    this->notifyWakeTarget<WakeTargetKind::eOutput>();
    return ec;
}

void ConsoleImpl::submitEditorLine() noexcept
{
    InputSnapshot snapshot;
    std::optional<std::string_view> submitted {};
    {
        std::scoped_lock lock {m_mutex};
        submitted = snapshot.copy(m_editor.getInputView(), m_input_snapshot, m_snapshot_in_use);
        if (not submitted) { return; }
        m_editor.applyAction(EditAction::eSubmit);
        m_history_revision.store(m_editor.getHistoryRevision(), std::memory_order_release);
        m_submitted.push(*submitted);
        this->echoSubmittedLineUnlocked(*submitted);
    }
    (void)this->finishLineSubmission(*submitted);
}

namespace {

std::optional<std::string_view> InputSnapshot::copy(std::string_view input, std::pmr::vector<char> & storage, std::atomic_flag & in_use) noexcept
{
    if (input.empty()) { return std::string_view {}; }
    std::span<char> dest {m_inline};
    if (input.size() > m_inline.size()) {
        // A reentrant callback must not overwrite the outer callback's view.
        if (in_use.test_and_set()) {
            try { return m_nested.emplace(input, storage.get_allocator()); }
            catch (...) { return std::nullopt; }
        }
        m_in_use_p = &in_use;
        dest = storage;
    }
    const auto out = dest.first(input.size());
    stdr::copy(input, out.begin());
    return std::string_view {out};
}

} // namespace

} // namespace lcf::console::details
