#include "library_under_test.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <format>
#include <iostream>
#include <memory_resource>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace con = lcf::console;

namespace {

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

} // namespace

TEST(PublicApi, VersionConceptsColorPaletteAndOptions)
{
    EXPECT_EQ(con::version(), 1);
    static_assert(con::wakeable_c<CountingWakeable>);
    static_assert(std::is_aggregate_v<con::Rgb>);
    static_assert(std::is_aggregate_v<con::Color>);
    static_assert(std::is_aggregate_v<con::TextStyle>);
    static_assert(std::is_aggregate_v<con::StyledRun>);
    static_assert(std::is_aggregate_v<con::StyledLine>);
    static_assert(std::is_aggregate_v<con::InputStateView>);
    static_assert(con::Color::xterm_color_to_rgb(196u) == con::Rgb {255u, 0u, 0u});
    static_assert(con::Color::xterm_color_to_rgb(232u) == con::Rgb {8u, 8u, 8u});
    static_assert(con::Color::rgb(10u, 20u, 30u).resolveRgb({}) == con::Rgb {10u, 20u, 30u});
    static_assert(con::Color::default_color().resolveRgb({1u, 2u, 3u}) == con::Rgb {1u, 2u, 3u});

    const con::ConsoleOptions opts {};
    EXPECT_EQ(opts.getMaxLines(), con::config::k_default_max_lines);
    EXPECT_GT(opts.getStorageRequirements().getSizeInBytes(), 0u);
    EXPECT_EQ(opts.getStorageRequirements().getSizeInBytes(), con::Console::get_storage_requirements(opts).getSizeInBytes());
}

TEST(Error, CustomErrorCategoryAndCodes)
{
    const auto ec = con::make_error_code(con::errc::already_attached);
    EXPECT_TRUE(static_cast<bool>(ec));
    EXPECT_EQ(ec, con::errc::already_attached);
    EXPECT_STREQ(ec.category().name(), "lcf.console");
    EXPECT_FALSE(ec.message().empty());

    EXPECT_EQ(con::Console::create(con::ConsoleOptions {}.setMaxLines(0)).error(), con::errc::invalid_argument);
    EXPECT_EQ(con::Console::create(con::ConsoleOptions {}.setTextBufferBytes(0)).error(), con::errc::invalid_argument);
}

TEST(Memory, FixedPmrResourceZeroSteadyStateAllocations)
{
    con::ConsoleOptions opts;
    opts.setMaxLines(64).setMaxRuns(256).setTextBufferBytes(8192).setHistoryCapacity(16).setMaxInputBytes(256);

    const auto req = opts.getStorageRequirements();
    std::vector<std::byte> storage(req.getSizeInBytes() + req.getAlignment() + 1024u);
    std::pmr::monotonic_buffer_resource mono {storage.data(), storage.size(), std::pmr::null_memory_resource()};
    CountingResource counting {&mono};
    opts.setMemoryResource(counting);

    auto con_exp = con::Console::create(std::move(opts));
    ASSERT_TRUE(con_exp.has_value()) << con_exp.error().message();
    auto console = std::move(*con_exp);
    EXPECT_GT(counting.getAllocCount(), 0u);
    counting.resetCounters();

    for (int i = 0; i < 400; ++i) {
        console.write("\x1b[38;2;100;200;255mline \x1b[1msteady\x1b[0m\n");
    }
    console.write("step 1\rstep 2\rstep 3\n");
    console.feedText("hello ");
    console.feedText("world");
    (void)console.feedKey(con::EditKey::eBackspace);
    (void)console.submitLine("status");
    std::size_t visited = 0;
    console.visitLines(0, console.getLineCount(), [&](const con::StyledLine & line) {
        visited += line.getRuns().size();
    });
    EXPECT_GT(visited, 0u);
    EXPECT_EQ(counting.getAllocCount(), 0u);
}

TEST(AnsiParser, ColorsAttributesSplitSequencesProgressOverwriteAndClear)
{
    auto con_exp = con::Console::create(con::ConsoleOptions {}.setMaxLines(32).setTextBufferBytes(4096));
    ASSERT_TRUE(con_exp.has_value());
    auto console = std::move(*con_exp);

    // Split escape sequence across write calls.
    console.write("\x1b[1;38;2;12;34");
    console.write(";56mRGB\x1b[0m plain\n");
    // In-place carriage return progress bar overwrite.
    console.write("Loading 10%\rLoading 50%\rLoading 100%\n");

    ASSERT_EQ(console.getLineCount(), 2u);
    EXPECT_EQ(console.copyLineText(0), "RGB plain");
    EXPECT_EQ(console.copyLineText(1), "Loading 100%");

    std::vector<con::TextStyle> line0_styles;
    console.visitLines(0, 1, [&](const con::StyledLine & line) {
        for (const auto & run : line.getRuns()) { line0_styles.push_back(run.getStyle()); }
    });
    ASSERT_EQ(line0_styles.size(), 2u);
    EXPECT_TRUE(line0_styles[0].isBold());
    EXPECT_EQ(line0_styles[0].getForeground(), con::Color::rgb(12u, 34u, 56u));
    EXPECT_TRUE(line0_styles[1].getForeground().isDefault());

    // CSI 2J clears buffer.
    console.write("\x1b[2Jafter-clear\n");
    ASSERT_EQ(console.getLineCount(), 1u);
    EXPECT_EQ(console.copyLineText(0), "after-clear");
}

TEST(LineEditor, Utf8NavigationHistoryAndCompletion)
{
    auto con_exp = con::Console::create(con::ConsoleOptions {}.setHistoryCapacity(8));
    ASSERT_TRUE(con_exp.has_value());
    auto console = std::move(*con_exp);

    console.setCompletionCallback([](std::string_view cur) -> std::string {
        if (cur == "he") { return "help"; }
        return {};
    });

    console.feedText("a中😀b");
    (void)console.feedKey(con::EditKey::eLeft);
    (void)console.feedKey(con::EditKey::eBackspace); // Removes 4-byte emoji cleanly.
    EXPECT_EQ(console.copyInputText(), "a中b");

    const auto submitted1 = console.feedKey(con::EditKey::eEnter);
    ASSERT_TRUE(submitted1.has_value());
    EXPECT_EQ(*submitted1, "a中b");
    EXPECT_EQ(console.copyInputText(), "");

    console.feedText("he");
    (void)console.feedKey(con::EditKey::eTab);
    EXPECT_EQ(console.copyInputText(), "help");
    const auto submitted2 = console.feedKey(con::EditKey::eEnter);
    ASSERT_TRUE(submitted2.has_value());
    EXPECT_EQ(*submitted2, "help");
    EXPECT_EQ(console.getHistoryCount(), 2u);

    console.feedText("draft");
    (void)console.feedKey(con::EditKey::eUp);
    EXPECT_EQ(console.copyInputText(), "help");
    (void)console.feedKey(con::EditKey::eUp);
    EXPECT_EQ(console.copyInputText(), "a中b");
    (void)console.feedKey(con::EditKey::eDown);
    EXPECT_EQ(console.copyInputText(), "help");
    (void)console.feedKey(con::EditKey::eDown);
    EXPECT_EQ(console.copyInputText(), "draft");
}

TEST(IoRedirect, CapturesStdoutStderrAndInjectsStdinIntoStdCin)
{
    CountingWakeable wakeable {};
    con::ConsoleOptions opts;
    opts.setMirrorToOriginalStreams(false)
        .setForwardOriginalStdin(false)
        .setWakeTarget(wakeable);
    auto con_exp = con::Console::create(std::move(opts));
    ASSERT_TRUE(con_exp.has_value());
    auto console = std::move(*con_exp);

    ASSERT_FALSE(static_cast<bool>(console.attachStandardStreams(true, true, true)));
    EXPECT_TRUE(console.isStandardStreamsAttached());
    EXPECT_EQ(console.attachStandardStreams(true, true, true), con::errc::already_attached);

    std::string received_from_cin;
    std::atomic<bool> reader_done {false};
    std::thread cli_thread([&] {
        std::string line;
        if (std::getline(std::cin, line)) {
            received_from_cin = line;
            std::cout << "\x1b[32mCLI got: " << line << "\x1b[0m\n" << std::flush;
        }
        reader_done.store(true, std::memory_order_release);
    });

    std::cout << "stdout-banner\n" << std::flush;
    std::cerr << "stderr-notice\n" << std::flush;
    ASSERT_FALSE(static_cast<bool>(console.submitLine("ping 42")));

    ASSERT_TRUE(wait_for_condition([&] { return reader_done.load(std::memory_order_acquire); }));
    cli_thread.join();
    EXPECT_EQ(received_from_cin, "ping 42");

    ASSERT_TRUE(wait_for_condition([&] {
        for (std::size_t i = 0; i < console.getLineCount(); ++i) {
            if (console.copyLineText(i) == "CLI got: ping 42") { return true; }
        }
        return false;
    }));
    EXPECT_GT(wakeable.m_wakes.load(), 0);

    bool saw_stdout = false;
    bool saw_stderr = false;
    bool saw_echo = false;
    console.visitLines(0, console.getLineCount(), [&](const con::StyledLine & line) {
        std::string full;
        for (const auto & r : line.getRuns()) { full.append(r.getText()); }
        if (full == "stdout-banner" and line.getStream() == con::StreamKind::eStdout) { saw_stdout = true; }
        if (full == "stderr-notice" and line.getStream() == con::StreamKind::eStderr) { saw_stderr = true; }
        if (full == "> ping 42" and line.getStream() == con::StreamKind::eInputEcho) { saw_echo = true; }
    });
    EXPECT_TRUE(saw_stdout);
    EXPECT_TRUE(saw_stderr);
    EXPECT_TRUE(saw_echo);

    console.detachStandardStreams();
    EXPECT_FALSE(console.isStandardStreamsAttached());
}

TEST(IoRedirect, HighVolumeStdoutFloodNoDeadlock)
{
    con::ConsoleOptions opts;
    opts.setMaxLines(64).setMaxRuns(256).setTextBufferBytes(16384).setMirrorToOriginalStreams(false).setForwardOriginalStdin(false);
    auto con_exp = con::Console::create(std::move(opts));
    ASSERT_TRUE(con_exp.has_value());
    auto console = std::move(*con_exp);
    ASSERT_FALSE(static_cast<bool>(console.attachStandardStreams(false, true, false)));

    // Blast >256 KiB through stdout (far larger than OS pipe buffer) without rendering.
    for (int i = 0; i < 4000; ++i) {
        std::cout << std::format("flood-line-{:04d} payload-0123456789abcdef0123456789abcdef\n", i);
    }
    std::cout << "flood-sentinel-end\n" << std::flush;

    ASSERT_TRUE(wait_for_condition([&] {
        const std::size_t n = console.getLineCount();
        return n > 0u and console.copyLineText(n - 1u) == "flood-sentinel-end";
    }, std::chrono::milliseconds(3000)));
    EXPECT_LE(console.getLineCount(), 64u);

    console.detachStandardStreams();
}
