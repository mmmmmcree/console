#if !LCF_TEST_USE_MODULES
    #include "library_under_test.h"
    #include <console/error.h>
    #include <console/utils/color.h>
    #include <console/utils/storage.h>
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdio>
#include <format>
#include <iostream>
#include <limits>
#include <memory_resource>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <variant>
#include <vector>

#if LCF_TEST_USE_MODULES
    #include "library_under_test.h"
#endif

namespace con = lcf::console;
namespace stdr = std::ranges;
namespace stdv = std::views;

namespace {

template <typename Target, typename... Args>
concept can_query_storage = requires(Args... args) { con::storage_requirements_of<Target>(args...); };

static_assert(not can_query_storage<con::Console> and not can_query_storage<con::ReadBuffer> and not can_query_storage<con::HistoryBuffer>);
static_assert(not can_query_storage<con::Console, std::size_t> and not can_query_storage<con::ReadBuffer, std::size_t> and not can_query_storage<con::HistoryBuffer, std::size_t>);
static_assert(not can_query_storage<con::ReadBuffer, con::ConsoleOptions> and not can_query_storage<con::Console, con::ReadBufferCapacity>);
static_assert(not can_query_storage<con::HistoryBuffer, con::ConsoleOptions> and not can_query_storage<con::HistoryBuffer, con::ReadBufferCapacity>);
static_assert(not can_query_storage<con::ReadBuffer, con::HistoryBufferCapacity> and not can_query_storage<char, con::HistoryBufferCapacity>);
static_assert(not can_query_storage<char, con::ConsoleOptions> and not can_query_storage<char, con::ReadBufferCapacity>);
static_assert(con::storage_requirements_of<char>(1024).getSizeBytes() == 1024u);
static_assert(con::storage_requirements_of<con::TextSegment>().getSizeBytes() == sizeof(con::TextSegment));

class CountingResource final : public std::pmr::memory_resource
{
public:
    explicit CountingResource(std::pmr::memory_resource * upstream) noexcept : m_upstream_p(upstream) {}
    std::size_t getAllocCount() const noexcept { return m_alloc_count.load(std::memory_order_relaxed); }
    void resetCounters() noexcept { m_alloc_count.store(0, std::memory_order_relaxed); }
private:
    void * do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        m_alloc_count.fetch_add(1u, std::memory_order_relaxed);
        return m_upstream_p->allocate(bytes, alignment);
    }
    void do_deallocate(void * p, std::size_t bytes, std::size_t alignment) override
    {
        m_upstream_p->deallocate(p, bytes, alignment);
    }
    bool do_is_equal(const std::pmr::memory_resource & other) const noexcept override { return this == &other; }
private:
    std::pmr::memory_resource * m_upstream_p = nullptr;
    std::atomic<std::size_t> m_alloc_count {0};
};

struct CountingWakeable
{
    void wake() noexcept { m_wakes.fetch_add(1, std::memory_order_relaxed); }
    std::atomic<int> m_wakes {0};
};

bool wait_for_condition(auto && pred, std::chrono::milliseconds timeout = std::chrono::milliseconds(1500))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) { return true; }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

std::string join_line_text(const con::StyledLine & line)
{
    std::string text;
    for (const auto & segment : line.getSegments()) { text.append(segment.getText()); }
    return text;
}

} // namespace

TEST(PublicApi, ConceptsColorPaletteAndOptions)
{
    static_assert(con::wakeable_c<con::Console>);
    static_assert(con::wakeable_c<CountingWakeable>);
    static_assert(con::wakeable_c<con::AnyWakeableRef>);
    static_assert(stdr::contiguous_range<con::ReadBuffer>);
    static_assert(stdr::random_access_range<con::ReadBuffer>);
    static_assert(stdr::sized_range<con::ReadBuffer>);
    static_assert(stdr::common_range<con::ReadBuffer>);
    static_assert(not stdr::borrowed_range<con::ReadBuffer>);
    static_assert(stdr::contiguous_range<con::HistoryBuffer>);
    static_assert(stdr::random_access_range<con::HistoryBuffer>);
    static_assert(stdr::sized_range<con::HistoryBuffer>);
    static_assert(stdr::common_range<con::HistoryBuffer>);
    static_assert(not stdr::borrowed_range<con::HistoryBuffer>);
    static_assert(std::is_aggregate_v<con::Rgb>);
    static_assert(std::is_aggregate_v<con::TextStyle>);
    static_assert(std::is_aggregate_v<con::TextSegment>);
    static_assert(std::is_aggregate_v<con::StyledLine>);
    static_assert(std::is_aggregate_v<con::InputState>);
    static_assert(std::is_aggregate_v<con::CompletionContext>);
    static_assert(std::is_aggregate_v<con::CompletionCandidate>);
    static_assert(std::is_aggregate_v<con::CompletionResult>);
    static_assert(std::is_aggregate_v<con::ConsoleSnapshot>);
    static_assert(std::is_aggregate_v<con::ReadBufferCapacity>);
    static_assert(std::is_aggregate_v<con::HistoryBufferCapacity>);
    static_assert(std::is_trivially_copyable_v<con::Color>);
    static_assert(std::is_enum_v<con::IndexedColor>);
    static_assert(std::same_as<std::underlying_type_t<con::IndexedColor>, std::uint8_t>);
    static_assert(not std::convertible_to<con::IndexedColor, std::uint8_t>);
    static_assert(not std::convertible_to<std::uint8_t, con::IndexedColor>);
    static_assert(not std::constructible_from<con::Color::value_t, std::uint8_t>);
    static_assert(not std::constructible_from<con::Color, std::uint8_t>);
    static_assert(con::xterm_color_to_rgb(196u) == con::Rgb {255u, 0u, 0u});
    static_assert(con::xterm_color_to_rgb(con::IndexedColor {196u}) == con::Rgb {255u, 0u, 0u});
    static_assert(con::xterm_color_to_rgb(232u) == con::Rgb {8u, 8u, 8u});
    static_assert(con::Color {10u, 20u, 30u}.getRgb() == con::Rgb {10u, 20u, 30u});
    static_assert(con::Color {con::Rgb {10u, 20u, 30u}} == con::Color {10u, 20u, 30u});
    static_assert(con::Color {con::Rgb {10u, 20u, 30u}}.getKind() == con::ColorKind::eRgb);
    static_assert(con::to_rgb(con::Rgb {10u, 20u, 30u}) == con::Rgb {10u, 20u, 30u});
    static_assert(con::resolve_rgb(con::Color {10u, 20u, 30u}, {}) == con::Rgb {10u, 20u, 30u});
    static_assert(con::to_rgb(con::IndexedColor {0u}) == con::xterm_color_to_rgb(0u));
    static_assert(con::Color {con::IndexedColor {0u}}.getIndex() == 0u);
    static_assert(con::Color {con::IndexedColor {7u}}.getKind() == con::ColorKind::eIndexed);
    static_assert(con::Color {con::IndexedColor {7u}}.getIndex() == 7u);
    static_assert(std::holds_alternative<con::IndexedColor>(con::Color {con::IndexedColor {7u}}.getValue()));
    static_assert(con::Color {con::Color::value_t {con::IndexedColor {7u}}} == con::Color {con::IndexedColor {7u}});
    static_assert(con::Color {}.getKind() == con::ColorKind::eDefault);
    static_assert(not con::Color {}.getIndex().has_value());
    static_assert(not con::Color {}.getRgb().has_value());
    static_assert(not con::to_rgb({}).has_value());
    static_assert(con::resolve_rgb({}, {1u, 2u, 3u}) == con::Rgb {1u, 2u, 3u});
    static_assert((con::StorageRequirements {16u, 8u} + con::StorageRequirements {4u, 0u}).getSizeBytes() == 20u);
    static_assert([]() constexpr {
        con::ConsoleOptions opts {};
        opts.setMaxLines(32u).addRedirectStreams(con::StandardStreamFlags::eAll).addFlags(con::ConsoleFlags::eNoInputEcho);
        return opts.getMaxLines() == 32u and opts.getRedirectStreams() == con::StandardStreamFlags::eAll;
    }());

    con::ConsoleOptions console_options {};
    EXPECT_EQ(console_options.getMaxLines(), con::config::k_default_max_lines);
    EXPECT_EQ(console_options.getRedirectStreams(), con::config::k_default_redirect_streams);
    EXPECT_EQ(console_options.getFlags(), con::config::k_default_console_flags);
    EXPECT_EQ(console_options.getFlags(), con::ConsoleFlags::eNone);
    EXPECT_FALSE(con::has_flags(console_options.getRedirectStreams(), con::StandardStreamFlags::eStdout));
    console_options.addRedirectStreams(con::StandardStreamFlags::eAll)
        .addFlags(con::ConsoleFlags::eNoInputEcho | con::ConsoleFlags::eNoHostOutput);
    EXPECT_TRUE(con::has_flags(console_options.getRedirectStreams(), con::StandardStreamFlags::eAll));
    EXPECT_TRUE(con::has_flags(console_options.getFlags(), con::ConsoleFlags::eNoInputEcho | con::ConsoleFlags::eNoHostOutput));
    EXPECT_FALSE(con::has_flags(console_options.getFlags(), con::ConsoleFlags::eNoHostInput));
    CountingWakeable output_wake {};
    CountingWakeable input_wake {};
    console_options.setWakeTarget(con::WakeTargetKind::eOutput, output_wake)
        .setWakeTarget(con::WakeTargetKind::eInput, input_wake);
    EXPECT_TRUE(static_cast<bool>(console_options.getWakeTarget(con::WakeTargetKind::eOutput)));
    EXPECT_TRUE(static_cast<bool>(console_options.getWakeTarget(con::WakeTargetKind::eInput)));
    EXPECT_EQ(console_options.getWakeTarget(con::WakeTargetKind::eOutput), con::AnyWakeableRef {output_wake});
    EXPECT_EQ(std::addressof(console_options.getMemoryResource()), std::pmr::get_default_resource());
    EXPECT_GT(con::storage_requirements_of<con::Console>(console_options).getSizeBytes(), 0u);
    EXPECT_GT(con::storage_requirements_of<con::ReadBuffer>(console_options.getReadBufferCapacity()).getSizeBytes(), 0u);
    EXPECT_GT(con::storage_requirements_of<con::HistoryBuffer>({16u, 1024u}).getSizeBytes(), 0u);
}

TEST(Error, CustomErrorCategoryAndCodes)
{
    const auto ec = con::make_error_code(con::errc::already_attached);
    EXPECT_TRUE(static_cast<bool>(ec));
    EXPECT_EQ(ec, con::errc::already_attached);
    EXPECT_STREQ(ec.category().name(), "lcf.console");
    EXPECT_FALSE(ec.message().empty());

    EXPECT_EQ(con::make_console(con::ConsoleOptions {}.setMaxLines(0)).error(), con::errc::invalid_argument);
    EXPECT_EQ(con::make_console(con::ConsoleOptions {}.setTextBufferBytes(0)).error(), con::errc::invalid_argument);
}

TEST(Memory, RejectsUnrepresentableSizes)
{
    constexpr auto huge = std::numeric_limits<std::size_t>::max();
    for (const auto & options : {con::ConsoleOptions {}.setMaxSegments(huge), con::ConsoleOptions {}.setTextBufferBytes(huge),
                                con::ConsoleOptions {}.setMaxInputBytes(huge), con::ConsoleOptions {}.setHistoryCapacity(huge)}) {
        const auto result = con::make_console(options);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error(), con::errc::invalid_argument);
    }
}

TEST(ReadBuffer, GrowingStoragePreservesViews)
{
    auto console = con::make_console();
    ASSERT_TRUE(console);
    console->writeLine(con::StreamKind::eStdout, "one\x1b[31mtwo");
    console->writeLine(con::StreamKind::eStdout, "");
    con::ReadBuffer snapshot;
    ASSERT_EQ(console->readLines(snapshot), true);
    EXPECT_FALSE(snapshot.reserve(console->getReadBufferCapacity()));
    EXPECT_EQ(console->readLines(snapshot), false);
    ASSERT_EQ(snapshot.front().getSegments().size(), 2u);
    EXPECT_EQ(snapshot.front().getSegments()[1].getText(), "two");
    EXPECT_TRUE(snapshot.back().getSegments().empty());
}

TEST(ReadBuffer, AllocationFailureReturnsErrorCode)
{
    auto console = con::make_console(con::ConsoleOptions {}.setMaxLines(16).setMaxSegments(32).setTextBufferBytes(1024));
    ASSERT_TRUE(console);
    console->writeLine(con::StreamKind::eStdout, std::string(512u, 'x'));

    // Reserve enough for empty-container debug proxy overhead, but far less than the 512-byte line payload.
    std::array<std::byte, 64> tiny_storage {};
    std::pmr::monotonic_buffer_resource tiny_mono {tiny_storage.data(), tiny_storage.size(), std::pmr::null_memory_resource()};
    con::ReadBuffer tiny_buffer {tiny_mono};
    EXPECT_EQ(tiny_buffer.reserve(console->getReadBufferCapacity()), con::errc::allocation_failed);
    const auto failed_sync = console->readLines(tiny_buffer);
    ASSERT_FALSE(failed_sync.has_value());
    EXPECT_EQ(failed_sync.error(), con::errc::allocation_failed);
    EXPECT_TRUE(tiny_buffer.empty());
}

TEST(HistoryBuffer, GrowingStorageMoveAndAllocationFailure)
{
    auto console = con::make_console(con::ConsoleOptions {}.setHistoryCapacity(16).setMaxInputBytes(1024));
    ASSERT_TRUE(console);

    con::HistoryBuffer history;
    EXPECT_EQ(console->readHistory(history), true);
    EXPECT_TRUE(history.empty());
    EXPECT_EQ(console->readHistory(history), false);

    console->pushHistory("/help");
    console->pushHistory("/log info hello");
    console->pushHistory("/colors");
    ASSERT_EQ(console->readHistory(history), true);
    EXPECT_EQ(console->readHistory(history), false);
    ASSERT_EQ(history.size(), 3u);
    EXPECT_EQ(history.front(), "/help");
    EXPECT_EQ(history.back(), "/colors");
    EXPECT_FALSE(history.reserve(console->getHistoryBufferCapacity()));
    EXPECT_EQ(history[0], "/help");
    EXPECT_EQ(history[1], "/log info hello");
    EXPECT_EQ(history[2], "/colors");

    const auto reversed = history | stdv::reverse | stdr::to<std::vector>();
    ASSERT_EQ(reversed.size(), 3u);
    EXPECT_EQ(reversed[0], "/colors");
    EXPECT_EQ(reversed[1], "/log info hello");
    EXPECT_EQ(reversed[2], "/help");
    EXPECT_EQ(*history.rbegin(), "/colors");

    con::HistoryBuffer moved_history;
    moved_history = std::move(history);
    ASSERT_EQ(moved_history.size(), 3u);
    EXPECT_EQ(moved_history[1], "/log info hello");

    // Mutating console while iterating a HistoryBuffer must never deadlock or disturb the detached snapshot.
    for (std::string_view entry : moved_history) {
        console->writeLine(con::StreamKind::eSystem, entry);
    }
    console->pushHistory("/quit");
    EXPECT_EQ(moved_history.size(), 3u);
    EXPECT_EQ(console->readHistory(moved_history), true);
    ASSERT_EQ(moved_history.size(), 4u);
    EXPECT_EQ(moved_history.back(), "/quit");

    // Reserve enough for empty-container debug proxy overhead, but far less than the 512-byte history entry.
    console->pushHistory(std::string(512u, 'h'));
    std::array<std::byte, 64> tiny_storage {};
    std::pmr::monotonic_buffer_resource tiny_mono {tiny_storage.data(), tiny_storage.size(), std::pmr::null_memory_resource()};
    con::HistoryBuffer tiny_history {tiny_mono};
    EXPECT_EQ(tiny_history.reserve(console->getHistoryBufferCapacity()), con::errc::allocation_failed);
    const auto failed_history = console->readHistory(tiny_history);
    ASSERT_FALSE(failed_history.has_value());
    EXPECT_EQ(failed_history.error(), con::errc::allocation_failed);
    EXPECT_TRUE(tiny_history.empty());
}

TEST(LineEditor, EmptyEntryCannotHideOverwrittenText)
{
    auto console = con::make_console(con::ConsoleOptions {}.setMaxInputBytes(256).setSubmittedQueueCapacity(4));
    ASSERT_TRUE(console);
    const std::string latest(100, 'b');
    EXPECT_FALSE(console->submitLine(""));
    EXPECT_FALSE(console->submitLine(std::string(200, 'a')));
    EXPECT_FALSE(console->submitLine(latest));
    EXPECT_EQ(console->tryPopSubmittedLine(), latest);
    EXPECT_FALSE(console->tryPopSubmittedLine());
}

TEST(LineEditor, ThrowingCallbackCopiesDoNotTerminate)
{
    struct Callback {
        Callback() = default;
        Callback(Callback &&) = default;
        Callback(const Callback &) { throw 1; }
        void operator()(std::string_view) const {}
    };
    auto console = con::make_console();
    ASSERT_TRUE(console);
    console->setLineCallback(Callback {});
    console->setInputText("input");
    console->applyAction(con::EditAction::eSubmit);
    EXPECT_EQ(console->tryPopSubmittedLine(), "input");
}

TEST(LineEditor, ReentrantSubmissionPreservesLongInput)
{
    auto console = con::make_console(con::ConsoleOptions {}.setMaxInputBytes(1024));
    ASSERT_TRUE(console);
    const std::string outer(900, 'x');
    const std::string inner(800, 'y');
    console->setLineCallback([&](std::string_view line) {
        if (line == inner) { return; }
        console->setInputText(inner);
        console->applyAction(con::EditAction::eSubmit);
        EXPECT_EQ(line, outer);
    });
    console->setInputText(outer);
    console->applyAction(con::EditAction::eSubmit);
    EXPECT_EQ(console->tryPopSubmittedLine(), outer);
    EXPECT_EQ(console->tryPopSubmittedLine(), inner);
}

TEST(Memory, FixedPmrResourceZeroSteadyStateAllocations)
{
    con::ConsoleOptions console_options;
    console_options.setMaxLines(64).setMaxSegments(256).setTextBufferBytes(8192).setHistoryCapacity(16).setMaxInputBytes(1024).setSubmittedQueueCapacity(16);

    const auto read_buffer_capacity = console_options.getReadBufferCapacity();
    const auto req = con::storage_requirements_of<con::Console>(console_options) +
        con::storage_requirements_of<con::ReadBuffer>(read_buffer_capacity);
    std::vector<std::byte> storage(req.getSizeBytes());
    std::pmr::monotonic_buffer_resource mono {storage.data(), storage.size(), std::pmr::null_memory_resource()};
    CountingResource counting {&mono};
    console_options.setMemoryResource(counting);

    con::ReadBuffer read_buffer {counting};
    EXPECT_EQ(std::addressof(read_buffer.getMemoryResource()), &counting);
    auto expected_console = con::make_console(std::move(console_options));
    ASSERT_TRUE(expected_console.has_value()) << expected_console.error().message();
    auto console = std::move(*expected_console);
    EXPECT_EQ(console.getReadBufferCapacity(), read_buffer_capacity);
    ASSERT_FALSE(read_buffer.reserve(console.getReadBufferCapacity()));

    const auto history_req = con::storage_requirements_of<con::HistoryBuffer>(console.getHistoryBufferCapacity());
    std::vector<std::byte> history_storage(history_req.getSizeBytes());
    std::pmr::monotonic_buffer_resource history_mono {history_storage.data(), history_storage.size(), std::pmr::null_memory_resource()};
    CountingResource history_counting {&history_mono};
    con::HistoryBuffer history_buffer {history_counting};
    EXPECT_EQ(std::addressof(history_buffer.getMemoryResource()), &history_counting);
    ASSERT_FALSE(history_buffer.reserve(console.getHistoryBufferCapacity()));
    EXPECT_GT(counting.getAllocCount(), 0u);
    counting.resetCounters();
    history_counting.resetCounters();

    for (int i = 0; i < 400; ++i) {
        console.write(con::StreamKind::eStdout, "\x1b[38;2;100;200;255mline \x1b[1msteady\x1b[0m\n");
    }
    console.write(con::StreamKind::eStdout, "step 1\rstep 2\rstep 3\n");
    console.feedText("hello ");
    console.feedText("world");
    console.applyAction(con::EditAction::eDeleteBackChar);
    console.submitLine("status");
    EXPECT_EQ(console.tryPopSubmittedLine(), "status");
    EXPECT_EQ(console.readLines(read_buffer), true);
    EXPECT_EQ(console.readLines(read_buffer), false);
    std::size_t visited = 0;
    for (const auto & line : read_buffer) {
        visited += line.getSegments().size();
    }
    std::size_t reversed_count = 0;
    for (const auto & line : read_buffer | stdv::reverse) {
        (void)line;
        ++reversed_count;
    }
    EXPECT_GT(visited, 0u);
    EXPECT_EQ(reversed_count, console.getSnapshot().getLineCount());
    EXPECT_EQ(console.copyInputState().getText(), "hello worl");
    EXPECT_FALSE(console.setInputPrompt("plan> "));
    EXPECT_EQ(console.copyInputState().getPrompt(), "plan> ");
    const std::string long_input(1024, 'x');
    console.setInputText(long_input);
    console.replaceInputRange(0u, 4u, "yyyy");
    console.applyAction(con::EditAction::eSubmit);
    EXPECT_EQ(console.tryPopSubmittedLine(), "yyyy" + std::string(1020, 'x'));
    EXPECT_EQ(console.readHistory(history_buffer), true);
    EXPECT_EQ(console.readHistory(history_buffer), false);
    EXPECT_EQ(history_buffer.size(), 2u);
    EXPECT_EQ(counting.getAllocCount(), 0u);
    EXPECT_EQ(history_counting.getAllocCount(), 0u);
}

TEST(AnsiParser, ColorsAttributesSplitSequencesProgressOverwriteAndClear)
{
    auto expected_console = con::make_console(con::ConsoleOptions {}.setMaxLines(32).setTextBufferBytes(4096));
    ASSERT_TRUE(expected_console.has_value());
    auto console = std::move(*expected_console);

    console.write(con::StreamKind::eStdout, "\x1b[1;38;2;12;34");
    console.write(con::StreamKind::eStdout, ";56mRGB\x1b[0m plain\n");
    console.write(con::StreamKind::eStdout, "Loading 10%\rLoading 50%\rLoading 100%\n");

    con::ReadBuffer read_buf;
    ASSERT_EQ(console.readLines(read_buf), true);
    EXPECT_EQ(console.readLines(read_buf), false);
    ASSERT_EQ(read_buf.size(), 2u);
    EXPECT_EQ(join_line_text(read_buf[0]), "RGB plain");
    EXPECT_EQ(join_line_text(read_buf[1]), "Loading 100%");

    const auto line0_styles = read_buf[0].getSegments() | stdv::transform(&con::TextSegment::getStyle) | stdr::to<std::vector>();
    ASSERT_EQ(line0_styles.size(), 2u);
    EXPECT_TRUE(line0_styles[0].isBold());
    EXPECT_EQ(line0_styles[0].getForeground(), con::Color(12u, 34u, 56u));
    EXPECT_TRUE(line0_styles[1].getForeground().isDefault());

    // Verify random access, reverse view, move stability, and lock-free mutation during read.
    {
        EXPECT_EQ(read_buf.front().getSegments().front().getText(), "RGB");
        EXPECT_EQ(read_buf.back().getSegments().back().getText(), "Loading 100%");
        const auto rev_seqs = read_buf | stdv::reverse | stdv::transform(&con::StyledLine::getSequence) | stdr::to<std::vector>();
        ASSERT_EQ(rev_seqs.size(), 2u);
        EXPECT_GT(rev_seqs[0], rev_seqs[1]);

        con::ReadBuffer moved_buf;
        moved_buf = std::move(read_buf);
        ASSERT_EQ(moved_buf.size(), 2u);
        EXPECT_EQ(moved_buf.front().getSegments().front().getText(), "RGB");
        // Mutating console while holding moved_buf must not deadlock or disturb the detached snapshot.
        console.writeLine(con::StreamKind::eStdout, "concurrent-ok");
        EXPECT_EQ(moved_buf.size(), 2u);
        EXPECT_EQ(moved_buf.back().getSegments().back().getText(), "Loading 100%");
        EXPECT_EQ(console.readLines(moved_buf), true);
        EXPECT_EQ(moved_buf.size(), 3u);
    }

    console.write(con::StreamKind::eStdout, "\x1b[2Jafter-clear\n");
    ASSERT_EQ(console.readLines(read_buf), true);
    ASSERT_EQ(read_buf.size(), 1u);
    EXPECT_EQ(join_line_text(read_buf[0]), "after-clear");

    // Verify SGR flags set/clear, standard/bright/256/RGB fg+bg, OSC BEL/ST, private CSI, and ESC[K/3J.
    console.clear(con::ConsoleClearFlags::eOutput);
    console.write(con::StreamKind::eStdout, "\x1b]0;Window Title\x07\x1b]2;Title ST\x1b\\\x1b[?25l");
    console.write(con::StreamKind::eStdout, "\x1b[1;2;3;4;7;9;31;42mA\x1b[22;23;24;27;29;91;104mB\x1b[38;5;200;48;2;1;2;3mC\x1b[39;49mD\x1b[mE\n");
    ASSERT_EQ(console.readLines(read_buf), true);
    ASSERT_EQ(read_buf.size(), 1u);
    EXPECT_EQ(join_line_text(read_buf[0]), "ABCDE");

    const auto sgr_styles = read_buf[0].getSegments() | stdv::transform(&con::TextSegment::getStyle) | stdr::to<std::vector>();
    ASSERT_EQ(sgr_styles.size(), 4u); // D and E share default style and coalesce into one segment.
    EXPECT_TRUE(sgr_styles[0].isBold() and sgr_styles[0].isDim() and sgr_styles[0].isItalic());
    EXPECT_TRUE(sgr_styles[0].isUnderlined() and sgr_styles[0].isInverse() and sgr_styles[0].isStrikethrough());
    EXPECT_EQ(sgr_styles[0].getForeground(), con::Color {con::IndexedColor {1u}});
    EXPECT_EQ(sgr_styles[0].getBackground(), con::Color {con::IndexedColor {2u}});

    EXPECT_EQ(sgr_styles[1].getFlags(), con::TextStyleFlags::eNone);
    EXPECT_EQ(sgr_styles[1].getForeground(), con::Color {con::IndexedColor {9u}});
    EXPECT_EQ(sgr_styles[1].getBackground(), con::Color {con::IndexedColor {12u}});

    EXPECT_EQ(sgr_styles[2].getForeground(), con::Color {con::IndexedColor {200u}});
    EXPECT_EQ(sgr_styles[2].getBackground(), con::Color(1u, 2u, 3u));

    EXPECT_TRUE(sgr_styles[3].getForeground().isDefault());
    EXPECT_TRUE(sgr_styles[3].getBackground().isDefault());

    console.write(con::StreamKind::eStdout, "wipe-me\x1b[2Kkept\n");
    ASSERT_EQ(console.readLines(read_buf), true);
    ASSERT_EQ(read_buf.size(), 2u);
    EXPECT_EQ(join_line_text(read_buf[1]), "kept");
    console.write(con::StreamKind::eStdout, "\x1b[3Jfresh\n");
    ASSERT_EQ(console.readLines(read_buf), true);
    ASSERT_EQ(read_buf.size(), 1u);
    EXPECT_EQ(join_line_text(read_buf[0]), "fresh");

    console.clear(con::ConsoleClearFlags::eOutput);
    console.write(con::StreamKind::eStdout, "\x1b[38;5;999");
    console.write(con::StreamKind::eStdout, "999mA\x1b[0;0;0;0;0;0;0;0;0;0;0;0;0;0;0;31;32mB\x1b[32;mC");
    ASSERT_EQ(console.readLines(read_buf), true);
    ASSERT_EQ(read_buf.size(), 1u);
    const auto segments = read_buf.front().getSegments();
    ASSERT_EQ(segments.size(), 3u);
    EXPECT_EQ(segments[0].getStyle().getForeground(), con::Color {con::IndexedColor {255u}});
    EXPECT_EQ(segments[1].getStyle().getForeground(), con::Color {con::IndexedColor {1u}});
    EXPECT_TRUE(segments[2].getStyle().getForeground().isDefault());
}

TEST(LineEditor, Utf8NavigationActionsHistoryAndRangeReplace)
{
    CountingWakeable input_wake {};
    auto expected_console = con::make_console(
        con::ConsoleOptions {}.setHistoryCapacity(8).setWakeTarget(con::WakeTargetKind::eInput, input_wake));
    ASSERT_TRUE(expected_console.has_value());
    auto console = std::move(*expected_console);

    console.feedText("a中😀b");
    console.applyAction(con::EditAction::eCursorLeft);
    console.applyAction(con::EditAction::eDeleteBackChar);
    const con::InputState edited_state = console.copyInputState();
    EXPECT_EQ(edited_state.getText(), "a中b");
    EXPECT_EQ(edited_state.getCursorByteOffset(), 4u);
    EXPECT_FALSE(edited_state.getHistoryIndex().has_value());

    console.applyAction(con::EditAction::eSubmit);
    EXPECT_EQ(console.copyInputState().getText(), "");

    // Word navigation, range replacement, cursor clamping, and word/line deletion.
    console.feedText("/log   war msg");
    console.setInputCursor(8u); // inside "war"
    console.replaceInputRange(7u, 10u, "warn");
    EXPECT_EQ(console.copyInputState().getText(), "/log   warn msg");
    EXPECT_EQ(console.copyInputState().getCursorByteOffset(), 11u);
    console.applyAction(con::EditAction::eWordRight);
    EXPECT_EQ(console.copyInputState().getCursorByteOffset(), 15u);
    console.applyAction(con::EditAction::eDeleteBackWord);
    EXPECT_EQ(console.copyInputState().getText(), "/log   warn ");
    console.applyAction(con::EditAction::eWordLeft);
    EXPECT_EQ(console.copyInputState().getCursorByteOffset(), 7u);
    console.applyAction(con::EditAction::eDeleteToLineEnd);
    EXPECT_EQ(console.copyInputState().getText(), "/log   ");
    console.applyAction(con::EditAction::eInsertNewline);
    EXPECT_EQ(console.copyInputState().getText(), "/log   \n");
    console.setInputText("/help");
    console.applyAction(con::EditAction::eSubmit);
    const auto snap = console.getSnapshot();
    EXPECT_EQ(snap.getHistoryCount(), 2u);
    EXPECT_EQ(input_wake.m_wakes.load(), 2);
    EXPECT_EQ(snap.getPendingSubmittedLineCount(), 2u);

    EXPECT_EQ(console.tryPopSubmittedLine(), "a中b");
    EXPECT_EQ(console.tryPopSubmittedLine(), "/help");
    EXPECT_EQ(console.tryPopSubmittedLine(), std::nullopt);

    // Verify empty submission still enqueues an empty line.
    console.applyAction(con::EditAction::eSubmit);
    EXPECT_EQ(console.tryPopSubmittedLine(), "");

    console.feedText("draft");
    console.applyAction(con::EditAction::eHistoryPrev);
    EXPECT_EQ(console.copyInputState().getText(), "/help");
    // Unchanged setInputText must not wipe history navigation index.
    console.setInputText("/help");
    console.applyAction(con::EditAction::eHistoryPrev);
    EXPECT_EQ(console.copyInputState().getText(), "a中b");
    console.applyAction(con::EditAction::eHistoryNext);
    EXPECT_EQ(console.copyInputState().getText(), "/help");
    console.applyAction(con::EditAction::eHistoryNext);
    EXPECT_EQ(console.copyInputState().getText(), "draft");

    // Verify UTF-8 boundary truncation and StringRing wraparound eviction + empty submission.
    auto bounded = con::make_console(
        con::ConsoleOptions {}.setMaxInputBytes(5).setHistoryCapacity(2).setSubmittedQueueCapacity(2));
    ASSERT_TRUE(bounded.has_value());
    bounded->feedText("a中b"); // "a" (1) + "中" (3) + "b" (1) = 5 bytes
    EXPECT_EQ(bounded->copyInputState().getText(), "a中b");
    bounded->setInputText("a中😀"); // "a" (1) + "中" (3) + "😀" (4) -> truncates cleanly before "😀"
    EXPECT_EQ(bounded->copyInputState().getText(), "a中");
    bounded->clear(con::ConsoleClearFlags::eInput);
    EXPECT_EQ(bounded->copyInputState().getText(), "");

    bounded->submitLine("");
    bounded->submitLine("first");
    bounded->submitLine("second"); // evicts empty line due to capacity 2
    EXPECT_EQ(bounded->getSnapshot().getPendingSubmittedLineCount(), 2u);
    con::ReadBuffer bounded_lines;
    ASSERT_EQ(bounded->readLines(bounded_lines), true);
    ASSERT_EQ(bounded_lines.size(), 3u);
    EXPECT_EQ(join_line_text(bounded_lines[1u]), "> first");
    EXPECT_EQ(bounded->tryPopSubmittedLine(), "first");
    EXPECT_EQ(bounded->tryPopSubmittedLine(), "second");
    EXPECT_EQ(bounded->tryPopSubmittedLine(), std::nullopt);

    bounded->addFlags(con::ConsoleFlags::eNoInputEcho);
    bounded->submitLine("quiet");
    EXPECT_EQ(bounded->getSnapshot().getLineCount(), 3u);
    EXPECT_EQ(bounded->tryPopSubmittedLine(), "quiet");
}

TEST(ExtensionProtocols, CompletionHistoryPromptAndInterrupt)
{
    CountingWakeable output_wake {};
    auto expected_console = con::make_console(
        con::ConsoleOptions {}.setHistoryCapacity(8).setWakeTarget(con::WakeTargetKind::eOutput, output_wake));
    ASSERT_TRUE(expected_console.has_value());
    auto console = std::move(*expected_console);

    // Seed history and verify snapshot order, reverse iteration, and unchanged fast-path.
    console.pushHistory("/help");
    console.pushHistory("/log info hello");
    console.pushHistory("/colors");
    con::HistoryBuffer history;
    ASSERT_EQ(console.readHistory(history), true);
    EXPECT_EQ(console.readHistory(history), false);
    ASSERT_EQ(history.size(), 3u);
    EXPECT_EQ(history[0], "/help");
    EXPECT_EQ(history[1], "/log info hello");
    EXPECT_EQ(history[2], "/colors");

    // Completion provider reentrantly queries history + snapshot and returns inline hint + token candidates.
    con::HistoryBuffer provider_history;
    console.setCompletionProvider([&console, &provider_history](con::CompletionContext ctx) -> con::CompletionResult {
        console.getSnapshot();
        con::CompletionResult result {};
        const std::string_view prefix = ctx.getInput().substr(0u, ctx.getCursorByteOffset());
        if (not prefix.empty() and ctx.getCursorByteOffset() == ctx.getInput().size() and console.readHistory(provider_history)) {
            for (std::string_view entry : provider_history | stdv::reverse) {
                if (entry.size() > prefix.size() and entry.starts_with(prefix)) {
                    result.m_inline_hint.assign(entry.substr(prefix.size()));
                    break;
                }
            }
        }
        if (prefix == "/log w") {
            result.m_candidates.push_back(con::CompletionCandidate {
                .m_replace_begin = 5u,
                .m_replace_end = 6u,
                .m_insert_text = "warn",
                .m_description = "Warning level",
            });
        }
        return result;
    });

    console.setInputText("/log i");
    const con::CompletionResult hint_result = console.queryCompletions();
    EXPECT_EQ(hint_result.getInlineHint(), "nfo hello");
    EXPECT_TRUE(hint_result.getCandidates().empty());

    console.setInputText("/log w");
    const con::CompletionResult cand_result = console.queryCompletions();
    ASSERT_EQ(cand_result.getCandidates().size(), 1u);
    const auto & cand = cand_result.getCandidates().front();
    EXPECT_EQ(cand.getLabel(), "warn");
    EXPECT_EQ(cand.getDescription(), "Warning level");
    console.replaceInputRange(cand.getReplaceBegin(), cand.getReplaceEnd(), cand.getInsertText());
    EXPECT_EQ(console.copyInputState().getText(), "/log warn");

    // Dynamic prompt updates InputState, wakes output, and takes effect on echoed submissions.
    const int wakes_before_prompt = output_wake.m_wakes.load();
    EXPECT_FALSE(console.setInputPrompt("agy> "));
    EXPECT_GT(output_wake.m_wakes.load(), wakes_before_prompt);
    EXPECT_EQ(console.copyInputState().getPrompt(), "agy> ");
    EXPECT_FALSE(console.submitLine("/help"));
    con::ReadBuffer lines;
    ASSERT_EQ(console.readLines(lines), true);
    ASSERT_FALSE(lines.empty());
    EXPECT_EQ(join_line_text(lines.back()), "agy> /help");

    // Interrupt callback executes outside internal locks so callbacks can safely write to Console.
    int interrupts = 0;
    console.setInterruptCallback([&] {
        ++interrupts;
        console.writeLine(con::StreamKind::eSystem, "interrupted");
    });
    console.triggerInterrupt();
    EXPECT_EQ(interrupts, 1);
    ASSERT_EQ(console.readLines(lines), true);
    EXPECT_EQ(join_line_text(lines.back()), "interrupted");

    // Throwing providers and interrupt callbacks must never terminate.
    console.setCompletionProvider([](con::CompletionContext) -> con::CompletionResult { throw 1; });
    EXPECT_TRUE(console.queryCompletions().isEmpty());
    console.setInterruptCallback([] { throw 1; });
    console.triggerInterrupt();

    // Prompt growth beyond fixed PMR budget reports errc::allocation_failed without throwing.
    con::ConsoleOptions tight_options {};
    tight_options.setMaxLines(8).setMaxSegments(16).setTextBufferBytes(256).setHistoryCapacity(4).setMaxInputBytes(64).setSubmittedQueueCapacity(4);
    const auto req = con::storage_requirements_of<con::Console>(tight_options);
    std::vector<std::byte> storage(req.getSizeBytes());
    std::pmr::monotonic_buffer_resource mono {storage.data(), storage.size(), std::pmr::null_memory_resource()};
    tight_options.setMemoryResource(mono);
    auto tight_console = con::make_console(tight_options);
    ASSERT_TRUE(tight_console.has_value());
    EXPECT_EQ(tight_console->setInputPrompt(std::string(4096u, '>')), con::errc::allocation_failed);
}

TEST(IoPump, WaitAndWaitUntilWakeOnWakeAndStop)
{
    auto expected_console = con::make_console();
    ASSERT_TRUE(expected_console.has_value());
    auto console = std::move(*expected_console);

    EXPECT_FALSE(console.drainReadyIo());
    EXPECT_TRUE(console.canWait());

    // Bounded waitUntil returns promptly when deadline elapses.
    const auto deadline_start = con::Console::clock_t::now();
    EXPECT_FALSE(console.waitUntil(deadline_start + std::chrono::milliseconds(20)));
    EXPECT_LT(con::Console::clock_t::now() - deadline_start, std::chrono::milliseconds(1000));

    // Unbounded wait() wakes promptly on wake().
    std::atomic<bool> entered_wait {false};
    std::atomic<bool> woke_quickly {false};
    std::thread driver_thread([&] {
        const auto start = con::Console::clock_t::now();
        entered_wait.store(true, std::memory_order_release);
        console.wait();
        woke_quickly.store(con::Console::clock_t::now() - start < std::chrono::milliseconds(1000), std::memory_order_release);
    });

    while (not entered_wait.load(std::memory_order_acquire)) { std::this_thread::yield(); }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    console.wake();
    driver_thread.join();
    EXPECT_TRUE(woke_quickly.load(std::memory_order_acquire));

    CountingWakeable output_wake {};
    console.setWakeTarget(con::WakeTargetKind::eOutput, output_wake);
    console.writeLine(con::StreamKind::eStdout, "wake-check");
    EXPECT_EQ(output_wake.m_wakes.load(), 1);
    console.setWakeTarget(con::WakeTargetKind::eOutput, nullptr);
    console.writeLine(con::StreamKind::eStdout, "wake-cleared");
    EXPECT_EQ(output_wake.m_wakes.load(), 1);

    console.wake();
    EXPECT_FALSE(console.canWait());
    EXPECT_FALSE(console.drainReadyIo());
    EXPECT_TRUE(console.canWait());

    console.requestStop();
    EXPECT_TRUE(console.isStopRequested());
    EXPECT_FALSE(console.canWait());
    EXPECT_FALSE(console.drainReadyIo());
}

TEST(IoRedirect, CooperativeZeroThreadPumpCapturesStreamsAndFeedsStdCin)
{
    CountingWakeable output_wake {};
    con::ConsoleOptions console_options;
    console_options.addFlags(con::ConsoleFlags::eNoHostOutput | con::ConsoleFlags::eNoHostInput)
        .setWakeTarget(con::WakeTargetKind::eOutput, output_wake);
    auto expected_console = con::make_console(std::move(console_options));
    ASSERT_TRUE(expected_console.has_value());
    auto console = std::move(*expected_console);

    EXPECT_EQ(console.attachStandardStreams(con::StandardStreamFlags::eNone), con::errc::invalid_argument);
    ASSERT_FALSE(static_cast<bool>(console.attachStandardStreams(con::StandardStreamFlags::eAll)));
    EXPECT_EQ(console.getAttachedStandardStreams(), con::StandardStreamFlags::eAll);
    EXPECT_EQ(console.getSnapshot().getAttachedStandardStreams(), con::StandardStreamFlags::eAll);
    EXPECT_TRUE(con::has_flags(console.getFlags(), con::ConsoleFlags::eNoHostOutput | con::ConsoleFlags::eNoHostInput));
    EXPECT_FALSE(con::has_flags(console.getFlags(), con::ConsoleFlags::eNoInputEcho));
    EXPECT_EQ(console.attachStandardStreams(con::StandardStreamFlags::eAll), con::errc::already_attached);

    // No explicit std::flush needed: attachStandardStreams configures unbuffered stdout/stderr.
    std::cout << "stdout-banner\n";
    std::cerr << "stderr-notice\n";

    // Wait via platform wait/drainReadyIo with ZERO background console threads.
    bool drained_any = false;
    ASSERT_TRUE(wait_for_condition([&] {
        if (console.drainReadyIo()) { drained_any = true; }
        return console.getSnapshot().getLineCount() >= 2u;
    }));
    EXPECT_TRUE(drained_any);
    EXPECT_GT(output_wake.m_wakes.load(), 0);

    std::string received_from_cin;
    std::atomic<bool> reader_done {false};
    std::thread cli_thread([&] {
        std::string line;
        if (std::getline(std::cin, line)) {
            received_from_cin = line;
            std::cout << "\x1b[32mCLI got: " << line << "\x1b[0m\n";
        }
        reader_done.store(true, std::memory_order_release);
    });

    ASSERT_FALSE(static_cast<bool>(console.submitLine("/ping 42")));
    ASSERT_TRUE(wait_for_condition([&] {
        console.drainReadyIo();
        return reader_done.load(std::memory_order_acquire);
    }));
    cli_thread.join();
    EXPECT_EQ(received_from_cin, "/ping 42");

    con::ReadBuffer captured_lines;
    ASSERT_TRUE(wait_for_condition([&] {
        console.drainReadyIo();
        EXPECT_TRUE(console.readLines(captured_lines).has_value());
        return stdr::any_of(captured_lines, [](const con::StyledLine & line) {
            return join_line_text(line) == "CLI got: /ping 42";
        });
    }));

    bool saw_stdout = false;
    bool saw_stderr = false;
    bool saw_echo = false;
    for (const auto & line : captured_lines) {
        const std::string full = join_line_text(line);
        if (full == "stdout-banner" and line.getStreamKind() == con::StreamKind::eStdout) { saw_stdout = true; }
        if (full == "stderr-notice" and line.getStreamKind() == con::StreamKind::eStderr) { saw_stderr = true; }
        if (full == "> /ping 42" and line.getStreamKind() == con::StreamKind::eInputEcho) { saw_echo = true; }
    }
    EXPECT_TRUE(saw_stdout);
    EXPECT_TRUE(saw_stderr);
    EXPECT_TRUE(saw_echo);

    console.detachStandardStreams();
    EXPECT_EQ(console.getAttachedStandardStreams(), con::StandardStreamFlags::eNone);
}

TEST(IoRedirect, ExternalDriverThreadDrainsHighVolumeFloodNoDeadlock)
{
    con::ConsoleOptions console_options;
    console_options.setMaxLines(64).setMaxSegments(256).setTextBufferBytes(16384).addFlags(con::ConsoleFlags::eNoHostOutput);
    auto expected_console = con::make_console(std::move(console_options));
    ASSERT_TRUE(expected_console.has_value());
    auto console = std::move(*expected_console);
    ASSERT_FALSE(static_cast<bool>(console.attachStandardStreams(con::StandardStreamFlags::eStdout)));

    // Drive Console externally from a dedicated thread via drainReadyIo() + wait().
    std::thread driver_thread([&] {
        while (not console.isStopRequested()) {
            console.drainReadyIo();
            if (console.canWait()) { console.wait(); }
        }
        console.drainReadyIo();
    });

    for (int i = 0; i < 4000; ++i) {
        std::cout << std::format("flood-line-{:04d} payload-0123456789abcdef0123456789abcdef\n", i);
    }
    std::cout << "flood-sentinel-end\n";

    con::ReadBuffer flood_lines;
    ASSERT_TRUE(wait_for_condition([&] {
        EXPECT_TRUE(console.readLines(flood_lines).has_value());
        return not flood_lines.empty() and join_line_text(flood_lines.back()) == "flood-sentinel-end";
    }, std::chrono::milliseconds(3000)));
    EXPECT_LE(console.getSnapshot().getLineCount(), 64u);

    console.requestStop();
    driver_thread.join();
    console.detachStandardStreams();
}

namespace {

struct TestFdTraits
{
    static inline int s_closed_count = 0;
    static inline int s_last_closed = -1;
    static constexpr int invalid() noexcept { return -1; }
    static constexpr bool isValid(int fd) noexcept { return fd >= 0; }
    static void close(int fd) noexcept
    {
        ++s_closed_count;
        s_last_closed = fd;
    }
};

} // namespace

TEST(UniqueHandle, OwnsCustomSentinelAndMatchesPointerSizeForConsole)
{
    static_assert(sizeof(con::Console) == sizeof(void *));
    static_assert(sizeof(con::UniqueHandle<int, TestFdTraits>) == sizeof(int));

    TestFdTraits::s_closed_count = 0;
    TestFdTraits::s_last_closed = -1;
    {
        con::UniqueHandle<int, TestFdTraits> empty {};
        EXPECT_FALSE(static_cast<bool>(empty));
        EXPECT_EQ(empty.get(), -1);

        con::UniqueHandle<int, TestFdTraits> h1 {42};
        EXPECT_TRUE(static_cast<bool>(h1));
        EXPECT_EQ(h1.get(), 42);

        con::UniqueHandle<int, TestFdTraits> h2 {std::move(h1)};
        EXPECT_FALSE(static_cast<bool>(h1));
        EXPECT_EQ(h2.get(), 42);

        h2.reset(42); // self-reset must not close
        EXPECT_EQ(TestFdTraits::s_closed_count, 0);

        h2.reset(7);
        EXPECT_EQ(TestFdTraits::s_closed_count, 1);
        EXPECT_EQ(TestFdTraits::s_last_closed, 42);
    }
    EXPECT_EQ(TestFdTraits::s_closed_count, 2);
    EXPECT_EQ(TestFdTraits::s_last_closed, 7);
}
