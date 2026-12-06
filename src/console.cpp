#include <console/console.h>

#include "internal/AnsiStreamParser.h"
#include "internal/IoRedirector.h"
#include "internal/LineEditor.h"
#include "internal/StyledLineBuffer.h"

#include <array>
#include <atomic>
#include <cstring>
#include <memory_resource>
#include <mutex>
#include <new>
#include <utility>

namespace lcf::console {

namespace {

constexpr std::size_t align_up(std::size_t value, std::size_t alignment) noexcept
{
    return (value + alignment - 1u) & ~(alignment - 1u);
}

constexpr std::size_t stream_parser_index(StreamKind stream) noexcept
{
    return (stream == StreamKind::eStderr) ? 1u : 0u;
}

} // namespace

struct Console::Impl
{
    Impl(std::pmr::memory_resource * resource_p, const ConsoleOptions & options) :
        m_resource_p(resource_p),
        m_buffer(resource_p, options.getMaxLines(), options.getMaxRuns(), options.getTextBufferBytes()),
        m_editor(resource_p, options.getMaxInputBytes(), options.getHistoryCapacity()),
        m_prompt(options.getInputPrompt(), resource_p),
        m_echo_submitted_input(options.echoesSubmittedInput()),
        m_mirror_to_original_streams(options.mirrorsToOriginalStreams()),
        m_forward_original_stdin(options.forwardsOriginalStdin()),
        m_wake_target(options.getWakeTarget())
    {}

    void notifyWake() noexcept
    {
        AnyWakeableRef target {};
        {
            std::scoped_lock lock {m_callback_mutex};
            target = m_wake_target;
        }
        target.wake();
    }

    void writeUnlocked(std::string_view utf8_ansi, StreamKind stream) noexcept
    {
        if (stream == StreamKind::eStdout or stream == StreamKind::eStderr) {
            m_parsers[stream_parser_index(stream)].feed(utf8_ansi, stream, m_buffer);
        } else {
            details::AnsiStreamParser transient {};
            transient.feed(utf8_ansi, stream, m_buffer);
        }
        m_revision.store(m_buffer.getRevision(), std::memory_order_release);
    }

    std::error_code submitLineInternal(std::string_view utf8_line, bool add_to_history) noexcept
    {
        {
            std::scoped_lock lock {m_mutex};
            if (add_to_history) { m_editor.pushHistory(utf8_line); }
            if (m_echo_submitted_input) {
                if (not m_prompt.empty()) {
                    m_buffer.appendText(m_prompt, TextStyle {.m_foreground = Color::indexed(14u), .m_flags = TextStyleFlags::eBold}, StreamKind::eInputEcho);
                }
                if (not utf8_line.empty()) {
                    m_buffer.appendText(utf8_line, TextStyle {.m_foreground = Color::indexed(15u)}, StreamKind::eInputEcho);
                }
                m_buffer.newline(StreamKind::eInputEcho);
                m_revision.store(m_buffer.getRevision(), std::memory_order_release);
            }
        }

        std::error_code ec {};
        if (m_redirector and m_redirector->isAttached()) {
            // Stack buffer avoids heap allocation for typical CLI commands.
            std::array<char, 512> stack_buf {};
            if (utf8_line.size() + 1u <= stack_buf.size()) {
                if (not utf8_line.empty()) { std::memcpy(stack_buf.data(), utf8_line.data(), utf8_line.size()); }
                stack_buf[utf8_line.size()] = '\n';
                ec = m_redirector->writeStdin(std::string_view {stack_buf.data(), utf8_line.size() + 1u});
            } else {
                try {
                    std::string tmp;
                    tmp.reserve(utf8_line.size() + 1u);
                    tmp.append(utf8_line);
                    tmp.push_back('\n');
                    ec = m_redirector->writeStdin(tmp);
                } catch (...) {
                    ec = make_error_code(errc::allocation_failed);
                }
            }
            if (ec == errc::not_attached) { ec = {}; }
        }

        line_callback_t cb {};
        {
            std::scoped_lock lock {m_callback_mutex};
            cb = m_line_callback;
        }
        if (cb) {
            try { cb(utf8_line); } catch (...) {}
        }
        this->notifyWake();
        return ec;
    }

    static void on_redirected_output(void * ctx, StreamKind stream, std::string_view chunk) noexcept
    {
        auto * self = static_cast<Impl *>(ctx);
        {
            std::scoped_lock lock {self->m_mutex};
            self->writeUnlocked(chunk, stream);
        }
        self->notifyWake();
    }

    static void on_parent_stdin_line(void * ctx, std::string_view line) noexcept
    {
        auto * self = static_cast<Impl *>(ctx);
        (void)self->submitLineInternal(line, true);
    }

    std::pmr::memory_resource * m_resource_p = nullptr;
    mutable std::mutex m_mutex {};
    mutable std::mutex m_callback_mutex {};
    details::StyledLineBuffer m_buffer;
    details::LineEditor m_editor;
    std::array<details::AnsiStreamParser, 2> m_parsers {};
    std::pmr::string m_prompt;
    bool m_echo_submitted_input = true;
    bool m_mirror_to_original_streams = true;
    bool m_forward_original_stdin = true;
    AnyWakeableRef m_wake_target {};
    completion_callback_t m_completion_callback {};
    line_callback_t m_line_callback {};
    std::unique_ptr<details::IoRedirector> m_redirector {};
    std::atomic<std::uint64_t> m_revision {0};
};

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
    const auto buf_req = details::StyledLineBuffer::storage_requirements(options.getMaxLines(), options.getMaxRuns(), options.getTextBufferBytes());
    const auto ed_req = details::LineEditor::storage_requirements(options.getMaxInputBytes(), options.getHistoryCapacity());
    std::size_t total = align_up(sizeof(Console::Impl), alignof(std::max_align_t));
    total = align_up(total, buf_req.getAlignment()) + buf_req.getSizeInBytes();
    total = align_up(total, ed_req.getAlignment()) + ed_req.getSizeInBytes();
    total += align_up(options.getInputPrompt().size() + 32u, alignof(std::max_align_t));
    return {.m_size_bytes = total, .m_alignment = alignof(std::max_align_t)};
}

std::expected<Console, std::error_code> Console::create(ConsoleOptions options) noexcept
{
    if (options.getMaxLines() == 0u or options.getMaxRuns() == 0u or options.getTextBufferBytes() == 0u or options.getMaxInputBytes() == 0u) {
        return std::unexpected(make_error_code(errc::invalid_argument));
    }
    std::pmr::memory_resource * resource_p = options.getMemoryResource() ? options.getMemoryResource() : std::pmr::get_default_resource();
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
        m_impl_up->writeUnlocked(utf8_ansi, stream);
    }
    m_impl_up->notifyWake();
}

void Console::writeLine(std::string_view utf8_ansi, StreamKind stream) noexcept
{
    if (not m_impl_up) { return; }
    {
        std::scoped_lock lock {m_impl_up->m_mutex};
        if (not utf8_ansi.empty()) { m_impl_up->writeUnlocked(utf8_ansi, stream); }
        m_impl_up->m_buffer.newline(stream);
        m_impl_up->m_revision.store(m_impl_up->m_buffer.getRevision(), std::memory_order_release);
    }
    m_impl_up->notifyWake();
}

void Console::clear() noexcept
{
    if (not m_impl_up) { return; }
    {
        std::scoped_lock lock {m_impl_up->m_mutex};
        m_impl_up->m_buffer.clear();
        m_impl_up->m_revision.store(m_impl_up->m_buffer.getRevision(), std::memory_order_release);
    }
    m_impl_up->notifyWake();
}

std::error_code Console::attachStandardStreams(bool redirect_stdin, bool redirect_stdout, bool redirect_stderr) noexcept
{
    if (not m_impl_up) { return make_error_code(errc::invalid_argument); }
    if (not redirect_stdin and not redirect_stdout and not redirect_stderr) { return make_error_code(errc::invalid_argument); }
    if (not m_impl_up->m_redirector) {
        try {
            m_impl_up->m_redirector = details::IoRedirector::create();
        } catch (...) {
            return make_error_code(errc::allocation_failed);
        }
    }
    const details::IoRedirectCallbacks cbs {
        .m_context_p = m_impl_up.get(),
        .m_on_output = &Impl::on_redirected_output,
        .m_on_parent_stdin = &Impl::on_parent_stdin_line,
    };
    return m_impl_up->m_redirector->attach(
        redirect_stdin, redirect_stdout, redirect_stderr,
        m_impl_up->m_mirror_to_original_streams,
        m_impl_up->m_forward_original_stdin, cbs);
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

std::error_code Console::submitLine(std::string_view utf8_line) noexcept
{
    if (not m_impl_up) { return make_error_code(errc::invalid_argument); }
    return m_impl_up->submitLineInternal(utf8_line, true);
}

std::error_code Console::writeStdinBytes(std::string_view utf8_bytes) noexcept
{
    if (not m_impl_up or not m_impl_up->m_redirector) { return make_error_code(errc::not_attached); }
    return m_impl_up->m_redirector->writeStdin(utf8_bytes);
}

void Console::feedText(std::string_view utf8_text) noexcept
{
    if (not m_impl_up) { return; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    m_impl_up->m_editor.feedText(utf8_text);
}

std::optional<std::string> Console::feedKey(EditKey key) noexcept
{
    if (not m_impl_up) { return std::nullopt; }
    completion_callback_t completer {};
    if (key == EditKey::eTab) {
        std::scoped_lock lock {m_impl_up->m_callback_mutex};
        completer = m_impl_up->m_completion_callback;
    }
    std::optional<std::string> submitted {};
    {
        std::scoped_lock lock {m_impl_up->m_mutex};
        submitted = m_impl_up->m_editor.feedKey(key, completer);
    }
    if (submitted.has_value()) {
        (void)m_impl_up->submitLineInternal(*submitted, false);
    }
    return submitted;
}

void Console::setInputText(std::string_view utf8_text) noexcept
{
    if (not m_impl_up) { return; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    m_impl_up->m_editor.setText(utf8_text);
}

void Console::clearInput() noexcept
{
    if (not m_impl_up) { return; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    m_impl_up->m_editor.clear();
}

void Console::setWakeTarget(AnyWakeableRef wake_target) noexcept
{
    if (not m_impl_up) { return; }
    std::scoped_lock lock {m_impl_up->m_callback_mutex};
    m_impl_up->m_wake_target = wake_target;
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

std::size_t Console::getHistoryCount() const noexcept
{
    if (not m_impl_up) { return 0u; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    return m_impl_up->m_editor.getHistoryCount();
}

std::string Console::copyLineText(std::size_t index) const
{
    if (not m_impl_up) { return {}; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    return m_impl_up->m_buffer.copyLineText(index);
}

std::string Console::copyInputText() const
{
    if (not m_impl_up) { return {}; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    return m_impl_up->m_editor.copyText();
}

void Console::visitLinesImpl(std::size_t start_index, std::size_t max_count, void * ctx, void(*fn)(void *, const StyledLine &)) const
{
    if (not m_impl_up) { return; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    m_impl_up->m_buffer.visitLines(start_index, max_count, ctx, fn);
}

void Console::visitInputStateImpl(void * ctx, void(*fn)(void *, const InputStateView &)) const
{
    if (not m_impl_up or not fn) { return; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    const InputStateView view = m_impl_up->m_editor.getStateView();
    fn(ctx, view);
}

int version() noexcept { return 1; }

} // namespace lcf::console
