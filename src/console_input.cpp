#include "internal/ConsoleImpl.h"

#include <array>
#include <cstring>

namespace lcf::console {

namespace {

void echo_submitted_line_unlocked(details::ConsoleState & state, std::string_view utf8_line) noexcept
{
    if (not has_flags(state.m_flags, ConsoleFlags::eEchoSubmittedInput)) { return; }
    if (not state.m_prompt.empty()) {
        state.m_buffer.appendText(
            state.m_prompt,
            TextStyle {.m_foreground = Color::indexed(14u), .m_flags = TextStyleFlags::eBold},
            StreamKind::eInputEcho);
    }
    if (not utf8_line.empty()) {
        state.m_buffer.appendText(utf8_line, TextStyle {.m_foreground = Color::indexed(15u)}, StreamKind::eInputEcho);
    }
    state.m_buffer.newline(StreamKind::eInputEcho);
    state.m_revision.store(state.m_buffer.getRevision(), std::memory_order_release);
}

std::error_code forward_line_to_stdin(details::IoRedirector & redirector, std::string_view utf8_line) noexcept
{
    std::error_code ec {};
    std::array<char, 512> stack_buf {};
    if (utf8_line.size() + 1u <= stack_buf.size()) {
        if (not utf8_line.empty()) { std::memcpy(stack_buf.data(), utf8_line.data(), utf8_line.size()); }
        stack_buf[utf8_line.size()] = '\n';
        ec = redirector.writeStdin(std::string_view {stack_buf.data(), utf8_line.size() + 1u});
    } else {
        try {
            std::string tmp;
            tmp.reserve(utf8_line.size() + 1u);
            tmp.append(utf8_line);
            tmp.push_back('\n');
            ec = redirector.writeStdin(tmp);
        } catch (...) {
            return make_error_code(errc::allocation_failed);
        }
    }
    return (ec == errc::not_attached) ? std::error_code {} : ec;
}

void invoke_line_callback(details::ConsoleState & state, std::string_view utf8_line) noexcept
{
    Console::line_callback_t cb {};
    {
        std::scoped_lock lock {state.m_callback_mutex};
        cb = state.m_line_callback;
    }
    if (not cb) { return; }
    try { cb(utf8_line); } catch (...) {}
}

} // namespace

namespace details {

std::error_code submit_line_internal(ConsoleState & state, std::string_view utf8_line, bool add_to_history) noexcept
{
    {
        std::scoped_lock lock {state.m_mutex};
        if (add_to_history) { state.m_editor.pushHistory(utf8_line); }
        state.m_submitted.push(utf8_line);
        echo_submitted_line_unlocked(state, utf8_line);
    }

    std::error_code ec {};
    if (state.m_redirector and state.m_redirector->isAttached()) {
        ec = forward_line_to_stdin(*state.m_redirector, utf8_line);
    }

    invoke_line_callback(state, utf8_line);
    notify_wake_target(state.m_callback_mutex, state.m_input_wake_target);
    notify_wake_target(state.m_callback_mutex, state.m_wake_target);
    return ec;
}

} // namespace details

std::error_code Console::submitLine(std::string_view utf8_line) noexcept
{
    if (not m_impl_up) { return make_error_code(errc::invalid_argument); }
    return details::submit_line_internal(*m_impl_up, utf8_line, true);
}

bool Console::tryPopSubmittedLine(std::string & out) noexcept
{
    if (not m_impl_up) { return false; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    return m_impl_up->m_submitted.tryPop(out);
}

bool Console::hasPendingSubmittedLines() const noexcept
{
    return this->getPendingSubmittedLineCount() > 0u;
}

std::size_t Console::getPendingSubmittedLineCount() const noexcept
{
    if (not m_impl_up) { return 0u; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    return m_impl_up->m_submitted.size();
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
        (void)details::submit_line_internal(*m_impl_up, *submitted, false);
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

std::size_t Console::getHistoryCount() const noexcept
{
    if (not m_impl_up) { return 0u; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    return m_impl_up->m_editor.getHistoryCount();
}

std::string Console::copyInputText() const
{
    if (not m_impl_up) { return {}; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    return m_impl_up->m_editor.copyText();
}

void Console::visitInputStateImpl(void * ctx, void(*fn)(void *, const InputStateView &)) const
{
    if (not m_impl_up or not fn) { return; }
    std::scoped_lock lock {m_impl_up->m_mutex};
    const InputStateView view = m_impl_up->m_editor.getStateView();
    fn(ctx, view);
}

} // namespace lcf::console
