#include <console/Console.h>

#include <iostream>
#include <ranges>
#include <string_view>

namespace con = lcf::console;
namespace stdv = std::views;

int main()
{
    auto expected_console = con::make_console(con::ConsoleOptions {}.setInputPrompt("sandbox> "));
    if (not expected_console) {
        std::cerr << "make_console failed: " << expected_console.error().message() << '\n';
        return 1;
    }
    con::Console console = std::move(*expected_console);

    console.writeLine(con::StreamKind::eSystem, "lcf::console sandbox scratchpad");
    (void)console.submitLine("hello world");
    (void)console.submitLine("status --verbose");

    con::ReadBuffer lines;
    (void)lines.reserve(console.getReadBufferCapacity());
    if (const auto updated = console.readLines(lines); updated and *updated) {
        for (const con::StyledLine & line : lines) {
            for (const con::StyledRun & run : line.getRuns()) {
                std::cout << run.getText();
            }
            std::cout << '\n';
        }
    }

    con::HistoryBuffer history;
    (void)history.reserve(console.getHistoryBufferCapacity());
    if (const auto updated = console.readHistory(history); updated and *updated) {
        std::cout << "History (newest first):\n";
        for (std::string_view entry : history | stdv::reverse) {
            std::cout << "  " << entry << '\n';
        }
    }
    return 0;
}
