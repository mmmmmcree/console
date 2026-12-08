#include "library_under_test.h"

#include <log/log.h>
#include <window/window.h>

#if LCF_CONSOLE_SANDBOX_HAS_GUI
    #include "console_widget.h"
    #include "imgui_lcf_win.h"
    #include "renderer.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

namespace con = lcf::console;
namespace win = lcf::win;
namespace stdr = std::ranges;

namespace {

namespace log = lcf::log;

struct WakeSignal
{
    void wake() noexcept
    {
        m_notified.store(true, std::memory_order_release);
        m_notified.notify_one();
    }

    void wait() noexcept
    {
        while (not m_notified.exchange(false, std::memory_order_acq_rel)) {
            m_notified.wait(false, std::memory_order_acquire);
        }
    }

    std::atomic<bool> m_notified {false};
};

static_assert(con::wakeable_c<WakeSignal>);

constexpr std::array<std::string_view, 9> k_commands {
    "/help", "/log", "/cout", "/cerr", "/colors", "/progress", "/clear", "/quit", "/exit",
};

std::optional<std::string> complete_command(std::string_view prefix)
{
    if (prefix.empty() or prefix.front() != '/') { return std::nullopt; }
    for (const auto cmd : k_commands) {
        if (cmd.starts_with(prefix)) { return std::string {cmd}; }
    }
    return std::nullopt;
}

void configure_logger()
{
    log::LogOptions log_options;
    log_options.setLoggerName("app")
        .setLevel(log::Level::eTrace)
        .setDispatchMode(log::DispatchMode::eSync)
        .setConsole(log::ConsoleSinkOptions {}.setColorMode(log::ColorMode::eAlways));
    (void)log::configure(std::move(log_options));
}

// External I/O pump loop driving Console without internal threads.
void run_console_io_loop(con::Console & console)
{
    while (not console.isStopRequested()) {
        if (console.pump().isStopped()) { break; }
        if (console.canWait()) { (void)console.waitUntil(); }
    }
    (void)console.pump();
}

void print_cli_help()
{
    std::cout
        << "\x1b[1;36mAvailable slash commands:\x1b[0m\n"
        << "  /help                 Show this help\n"
        << "  /log <lvl> <msg>      Log via lcf::log (trace/debug/info/warn/error)\n"
        << "  /cout <text>          Print via std::cout\n"
        << "  /cerr <text>          Print via std::cerr\n"
        << "  /colors               Demo ANSI 16-color and 24-bit TrueColor\n"
        << "  /progress             Demo in-place \\r progress bar\n"
        << "  /clear                Clear console screen (ESC[2J)\n"
        << "  /quit, /exit          Exit application\n";
}

void run_cli_colors_demo()
{
    std::cout << "\x1b[31mRed \x1b[32mGreen \x1b[33mYellow \x1b[34mBlue \x1b[35mMagenta \x1b[36mCyan\x1b[0m\n";
    std::cout << "\x1b[38;2;255;120;80mTrueColor \x1b[38;2;120;230;160mRGB \x1b[38;2;110;180;255mGradient\x1b[0m\n";
    log::info<log::rainbow>("Logger TrueColor gradient via lcf::log.");
}

void run_cli_progress_demo()
{
    for (int pct = 0; pct <= 100; pct += 10) {
        std::cout << std::format("\r\x1b[33mWorking: [{:<10}] {:3d}%\x1b[0m", std::string(static_cast<std::size_t>(pct / 10), '#'), pct) << std::flush;
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    std::cout << "\n\x1b[32mDone!\x1b[0m\n";
}

void dispatch_log_command(std::string_view args)
{
    const std::size_t sp = args.find(' ');
    const std::string_view lvl = (sp == std::string_view::npos) ? std::string_view {"info"} : args.substr(0, sp);
    const std::string_view msg = (sp == std::string_view::npos) ? args : args.substr(sp + 1);
    if (lvl == "warn") { log::warn("{}", msg); }
    else if (lvl == "error") { log::error("{}", msg); }
    else if (lvl == "debug") { log::debug("{}", msg); }
    else if (lvl == "trace") { log::trace("{}", msg); }
    else { log::info("{}", msg); }
}

bool handle_cli_line(std::string_view sv, std::atomic<bool> & running, win::Display * wake_display_p)
{
    if (sv.empty()) { return true; }
    if (sv.front() != '/') {
        std::cout << std::format("[stdin] {}\n", sv);
        return true;
    }
    if (sv == "/help") {
        print_cli_help();
    } else if (sv == "/quit" or sv == "/exit") {
        log::info("Shutdown requested from CLI.");
        running.store(false, std::memory_order_release);
        if (wake_display_p) { wake_display_p->wake(); }
        return false;
    } else if (sv == "/clear") {
        std::cout << "\x1b[2J" << std::flush;
    } else if (sv == "/colors") {
        run_cli_colors_demo();
    } else if (sv == "/progress") {
        run_cli_progress_demo();
    } else if (sv.starts_with("/cout ")) {
        std::cout << sv.substr(6) << '\n';
    } else if (sv.starts_with("/cerr ")) {
        std::cerr << sv.substr(6) << '\n';
    } else if (sv.starts_with("/log ")) {
        dispatch_log_command(sv.substr(5));
    } else {
        std::cout << std::format("Unknown command '{}'. Type '/help'.\n", sv);
    }
    return true;
}

// Event-driven CLI loop woken by WakeTargetKind::eInput (no blocking std::getline).
void run_console_cli_loop(
    con::Console & console, WakeSignal & input_wake,
    std::atomic<bool> & running, win::Display * wake_display_p)
{
    std::cout << "lcf::console sandbox ready. Type '/help' for slash commands.\n";
    log::info("Logger connected via stdout; CLI thread driven by WakeTargetKind::eInput.");

    while (running.load(std::memory_order_acquire)) {
        while (auto line = console.tryPopSubmittedLine()) {
            if (not handle_cli_line(*line, running, wake_display_p)) { return; }
        }
        if (not running.load(std::memory_order_acquire)) { break; }
        input_wake.wait();
    }
}

void run_stdin_cli_loop(std::atomic<bool> & running)
{
    std::cout << "lcf::console sandbox ready (CLI mode). Type '/help' for slash commands.\n";
    std::string line;
    while (running.load(std::memory_order_acquire) and std::getline(std::cin, line)) {
        if (not line.empty() and line.back() == '\r') { line.pop_back(); }
        if (not handle_cli_line(line, running, nullptr)) { break; }
    }
}

int run_cli_smoke_test()
{
    WakeSignal input_wake {};
    auto expected_console = con::make_console(
        con::ConsoleOptions {}
            .addFlags(con::ConsoleFlags::eEchoSubmittedInput)
            .setWakeTarget<con::WakeTargetKind::eInput>(input_wake));
    if (not expected_console) { return 1; }
    auto console = std::move(*expected_console);
    console.setCompletionCallback(&complete_command);
    if (console.attachStandardStreams()) { return 1; }

    std::atomic<bool> running {true};
    std::thread console_io_thread([&] { run_console_io_loop(console); });
    std::thread cli_thread([&] { run_console_cli_loop(console, input_wake, running, nullptr); });

    (void)console.submitLine("/log info smoke-cli");
    (void)console.submitLine("/quit");

    cli_thread.join();
    console.requestStop();
    console_io_thread.join();
    console.detachStandardStreams();
    std::cout << "CLI smoke test succeeded.\n";
    return 0;
}

int run_cli_mode(bool smoke_mode)
{
    if (smoke_mode) { return run_cli_smoke_test(); }
    std::atomic<bool> running {true};
    run_stdin_cli_loop(running);
    return 0;
}

#if LCF_CONSOLE_SANDBOX_HAS_GUI

struct WindowSurface
{
    bool isValid() const noexcept { return static_cast<bool>(m_window) and static_cast<bool>(m_renderer); }
    void destroy()
    {
        m_renderer.reset();
        if (m_window) { (void)m_window.destroy(); }
    }

    win::Window m_window {};
    std::unique_ptr<lcf::console_sandbox::WindowRenderer> m_renderer {};
};

struct GuiSession
{
    win::Display m_display {};
    WakeSignal m_input_wake {};
    con::Console m_console {};
    WindowSurface m_main {};
    WindowSurface m_detached {};
    lcf::console_sandbox::ConsoleWidget m_console_widget {};
    std::atomic<bool> m_running {true};
    bool m_show_overlay_console = true;
    bool m_smoke_mode = false;
};

WindowSurface create_window_surface(win::Display & display, const win::WindowOptions & window_options)
{
    auto expected_window = display.createWindow(window_options);
    if (not expected_window) { return {}; }
    WindowSurface surface {};
    surface.m_window = std::move(*expected_window);
    const auto snapshot = surface.m_window.getStateSnapshot();
    surface.m_renderer = lcf::console_sandbox::WindowRenderer::create(
        surface.m_window.getNativeHandle(), snapshot.getPixelSize(), snapshot.getScale().getX());
    if (not surface.m_renderer) { surface.destroy(); }
    return surface;
}

void open_detached_console(GuiSession & session)
{
    if (session.m_detached.isValid()) { return; }
    win::WindowOptions detached_window_options;
    detached_window_options.setTitle("lcf::console (Detached)").setLogicalSize({760u, 480u});
    if (session.m_smoke_mode) { detached_window_options.addFlags(win::WindowFlags::eHidden); }
    session.m_detached = create_window_surface(session.m_display, detached_window_options);
}

void close_detached_console(GuiSession & session)
{
    session.m_detached.destroy();
    session.m_show_overlay_console = true;
}

void toggle_detached_console(GuiSession & session)
{
    if (session.m_detached.isValid()) { close_detached_console(session); }
    else { open_detached_console(session); }
}

void process_window_events(GuiSession & session)
{
    (void)session.m_display.pumpEvents();
    std::array<win::Event, 128> batch {};
    bool want_close_detached = false;

    for (const auto & ev : session.m_display.drainEvents(batch)) {
        const bool is_main = (ev.getWindowId() == session.m_main.m_window.getId());
        const bool is_det = session.m_detached.isValid() and (ev.getWindowId() == session.m_detached.m_window.getId());
        if (is_main) {
            lcf::console_sandbox::feed_window_event_to_imgui(
                session.m_main.m_renderer->getImGuiContext(), ev, session.m_main.m_window.getStateSnapshot().getScale().getX());
        } else if (is_det) {
            lcf::console_sandbox::feed_window_event_to_imgui(
                session.m_detached.m_renderer->getImGuiContext(), ev, session.m_detached.m_window.getStateSnapshot().getScale().getX());
        }

        std::visit([&](const auto & payload) {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, win::CloseRequestedEvent>) {
                if (is_main) { session.m_running.store(false, std::memory_order_release); }
                else if (is_det) { want_close_detached = true; }
            } else if constexpr (std::is_same_v<T, win::ResizeEvent>) {
                if (is_main) { session.m_main.m_renderer->resize(payload.getPixelSize()); }
                else if (is_det) { session.m_detached.m_renderer->resize(payload.getPixelSize()); }
            } else if constexpr (std::is_same_v<T, win::KeyPressedEvent>) {
                if (is_main and payload.getKey() == win::KeyCode::eF11) {
                    const auto next_mode = session.m_main.m_window.isFullscreen() ? win::WindowMode::eWindowed : win::WindowMode::eBorderlessFullscreen;
                    (void)session.m_main.m_window.setWindowMode(next_mode);
                } else if (is_main and payload.getKey() == win::KeyCode::eGrave) {
                    ImGui::SetCurrentContext(session.m_main.m_renderer->getImGuiContext());
                    const bool ctrl = win::has_flags(payload.getMods(), win::KeyModFlags::eControl);
                    if (ctrl or not ImGui::GetIO().WantTextInput) { session.m_show_overlay_console = not session.m_show_overlay_console; }
                }
            }
        }, ev.getPayload());
    }

    if (want_close_detached) { close_detached_console(session); }
}

void draw_app_host_panel(GuiSession & session, bool & want_toggle_detach)
{
    ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("App Host", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::Text("F11: Toggle Borderless Fullscreen  |  ~: Toggle In-Window Console");
    if (ImGui::Button("Log Info")) { log::info("Button clicked from GUI host!"); }
    ImGui::SameLine();
    if (ImGui::Button("Log Warn")) { log::warn("Sample warning via lcf::log"); }
    ImGui::SameLine();
    if (ImGui::Button("Log Error")) { log::error("Sample error via lcf::log"); }
    ImGui::SameLine();
    if (ImGui::Button("std::cout")) { std::cout << "\x1b[35mDirect std::cout message!\x1b[0m\n"; }
    ImGui::SameLine();
    if (ImGui::Button(session.m_detached.isValid() ? "Dock Console" : "Pop Out Console")) { want_toggle_detach = true; }
    ImGui::End();
}

void draw_overlay_console(GuiSession & session, const win::WindowStateSnapshot & main_snap, bool & want_toggle_detach)
{
    if (session.m_detached.isValid() or not session.m_show_overlay_console) { return; }
    const ImVec2 disp_sz = ImGui::GetIO().DisplaySize;
    const float pad = 16.0f;
    const float top_y = std::min(disp_sz.y * 0.25f, 130.0f * std::max(1.0f, main_snap.getScale().getX()));
    ImGui::SetNextWindowPos(ImVec2(pad, top_y), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(std::max(320.0f, disp_sz.x - pad * 2.0f), std::max(240.0f, disp_sz.y - top_y - pad)), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Console (In-Window)")) {
        const auto acts = session.m_console_widget.draw(session.m_console, false);
        if (acts.m_request_toggle_detach) { want_toggle_detach = true; }
        if (acts.m_request_close_overlay) { session.m_show_overlay_console = false; }
    }
    ImGui::End();
}

void render_main_window(GuiSession & session, float dt, bool & want_toggle_detach)
{
    const auto main_snap = session.m_main.m_window.getStateSnapshot();
    if (main_snap.isMinimized() or main_snap.getPixelSize().isEmpty()) { return; }
    lcf::console_sandbox::begin_imgui_window_frame(session.m_main.m_renderer->getImGuiContext(), main_snap, dt);
    if (not session.m_main.m_renderer->beginFrame(0.08f, 0.11f, 0.16f)) { return; }
    draw_app_host_panel(session, want_toggle_detach);
    draw_overlay_console(session, main_snap, want_toggle_detach);
    session.m_main.m_renderer->endFrame();
}

void render_detached_console_window(GuiSession & session, float dt, bool & want_toggle_detach)
{
    if (not session.m_detached.isValid()) { return; }
    const auto det_snap = session.m_detached.m_window.getStateSnapshot();
    if (det_snap.isMinimized() or det_snap.getPixelSize().isEmpty()) { return; }
    lcf::console_sandbox::begin_imgui_window_frame(session.m_detached.m_renderer->getImGuiContext(), det_snap, dt);
    if (not session.m_detached.m_renderer->beginFrame(0.07f, 0.08f, 0.10f)) { return; }
    const ImVec2 disp_sz = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(disp_sz);
    constexpr ImGuiWindowFlags k_fill =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
    if (ImGui::Begin("##detached_console", nullptr, k_fill)) {
        const auto acts = session.m_console_widget.draw(session.m_console, true);
        if (acts.m_request_toggle_detach) { want_toggle_detach = true; }
    }
    ImGui::End();
    session.m_detached.m_renderer->endFrame();
}

int run_gui_smoke_test(GuiSession & session, std::thread & console_io_thread, std::thread & cli_thread)
{
    (void)session.m_console.submitLine("/log info gui-smoke-hello");
    (void)session.m_console.submitLine("/colors");
    open_detached_console(session);
    if (session.m_detached.isValid()) {
        lcf::console_sandbox::begin_imgui_window_frame(session.m_detached.m_renderer->getImGuiContext(), session.m_detached.m_window.getStateSnapshot(), 1.0f / 60.0f);
        if (session.m_detached.m_renderer->beginFrame(0.08f, 0.09f, 0.11f)) {
            ImGui::Begin("Console");
            (void)session.m_console_widget.draw(session.m_console, true);
            ImGui::End();
            session.m_detached.m_renderer->endFrame();
        }
    }
    close_detached_console(session);
    lcf::console_sandbox::begin_imgui_window_frame(session.m_main.m_renderer->getImGuiContext(), session.m_main.m_window.getStateSnapshot(), 1.0f / 60.0f);
    if (session.m_main.m_renderer->beginFrame(0.08f, 0.10f, 0.14f)) {
        ImGui::Begin("Console");
        (void)session.m_console_widget.draw(session.m_console, false);
        ImGui::End();
        session.m_main.m_renderer->endFrame();
    }
    (void)session.m_console.submitLine("/quit");
    cli_thread.join();
    session.m_console.requestStop();
    console_io_thread.join();
    session.m_console.detachStandardStreams();
    std::cout << std::format("GUI smoke test succeeded (captured {} lines).\n", session.m_console.getSnapshot().getLineCount());
    return 0;
}

int run_gui_mode(bool smoke_mode)
{
    auto expected_display = win::Display::create(win::DisplayOptions {}.setMaxWindows(4).setEventQueueCapacity(512));
    if (not expected_display) { std::cerr << std::format("Display::create failed: {}\n", expected_display.error().message()); return 1; }

    GuiSession session {};
    session.m_display = std::move(*expected_display);
    session.m_smoke_mode = smoke_mode;

    con::ConsoleOptions console_options;
    console_options.addRedirectStreams(con::StandardStreamFlags::eAll)
        .addFlags(con::ConsoleFlags::eEchoSubmittedInput)
        .setWakeTarget<con::WakeTargetKind::eOutput>(session.m_display)
        .setWakeTarget<con::WakeTargetKind::eInput>(session.m_input_wake);
    if (not smoke_mode) {
        console_options.addFlags(con::ConsoleFlags::eMirrorOriginalStreams | con::ConsoleFlags::eForwardOriginalStdin);
    }
    auto expected_console = con::make_console(std::move(console_options));
    if (not expected_console) { std::cerr << std::format("make_console failed: {}\n", expected_console.error().message()); return 1; }
    session.m_console = std::move(*expected_console);
    session.m_console.setCompletionCallback(&complete_command);

    win::WindowOptions main_window_options;
    main_window_options.setTitle("lcf::console + lcf::win + lcf::log Sandbox (~ Console / F11 Fullscreen)")
        .setSizeRatio(0.6f, 0.6f);
    if (smoke_mode) { main_window_options.addFlags(win::WindowFlags::eHidden); }
    session.m_main = create_window_surface(session.m_display, main_window_options);
    if (not session.m_main.isValid()) { std::cerr << "Failed to initialize main window or GPU renderer.\n"; return 1; }

    std::thread console_io_thread([&] { run_console_io_loop(session.m_console); });
    std::thread cli_thread([&] { run_console_cli_loop(session.m_console, session.m_input_wake, session.m_running, &session.m_display); });

    if (smoke_mode) { return run_gui_smoke_test(session, console_io_thread, cli_thread); }

    auto last_frame = std::chrono::steady_clock::now();
    while (session.m_running.load(std::memory_order_acquire)) {
        process_window_events(session);
        if (not session.m_running.load(std::memory_order_acquire)) { break; }

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - last_frame).count();
        last_frame = now;

        bool want_toggle_detach = false;
        render_main_window(session, dt, want_toggle_detach);
        render_detached_console_window(session, dt, want_toggle_detach);
        if (want_toggle_detach) { toggle_detached_console(session); }
    }

    close_detached_console(session);
    session.m_main.destroy();
    session.m_running.store(false, std::memory_order_release);
    session.m_input_wake.wake();
    if (cli_thread.joinable()) { cli_thread.join(); }
    session.m_console.requestStop();
    if (console_io_thread.joinable()) { console_io_thread.join(); }
    session.m_console.detachStandardStreams();
    return 0;
}

#endif

} // namespace

int main(int argc, char ** argv)
{
    namespace log = lcf::log;

    const std::span<char * const> args {argv + 1, static_cast<std::size_t>(argc > 1 ? argc - 1 : 0)};
    const bool cli_mode = stdr::any_of(args, [](const char * a) noexcept { return std::string_view {a} == "--cli"; });
    const bool smoke_mode = stdr::any_of(args, [](const char * a) noexcept { return std::string_view {a} == "--smoke"; });

    configure_logger();
    log::LogGuard log_guard {};

#if LCF_CONSOLE_SANDBOX_HAS_GUI
    return cli_mode ? run_cli_mode(smoke_mode) : run_gui_mode(smoke_mode);
#else
    return run_cli_mode(smoke_mode);
#endif
}
