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

constexpr std::array<std::string_view, 9> k_commands {
    "/help", "/log", "/cout", "/cerr", "/colors", "/progress", "/clear", "/quit", "/exit",
};

std::string complete_command(std::string_view prefix)
{
    if (prefix.empty() or prefix.front() != '/') { return {}; }
    for (const auto cmd : k_commands) {
        if (cmd.starts_with(prefix)) { return std::string {cmd}; }
    }
    return {};
}

// Application CLI loop: uses standard std::cin / std::cout / std::cerr and lcf::log directly!
void run_app_cli_loop(std::atomic<bool> & running, win::Display * wake_display_p)
{
    std::cout << "lcf::console sandbox ready. Type '/help' for slash commands.\n";
    log::info("Logger connected via stdout (zero direct dependency on lcf::console).");

    std::string line;
    while (running.load(std::memory_order_acquire) and std::getline(std::cin, line)) {
        if (not line.empty() and line.back() == '\r') { line.pop_back(); }
        const std::string_view sv {line};
        if (sv.empty()) { continue; }
        if (sv.front() != '/') {
            std::cout << std::format("[stdin] {}\n", sv);
            continue;
        }
        if (sv == "/help") {
            std::cout
                << "\x1b[1;36mAvailable slash commands (read from std::cin):\x1b[0m\n"
                << "  /help                 Show this help\n"
                << "  /log <lvl> <msg>      Log via lcf::log (trace/debug/info/warn/error)\n"
                << "  /cout <text>          Print via std::cout\n"
                << "  /cerr <text>          Print via std::cerr\n"
                << "  /colors               Demo ANSI 16-color and 24-bit TrueColor\n"
                << "  /progress             Demo in-place \\r progress bar\n"
                << "  /clear                Clear console screen (ESC[2J)\n"
                << "  /quit, /exit          Exit application\n";
        } else if (sv == "/quit" or sv == "/exit") {
            log::info("Shutdown requested from CLI.");
            running.store(false, std::memory_order_release);
            if (wake_display_p) { wake_display_p->wake(); }
            break;
        } else if (sv == "/clear") {
            std::cout << "\x1b[2J" << std::flush;
        } else if (sv == "/colors") {
            std::cout << "\x1b[31mRed \x1b[32mGreen \x1b[33mYellow \x1b[34mBlue \x1b[35mMagenta \x1b[36mCyan\x1b[0m\n";
            std::cout << "\x1b[38;2;255;120;80mTrueColor \x1b[38;2;120;230;160mRGB \x1b[38;2;110;180;255mGradient\x1b[0m\n";
            log::info<log::rainbow>("Logger TrueColor gradient via lcf::log.");
        } else if (sv == "/progress") {
            for (int pct = 0; pct <= 100; pct += 10) {
                std::cout << std::format("\r\x1b[33mWorking: [{:<10}] {:3d}%\x1b[0m", std::string(static_cast<std::size_t>(pct / 10), '#'), pct) << std::flush;
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
            std::cout << "\n\x1b[32mDone!\x1b[0m\n";
        } else if (sv.starts_with("/cout ")) {
            std::cout << sv.substr(6) << '\n';
        } else if (sv.starts_with("/cerr ")) {
            std::cerr << sv.substr(6) << '\n';
        } else if (sv.starts_with("/log ")) {
            const std::string_view rest = sv.substr(5);
            const std::size_t sp = rest.find(' ');
            const std::string_view lvl = (sp == std::string_view::npos) ? std::string_view {"info"} : rest.substr(0, sp);
            const std::string_view msg = (sp == std::string_view::npos) ? rest : rest.substr(sp + 1);
            if (lvl == "warn") { log::warn("{}", msg); }
            else if (lvl == "error") { log::error("{}", msg); }
            else if (lvl == "debug") { log::debug("{}", msg); }
            else if (lvl == "trace") { log::trace("{}", msg); }
            else { log::info("{}", msg); }
        } else {
            std::cout << std::format("Unknown command '{}'. Type '/help'.\n", sv);
        }
    }
}

} // namespace

int main(int argc, char ** argv)
{
    namespace log = lcf::log;
    const std::span<char * const> args {argv + 1, static_cast<std::size_t>(argc > 1 ? argc - 1 : 0)};
    const bool cli_mode = stdr::any_of(args, [](const char * a) noexcept { return std::string_view {a} == "--cli"; });
    const bool smoke_mode = stdr::any_of(args, [](const char * a) noexcept { return std::string_view {a} == "--smoke"; });

    // Configure lcf::log independently with ANSI TrueColor enabled on stdout.
    log::LogOptions log_options;
    log_options.setLoggerName("app")
        .setLevel(log::Level::eTrace)
        .setDispatchMode(log::DispatchMode::eSync)
        .setConsole(log::ConsoleSinkOptions {}.setColorMode(log::ColorMode::eAlways));
    (void)log::configure(std::move(log_options));
    log::LogGuard log_guard {};

    if (cli_mode or not LCF_CONSOLE_SANDBOX_HAS_GUI) {
        std::atomic<bool> running {true};
        if (smoke_mode) {
            auto expected_console = con::Console::create(con::ConsoleOptions {}.setMirrorToOriginalStreams(false).setForwardOriginalStdin(false));
            if (not expected_console) { return 1; }
            auto console = std::move(*expected_console);
            console.setCompletionCallback(&complete_command);
            if (console.attachStandardStreams(true, true, true)) { return 1; }
            std::thread console_service([&] {
                while (not console.isStopRequested()) {
                    if (console.pump().isStopped()) { break; }
                    if (console.canWait()) { (void)console.waitUntil(); }
                }
                (void)console.pump();
            });
            std::thread cli([&] { run_app_cli_loop(running, nullptr); });
            (void)console.submitLine("/log info smoke-cli");
            (void)console.submitLine("/quit");
            cli.join();
            console.requestStop();
            console_service.join();
            console.detachStandardStreams();
            std::cout << "CLI smoke test succeeded.\n";
            return 0;
        }
        run_app_cli_loop(running, nullptr);
        return 0;
    }

#if LCF_CONSOLE_SANDBOX_HAS_GUI
    auto expected_display = win::Display::create(win::DisplayOptions {}.setMaxWindows(4).setEventQueueCapacity(512));
    if (not expected_display) { std::cerr << std::format("Display::create failed: {}\n", expected_display.error().message()); return 1; }
    auto display = std::move(*expected_display);

    con::ConsoleOptions console_options;
    console_options.setRedirectAllStandardStreams(true)
        .setMirrorToOriginalStreams(not smoke_mode)
        .setForwardOriginalStdin(not smoke_mode)
        .setWakeTarget(display);
    auto expected_console = con::Console::create(std::move(console_options));
    if (not expected_console) { std::cerr << std::format("Console::create failed: {}\n", expected_console.error().message()); return 1; }
    auto console = std::move(*expected_console);
    console.setCompletionCallback(&complete_command);

    win::WindowOptions main_window_options;
    main_window_options.setTitle("lcf::console + lcf::win + lcf::log Sandbox (~ Console / F11 Fullscreen)")
        .setSizeRatio(0.6f, 0.6f);
    if (smoke_mode) { main_window_options.addFlags(win::WindowFlags::eHidden); }
    auto expected_main_window = display.createWindow(main_window_options);
    if (not expected_main_window) { return 1; }
    auto main_win = std::move(*expected_main_window);

    const auto main_snap = main_win.getStateSnapshot();
    auto main_renderer = lcf::console_sandbox::WindowRenderer::create(
        main_win.getNativeHandle(), main_snap.getPixelSize(), main_snap.getScale().getX());
    if (not main_renderer) { std::cerr << "Failed to initialize GPU renderer.\n"; return 1; }

    std::atomic<bool> running {true};
    // Cooperative I/O service loop (identical to how lcf::async drives Console as a service).
    std::thread console_service([&] {
        while (not console.isStopRequested()) {
            if (console.pump().isStopped()) { break; }
            if (console.canWait()) { (void)console.waitUntil(); }
        }
        (void)console.pump();
    });
    std::thread cli_thread([&] { run_app_cli_loop(running, &display); });

    win::Window detached_win {};
    std::unique_ptr<lcf::console_sandbox::WindowRenderer> detached_renderer {};
    lcf::console_sandbox::ConsoleWidget console_widget {};
    bool show_overlay_console = true;

    const auto open_detached_console = [&] {
        if (detached_win) { return; }
        win::WindowOptions detached_window_options;
        detached_window_options.setTitle("lcf::console (Detached)").setLogicalSize({760u, 480u});
        if (smoke_mode) { detached_window_options.addFlags(win::WindowFlags::eHidden); }
        auto expected_detached_window = display.createWindow(detached_window_options);
        if (not expected_detached_window) { return; }
        detached_win = std::move(*expected_detached_window);
        const auto ds = detached_win.getStateSnapshot();
        detached_renderer = lcf::console_sandbox::WindowRenderer::create(
            detached_win.getNativeHandle(), ds.getPixelSize(), ds.getScale().getX());
        if (not detached_renderer) { (void)detached_win.destroy(); }
    };

    const auto close_detached_console = [&] {
        detached_renderer.reset();
        if (detached_win) { (void)detached_win.destroy(); }
        show_overlay_console = true;
    };

    if (smoke_mode) {
        (void)console.submitLine("/log info gui-smoke-hello");
        (void)console.submitLine("/colors");
        open_detached_console();
        if (detached_renderer) {
            lcf::console_sandbox::begin_imgui_window_frame(detached_renderer->getImGuiContext(), detached_win.getStateSnapshot(), 1.0f / 60.0f);
            if (detached_renderer->beginFrame(0.08f, 0.09f, 0.11f)) {
                ImGui::Begin("Console");
                (void)console_widget.draw(console, true);
                ImGui::End();
                detached_renderer->endFrame();
            }
        }
        close_detached_console();
        lcf::console_sandbox::begin_imgui_window_frame(main_renderer->getImGuiContext(), main_win.getStateSnapshot(), 1.0f / 60.0f);
        if (main_renderer->beginFrame(0.08f, 0.10f, 0.14f)) {
            ImGui::Begin("Console");
            (void)console_widget.draw(console, false);
            ImGui::End();
            main_renderer->endFrame();
        }
        (void)console.submitLine("/quit");
        cli_thread.join();
        console.requestStop();
        console_service.join();
        console.detachStandardStreams();
        std::cout << std::format("GUI smoke test succeeded (captured {} lines).\n", console.getLineCount());
        return 0;
    }

    auto last_frame = std::chrono::steady_clock::now();
    std::array<win::Event, 128> batch {};

    while (running.load(std::memory_order_acquire)) {
        (void)display.pumpEvents();
        bool want_close_detached = false;
        for (const auto & ev : display.drainEvents(batch)) {
            const bool is_main = (ev.getWindowId() == main_win.getId());
            const bool is_det = detached_win and (ev.getWindowId() == detached_win.getId());
            if (is_main) {
                lcf::console_sandbox::feed_window_event_to_imgui(
                    main_renderer->getImGuiContext(), ev, main_win.getStateSnapshot().getScale().getX());
            } else if (is_det and detached_renderer) {
                lcf::console_sandbox::feed_window_event_to_imgui(
                    detached_renderer->getImGuiContext(), ev, detached_win.getStateSnapshot().getScale().getX());
            }
            std::visit([&](const auto & payload) {
                using T = std::decay_t<decltype(payload)>;
                if constexpr (std::is_same_v<T, win::CloseRequestedEvent>) {
                    if (is_main) { running.store(false, std::memory_order_release); }
                    else if (is_det) { want_close_detached = true; }
                } else if constexpr (std::is_same_v<T, win::ResizeEvent>) {
                    if (is_main) { main_renderer->resize(payload.getPixelSize()); }
                    else if (is_det and detached_renderer) { detached_renderer->resize(payload.getPixelSize()); }
                } else if constexpr (std::is_same_v<T, win::KeyPressedEvent>) {
                    if (is_main and payload.getKey() == win::KeyCode::eF11) {
                        (void)main_win.setWindowMode(main_win.isFullscreen() ? win::WindowMode::eWindowed : win::WindowMode::eBorderlessFullscreen);
                    } else if (is_main and payload.getKey() == win::KeyCode::eGrave) {
                        ImGui::SetCurrentContext(main_renderer->getImGuiContext());
                        const bool ctrl = win::has_flags(payload.getMods(), win::KeyModFlags::eControl);
                        if (ctrl or not ImGui::GetIO().WantTextInput) { show_overlay_console = not show_overlay_console; }
                    }
                }
            }, ev.getPayload());
        }
        if (want_close_detached) { close_detached_console(); }
        if (not running.load(std::memory_order_acquire)) { break; }

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - last_frame).count();
        last_frame = now;

        bool want_toggle_detach = false;
        const auto cur_main_snap = main_win.getStateSnapshot();
        if (not cur_main_snap.isMinimized() and not cur_main_snap.getPixelSize().isEmpty()) {
            lcf::console_sandbox::begin_imgui_window_frame(main_renderer->getImGuiContext(), cur_main_snap, dt);
            if (main_renderer->beginFrame(0.08f, 0.11f, 0.16f)) {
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
                if (ImGui::Button(detached_win ? "Dock Console" : "Pop Out Console")) { want_toggle_detach = true; }
                ImGui::End();

                if (not detached_win and show_overlay_console) {
                    const ImVec2 disp_sz = ImGui::GetIO().DisplaySize;
                    const float pad = 16.0f;
                    const float top_y = std::min(disp_sz.y * 0.25f, 130.0f * std::max(1.0f, cur_main_snap.getScale().getX()));
                    ImGui::SetNextWindowPos(ImVec2(pad, top_y), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(std::max(320.0f, disp_sz.x - pad * 2.0f), std::max(240.0f, disp_sz.y - top_y - pad)), ImGuiCond_FirstUseEver);
                    if (ImGui::Begin("Console (In-Window)")) {
                        const auto acts = console_widget.draw(console, false);
                        if (acts.m_request_toggle_detach) { want_toggle_detach = true; }
                        if (acts.m_request_close_overlay) { show_overlay_console = false; }
                    }
                    ImGui::End();
                }
                main_renderer->endFrame();
            }
        }

        if (detached_win and detached_renderer) {
            const auto det_snap = detached_win.getStateSnapshot();
            if (not det_snap.isMinimized() and not det_snap.getPixelSize().isEmpty()) {
                lcf::console_sandbox::begin_imgui_window_frame(detached_renderer->getImGuiContext(), det_snap, dt);
                if (detached_renderer->beginFrame(0.07f, 0.08f, 0.10f)) {
                    const ImVec2 disp_sz = ImGui::GetIO().DisplaySize;
                    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                    ImGui::SetNextWindowSize(disp_sz);
                    constexpr ImGuiWindowFlags k_fill =
                        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
                    if (ImGui::Begin("##detached_console", nullptr, k_fill)) {
                        const auto acts = console_widget.draw(console, true);
                        if (acts.m_request_toggle_detach) { want_toggle_detach = true; }
                    }
                    ImGui::End();
                    detached_renderer->endFrame();
                }
            }
        }

        if (want_toggle_detach) {
            if (detached_win) { close_detached_console(); }
            else { open_detached_console(); }
        }
    }

    close_detached_console();
    main_renderer.reset();
    (void)main_win.destroy();
    // Stop cooperative console service first, then detach stdin pipe to unblock std::getline cleanly.
    console.requestStop();
    if (console_service.joinable()) { console_service.join(); }
    console.detachStandardStreams();
    if (cli_thread.joinable()) { cli_thread.join(); }
    return 0;
#endif
}
