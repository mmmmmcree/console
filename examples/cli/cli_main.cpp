#include <console/Console.h>

#include <algorithm>
#include <array>
#include <iostream>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>

namespace con = lcf::console;
namespace stdr = std::ranges;
namespace stdv = std::views;

namespace {

struct CommandSpec
{
    std::string_view m_name {};
    std::string_view m_description {};
};

constexpr std::array<CommandSpec, 5> k_commands {{
    {"/help", "Show available commands"},
    {"/history", "Print stored input history"},
    {"/prompt", "Change prompt text (/prompt <text>)"},
    {"/clear", "Clear console output buffer"},
    {"/quit", "Exit CLI example"},
}};

void print_new_lines(const con::Console & console, con::ReadBuffer & read_buffer, std::optional<std::uint64_t> & last_printed_seq)
{
    const auto updated = console.readLines(read_buffer);
    if (not updated or not *updated) { return; }
    for (const con::StyledLine & line : read_buffer) {
        if (last_printed_seq and line.getSequence() <= *last_printed_seq) { continue; }
        for (const con::StyledRun & run : line.getRuns()) {
            std::cout << run.getText();
        }
        std::cout << '\n';
        last_printed_seq = line.getSequence();
    }
}

[[nodiscard]] con::CompletionResult complete_input(
    const con::Console & console, con::HistoryBuffer & history_buffer, con::CompletionContext ctx)
{
    con::CompletionResult result {};
    const std::string_view prefix = ctx.getInput().substr(0u, ctx.getCursorByteOffset());
    if (prefix.empty()) { return result; }

    if (prefix.front() == '/' and prefix.find(' ') == std::string_view::npos) {
        for (const CommandSpec & cmd : k_commands) {
            if (not cmd.m_name.starts_with(prefix)) { continue; }
            result.m_candidates.push_back(con::CompletionCandidate {
                .m_replace_begin = 0u,
                .m_replace_end = ctx.getCursorByteOffset(),
                .m_insert_text = std::string {cmd.m_name},
                .m_description = std::string {cmd.m_description},
            });
        }
    }

    if (ctx.getCursorByteOffset() == ctx.getInput().size()) {
        if (not result.m_candidates.empty()) {
            const auto & first = result.m_candidates.front();
            if (first.getInsertText().size() > prefix.size()) {
                result.m_inline_hint.assign(first.getInsertText().substr(prefix.size()));
            }
        }
        if (result.m_inline_hint.empty()) {
            (void)console.readHistory(history_buffer);
            for (std::string_view entry : history_buffer | stdv::reverse) {
                if (entry.size() > prefix.size() and entry.starts_with(prefix)) {
                    result.m_inline_hint.assign(entry.substr(prefix.size()));
                    break;
                }
            }
        }
    }
    return result;
}

[[nodiscard]] bool dispatch_line(con::Console & console, con::HistoryBuffer & history_buffer, std::string_view line)
{
    if (line == "/quit") { return false; }
    if (line == "/help") {
        for (const CommandSpec & cmd : k_commands) {
            console.writeLine(con::StreamKind::eSystem, std::string {cmd.m_name} + " - " + std::string {cmd.m_description});
        }
    } else if (line == "/history") {
        (void)console.readHistory(history_buffer);
        for (std::string_view entry : history_buffer) {
            console.writeLine(con::StreamKind::eSystem, entry);
        }
    } else if (line.starts_with("/prompt ")) {
        (void)console.setInputPrompt(line.substr(8u));
        console.writeLine(con::StreamKind::eSystem, "Prompt updated.");
    } else if (line == "/clear") {
        console.clear(con::ConsoleClearFlags::eOutput);
    } else {
        console.writeLine(con::StreamKind::eStdout, "\x1b[32mecho:\x1b[0m " + std::string {line});
    }
    return true;
}

} // namespace

int main(int argc, char ** argv)
{
    const std::span<char * const> args {argv + 1, static_cast<std::size_t>(std::max(argc - 1, 0))};
    const bool demo_mode = stdr::any_of(args, [](const char * a) noexcept { return std::string_view {a} == "--demo"; });

    auto expected_console = con::make_console(con::ConsoleOptions {}.setInputPrompt("cli> "));
    if (not expected_console) {
        std::cerr << "make_console failed: " << expected_console.error().message() << '\n';
        return 1;
    }
    con::Console console = std::move(*expected_console);

    con::ReadBuffer read_buffer;
    (void)read_buffer.reserve(console.getReadBufferCapacity());
    con::HistoryBuffer history_buffer;
    (void)history_buffer.reserve(console.getHistoryBufferCapacity());

    console.setCompletionProvider([&](con::CompletionContext ctx) {
        return complete_input(console, history_buffer, ctx);
    });
    console.setInterruptCallback([&] {
        console.writeLine(con::StreamKind::eSystem, "Interrupt received.");
    });

    std::optional<std::uint64_t> last_printed_seq {};

    if (demo_mode) {
        console.pushHistory("deploy --env staging");
        console.setInputText("dep");
        const auto hint = console.queryCompletions();
        console.writeLine(con::StreamKind::eSystem, "inline hint for 'dep': " + std::string {hint.getInlineHint()});
        console.setInputText("/he");
        const auto cmd_comp = console.queryCompletions();
        if (not cmd_comp.getCandidates().empty()) {
            const auto & first = cmd_comp.getCandidates().front();
            console.replaceInputRange(first.getReplaceBegin(), first.getReplaceEnd(), first.getInsertText());
            console.applyAction(con::EditAction::eSubmit);
        }
        while (auto line = console.tryPopSubmittedLine()) {
            (void)dispatch_line(console, history_buffer, *line);
        }
        console.triggerInterrupt();
        print_new_lines(console, read_buffer, last_printed_seq);
        return 0;
    }

    console.writeLine(con::StreamKind::eSystem, "lcf::console CLI example ready. Type '/help' or '/quit'.");
    print_new_lines(console, read_buffer, last_printed_seq);

    std::string line;
    while (true) {
        std::cout << console.copyInputState().getPrompt() << std::flush;
        if (not std::getline(std::cin, line)) { break; }
        if (not line.empty() and line.back() == '\r') { line.pop_back(); }
        (void)console.submitLine(line);
        bool keep_running = true;
        while (auto submitted = console.tryPopSubmittedLine()) {
            if (not dispatch_line(console, history_buffer, *submitted)) {
                keep_running = false;
                break;
            }
        }
        print_new_lines(console, read_buffer, last_printed_seq);
        if (not keep_running) { break; }
    }
    return 0;
}
