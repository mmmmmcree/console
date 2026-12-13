#include <console/Console.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <format>
#include <iostream>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace con = lcf::console;
namespace stdv = std::views;

namespace {

struct OutputWakeSignal
{
    void wake() noexcept { m_count.fetch_add(1u, std::memory_order_relaxed); }

    std::atomic<std::size_t> m_count {0u};
};

static_assert(con::wakeable_c<OutputWakeSignal>);

constexpr std::string_view stream_name(con::StreamKind kind) noexcept
{
    switch (kind) {
        case con::StreamKind::eStdout: return "stdout";
        case con::StreamKind::eStderr: return "stderr";
        case con::StreamKind::eSystem: return "system";
        case con::StreamKind::eInputEcho: return "input";
    }
    return "unknown";
}

std::string format_color(con::Color color)
{
    if (const auto index = color.getIndex()) { return std::format("idx({})", *index); }
    if (const auto rgb = color.getRgb()) { return std::format("rgb({},{},{})", rgb->getR(), rgb->getG(), rgb->getB()); }
    return "default";
}

std::string format_style_flags(con::TextStyle style)
{
    std::string flags;
    const auto append = [&flags](std::string_view name) {
        if (not flags.empty()) { flags.push_back('|'); }
        flags.append(name);
    };
    if (style.isBold()) { append("bold"); }
    if (style.isDim()) { append("dim"); }
    if (style.isItalic()) { append("italic"); }
    if (style.isUnderlined()) { append("underline"); }
    if (style.isInverse()) { append("inverse"); }
    if (style.isStrikethrough()) { append("strike"); }
    return flags.empty() ? "none" : flags;
}

std::string join_line_text(const con::StyledLine & line)
{
    std::string text;
    for (const con::TextSegment & segment : line.getSegments()) { text.append(segment.getText()); }
    return text;
}

bool wait_for_last_line(
    const con::Console & console, con::ReadBuffer & read_buffer, std::string_view expected_text,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(2000))
{
    const auto deadline = con::Console::clock_t::now() + timeout;
    while (con::Console::clock_t::now() < deadline) {
        if (const auto updated = console.readLines(read_buffer); updated and not read_buffer.empty() and
            join_line_text(read_buffer.back()) == expected_text) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return not read_buffer.empty() and join_line_text(read_buffer.back()) == expected_text;
}

} // namespace

int main()
{
    // Non-owning wake target must outlive Console.
    OutputWakeSignal output_wake {};

    con::ConsoleOptions options;
    options
        .setInputPrompt("demo> ")
        .addRedirectStreams(con::StandardStreamFlags::eStdout | con::StandardStreamFlags::eStderr)
        .addFlags(con::ConsoleFlags::eNoHostOutput)
        .setWakeTarget(con::WakeTargetKind::eOutput, output_wake);

    auto expected_console = con::make_console(options);
    if (not expected_console) {
        std::cerr << std::format("make_console failed: {}\n", expected_console.error().message());
        return 1;
    }
    con::Console console = std::move(*expected_console);

    con::ReadBuffer read_buffer;
    if (const auto ec = read_buffer.reserve(console.getReadBufferCapacity())) {
        console.detachStandardStreams();
        std::cerr << std::format("ReadBuffer::reserve failed: {}\n", ec.message());
        return 1;
    }
    con::HistoryBuffer history_buffer;
    if (const auto ec = history_buffer.reserve(console.getHistoryBufferCapacity())) {
        console.detachStandardStreams();
        std::cerr << std::format("HistoryBuffer::reserve failed: {}\n", ec.message());
        return 1;
    }

    // Console has no internal threads: drive I/O externally via drainReadyIo() + wait().
    std::thread io_driver([&console] {
        while (not console.isStopRequested()) {
            console.drainReadyIo();
            if (console.canWait()) { (void)console.wait(); }
        }
        console.drainReadyIo();
    });

    // Capture live stdout/stderr writes with ANSI SGR 16/256/TrueColor and '\r' overwrites.
    std::cout << "\x1b[1;32m[16-color]\x1b[0m bold green on stdout\n"
              << "\x1b[38;5;208m[256-color]\x1b[0m \x1b[3;4;38;2;80;200;255mTrueColor RGB\x1b[0m\n"
              << "Building 20%\rBuilding 65%\rBuilding 100%\n"
              << std::flush;
    (void)wait_for_last_line(console, read_buffer, "Building 100%");

    std::cerr << "\x1b[31m[stderr]\x1b[0m diagnostic stream captured\n" << std::flush;
    (void)wait_for_last_line(console, read_buffer, "[stderr] diagnostic stream captured");

    // Stop the external I/O loop and restore host stdout/stderr before printing the report.
    console.requestStop();
    io_driver.join();
    console.detachStandardStreams();

    // Demonstrate interrupt hook, UTF-8 codepoint-safe line editing, submission queue, and history.
    std::size_t interrupt_count = 0u;
    console.setInterruptCallback([&console, &interrupt_count] {
        ++interrupt_count;
        console.writeLine(con::StreamKind::eSystem, "Interrupt callback invoked.");
    });

    console.pushHistory("previous-session-entry");
    console.feedText("hello 世界🚀!");
    console.applyAction(con::EditAction::eCursorLeft);     // step left over '!'
    console.applyAction(con::EditAction::eDeleteBackChar); // delete 4-byte UTF-8 '🚀'
    const con::InputState edited_state = console.copyInputState();
    console.applyAction(con::EditAction::eSubmit);

    std::vector<std::string> submitted_lines;
    while (auto line = console.tryPopSubmittedLine()) {
        submitted_lines.push_back(std::move(*line));
    }

    console.triggerInterrupt();

    const auto lines_updated = console.readLines(read_buffer);
    if (not lines_updated) {
        std::cerr << std::format("Console::readLines failed: {}\n", lines_updated.error().message());
        return 1;
    }
    const auto history_updated = console.readHistory(history_buffer);
    if (not history_updated) {
        std::cerr << std::format("Console::readHistory failed: {}\n", history_updated.error().message());
        return 1;
    }

    std::cout << std::format("Captured {} styled lines (output wakes: {}):\n",
        read_buffer.size(), output_wake.m_count.load(std::memory_order_relaxed));
    for (const con::StyledLine & line : read_buffer) {
        std::cout << std::format("  #{} [{}]", line.getSequence(), stream_name(line.getStreamKind()));
        for (const con::TextSegment & segment : line.getSegments()) {
            const con::TextStyle style = segment.getStyle();
            std::cout << std::format(" | \"{}\" (fg={}, flags={})",
                segment.getText(), format_color(style.getForeground()), format_style_flags(style));
        }
        std::cout << '\n';
    }

    std::cout << std::format("Edited UTF-8 input before submit: prompt=\"{}\" text=\"{}\" cursor_byte={}\n",
        edited_state.getPrompt(), edited_state.getText(), edited_state.getCursorByteOffset());

    std::cout << "Submitted lines popped:\n";
    for (const std::string & line : submitted_lines) {
        std::cout << std::format("  \"{}\"\n", line);
    }

    std::cout << std::format("History snapshot ({} entries, newest first):\n", history_buffer.size());
    for (std::string_view entry : history_buffer | stdv::reverse) {
        std::cout << std::format("  \"{}\"\n", entry);
    }

    std::cout << std::format("Interrupt callbacks triggered: {}\n", interrupt_count);
    return 0;
}
