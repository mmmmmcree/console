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
namespace stdv = std::views;

namespace {

namespace log = lcf::log;

struct CommandSpec
{
    std::string_view m_name {};
    std::string_view m_description {};
};

constexpr std::array<CommandSpec, 9> k_commands {{
    {"/help", "Show available commands"},
    {"/log", "Log via lcf::log (trace/debug/info/warn/error)"},
    {"/cout", "Write directly to std::cout"},
    {"/cerr", "Write directly to std::cerr"},
    {"/colors", "Demo TrueColor gradient via lcf::log"},
    {"/progress", "Demo interruptible \\r progress bar (Ctrl+C to cancel)"},
    {"/clear", "Clear console screen (ESC[2J])"},
    {"/quit", "Exit application"},
    {"/exit", "Exit application"},
}};

constexpr std::array<CommandSpec, 5> k_log_levels {{
    {"trace", "Trace verbosity"},
    {"debug", "Debug verbosity"},
    {"info", "Info verbosity"},
    {"warn", "Warning verbosity"},
    {"error", "Error verbosity"},
}};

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

[[nodiscard]] con::CompletionResult complete_sandbox_input(
    const con::Console & console, con::HistoryBuffer & history_buffer, con::CompletionContext ctx)
{
    con::CompletionResult result {};
    const std::string_view input = ctx.getInput();
    const std::size_t cursor = ctx.getCursorByteOffset();
    const std::string_view prefix = input.substr(0u, cursor);
    if (prefix.empty()) { return result; }

    constexpr std::string_view k_log_prefix = "/log ";
    if (prefix.starts_with(k_log_prefix)) {
        const std::string_view token = prefix.substr(k_log_prefix.size());
        if (token.find(' ') == std::string_view::npos) {
            for (const CommandSpec & level : k_log_levels) {
                if (not level.m_name.starts_with(token)) { continue; }
                result.m_candidates.push_back(con::CompletionCandidate {
                    .m_replace_begin = k_log_prefix.size(),
                    .m_replace_end = cursor,
                    .m_insert_text = std::string {level.m_name} + " ",
                    .m_label = std::string {level.m_name},
                    .m_description = std::string {level.m_description},
                });
            }
        }
    } else if (prefix.front() == '/' and prefix.find(' ') == std::string_view::npos) {
        for (const CommandSpec & cmd : k_commands) {
            if (not cmd.m_name.starts_with(prefix)) { continue; }
            result.m_candidates.push_back(con::CompletionCandidate {
                .m_replace_begin = 0u,
                .m_replace_end = cursor,
                .m_insert_text = std::string {cmd.m_name},
                .m_description = std::string {cmd.m_description},
            });
        }
    }

    if (cursor == input.size()) {
        if (not result.m_candidates.empty()) {
            const auto & first = result.m_candidates.front();
            const std::string_view token = prefix.substr(first.getReplaceBegin());
            if (first.getInsertText().size() > token.size() and first.getInsertText().starts_with(token)) {
                result.m_inline_hint.assign(first.getInsertText().substr(token.size()));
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

[[nodiscard]] bool handle_cli_line(
    std::string_view line, std::atomic<bool> & running, std::atomic<bool> & interrupted,
    con::Console * console_p, win::Display * wake_display_p)
{
    if (line.empty()) { return true; }
    if (line.front() != '/') {
        log::info("[stdin] {}", line);
        return true;
    }
    if (line == "/help") {
        log::info(
            "Commands:\n"
            "  /help                 Show this help\n"
            "  /log <lvl> <msg>      Log via lcf::log (trace/debug/info/warn/error)\n"
            "  /cout <text>          Write directly to std::cout\n"
            "  /cerr <text>          Write directly to std::cerr\n"
            "  /colors               Demo TrueColor gradient via lcf::log\n"
            "  /progress             Demo interruptible \\r progress bar (Ctrl+C to cancel)\n"
            "  /clear                Clear console screen (ESC[2J])\n"
            "  /quit, /exit          Exit application");
    } else if (line == "/quit" or line == "/exit") {
        log::info("Shutdown requested from CLI.");
        running.store(false, std::memory_order_release);
        if (wake_display_p) { wake_display_p->wake(); }
        return false;
    } else if (line == "/clear") {
        std::cout << "\x1b[2J" << std::flush;
    } else if (line == "/colors") {
        log::info<log::rainbow>("Logger TrueColor gradient via lcf::log.");
    } else if (line == "/progress") {
        interrupted.store(false, std::memory_order_release);
        if (console_p) { (void)console_p->setInputPrompt("busy> "); }
        bool cancelled = false;
        for (int pct = 0; pct <= 100; pct += 5) {
            if (interrupted.load(std::memory_order_acquire) or not running.load(std::memory_order_acquire)) {
                cancelled = true;
                break;
            }
            std::cout << std::format("\r\x1b[33mWorking: [{:<20}] {:3d}%\x1b[0m", std::string(static_cast<std::size_t>(pct / 5), '#'), pct) << std::flush;
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
        std::cout << '\n' << std::flush;
        if (console_p) { (void)console_p->setInputPrompt("> "); }
        if (cancelled) { log::warn("Progress interrupted."); }
        else { log::info("Progress complete."); }
    } else if (line.starts_with("/cout ")) {
        std::cout << line.substr(6) << '\n';
    } else if (line.starts_with("/cerr ")) {
        std::cerr << line.substr(6) << '\n';
    } else if (line.starts_with("/log ")) {
        const std::string_view args = line.substr(5);
        const std::size_t sp = args.find(' ');
        const std::string_view lvl = (sp == std::string_view::npos) ? std::string_view {"info"} : args.substr(0, sp);
        const std::string_view msg = (sp == std::string_view::npos) ? args : args.substr(sp + 1);
        if (lvl == "warn") { log::warn("{}", msg); }
        else if (lvl == "error") { log::error("{}", msg); }
        else if (lvl == "debug") { log::debug("{}", msg); }
        else if (lvl == "trace") { log::trace("{}", msg); }
        else { log::info("{}", msg); }
    } else {
        log::warn("Unknown command '{}'. Type '/help'.", line);
    }
    return true;
}

[[nodiscard]] int run_cli_mode()
{
    log::info("lcf::console sandbox ready (CLI mode). Type '/help' for slash commands.");
    std::atomic<bool> running {true};
    std::atomic<bool> interrupted {false};
    std::string line;
    while (running.load(std::memory_order_acquire) and std::getline(std::cin, line)) {
        if (not line.empty() and line.back() == '\r') { line.pop_back(); }
        if (not handle_cli_line(line, running, interrupted, nullptr, nullptr)) { break; }
    }
    return 0;
}

#if LCF_CONSOLE_SANDBOX_HAS_GUI

struct WindowSurface
{
    [[nodiscard]] bool isValid() const noexcept { return static_cast<bool>(m_window) and static_cast<bool>(m_renderer); }
    void destroy()
    {
        m_renderer.reset();
        if (m_window) { (void)m_window.destroy(); }
    }

    win::Window m_window {};
    std::unique_ptr<lcf::console_sandbox::WindowRenderer> m_renderer {};
};

[[nodiscard]] WindowSurface create_window_surface(win::Display & display, const win::WindowOptions & window_options)
{
    auto expected_window = display.createWindow(window_options);
    if (not expected_window) { return {}; }
    WindowSurface surface {};
    surface.m_window = std::move(*expected_window);
    const auto snapshot = surface.m_window.getStateSnapshot();
    surface.m_renderer = lcf::console_sandbox::WindowRenderer::create(
        surface.m_window.getNativeHandle(),
        snapshot.getPixelSize(),
        snapshot.getScale().getX());
    if (not surface.m_renderer) { surface.destroy(); }
    return surface;
}

class GuiSession
{
public:
    [[nodiscard]] bool init()
    {
        auto expected_display = win::make_display(win::DisplayOptions {}.setMaxWindows(4).setEventQueueCapacity(512));
        if (not expected_display) {
            log::error("make_display failed: {}", expected_display.error().message());
            return false;
        }
        m_display = std::move(*expected_display);

        con::ConsoleOptions console_options;
        console_options.addRedirectStreams(con::StandardStreamFlags::eAll)
            .setWakeTarget(con::WakeTargetKind::eOutput, m_display)
            .setWakeTarget(con::WakeTargetKind::eInput, m_input_wake);
        auto expected_console = con::make_console(console_options);
        if (not expected_console) {
            log::error("make_console failed: {}", expected_console.error().message());
            return false;
        }
        m_console = std::move(*expected_console);
        (void)m_history_buffer.reserve(m_console.getHistoryBufferCapacity());
        m_console.setCompletionProvider([this](con::CompletionContext ctx) {
            return complete_sandbox_input(m_console, m_history_buffer, ctx);
        });
        m_console.setInterruptCallback([this] {
            m_interrupted.store(true, std::memory_order_release);
        });

        win::WindowOptions main_options;
        main_options.setTitle("lcf::console + lcf::win + lcf::log Sandbox (~ Console / F11 Fullscreen)")
            .setSizeRatio(0.6f, 0.6f);
        m_main = create_window_surface(m_display, main_options);
        if (not m_main.isValid()) {
            log::error("Failed to initialize main window or GPU renderer.");
            return false;
        }
        return true;
    }

    [[nodiscard]] int run()
    {
        std::thread console_io_thread([this] {
            while (not m_console.isStopRequested()) {
                m_console.drainReadyIo();
                if (m_console.canWait()) { (void)m_console.wait(); }
            }
            m_console.drainReadyIo();
        });

        std::thread cli_thread([this] {
            log::info("lcf::console sandbox ready. Type '/help' for slash commands.");
            while (m_running.load(std::memory_order_acquire)) {
                while (auto line = m_console.tryPopSubmittedLine()) {
                    if (not handle_cli_line(*line, m_running, m_interrupted, &m_console, &m_display)) { return; }
                }
                if (not m_running.load(std::memory_order_acquire)) { break; }
                m_input_wake.wait();
            }
        });

        auto last_frame = std::chrono::steady_clock::now();
        while (m_running.load(std::memory_order_acquire)) {
            this->processWindowEvents();
            if (not m_running.load(std::memory_order_acquire)) { break; }

            const auto now = std::chrono::steady_clock::now();
            const float dt = std::chrono::duration<float>(now - last_frame).count();
            last_frame = now;

            bool want_toggle_detach = false;
            this->renderMainWindow(dt, want_toggle_detach);
            this->renderDetachedConsoleWindow(dt, want_toggle_detach);
            if (want_toggle_detach) { this->toggleDetachedConsole(); }
        }

        m_detached.destroy();
        m_main.destroy();
        m_running.store(false, std::memory_order_release);
        m_input_wake.wake();
        if (cli_thread.joinable()) { cli_thread.join(); }
        m_console.requestStop();
        if (console_io_thread.joinable()) { console_io_thread.join(); }
        m_console.detachStandardStreams();
        return 0;
    }
private:
    void toggleDetachedConsole()
    {
        if (m_detached.isValid()) {
            m_detached.destroy();
            m_show_overlay_console = true;
            return;
        }
        m_detached = create_window_surface(
            m_display, win::WindowOptions {}.setTitle("lcf::console (Detached)").setLogicalSize({760u, 480u}));
    }

    void processWindowEvents()
    {
        (void)m_display.dispatchOsEvents();
        std::array<win::Event, 128> batch {};
        bool want_close_detached = false;

        for (const auto & ev : m_display.drainEvents(batch)) {
            const bool is_main = (ev.getWindowId() == m_main.m_window.getId());
            const bool is_det = m_detached.isValid() and (ev.getWindowId() == m_detached.m_window.getId());
            if (is_main) {
                lcf::console_sandbox::feed_window_event_to_imgui(m_main.m_renderer->getImGuiContext(), ev, m_main.m_window.getStateSnapshot().getScale().getX());
            } else if (is_det) {
                lcf::console_sandbox::feed_window_event_to_imgui(m_detached.m_renderer->getImGuiContext(), ev, m_detached.m_window.getStateSnapshot().getScale().getX());
            }

            std::visit([&](const auto & payload) {
                using T = std::decay_t<decltype(payload)>;
                if constexpr (std::is_same_v<T, win::CloseRequestedEvent>) {
                    if (is_main) { m_running.store(false, std::memory_order_release); }
                    else if (is_det) { want_close_detached = true; }
                } else if constexpr (std::is_same_v<T, win::ResizeEvent>) {
                    if (is_main) { m_main.m_renderer->resize(payload.getPixelSize()); }
                    else if (is_det) { m_detached.m_renderer->resize(payload.getPixelSize()); }
                } else if constexpr (std::is_same_v<T, win::KeyPressedEvent>) {
                    if (is_main and payload.getKey() == win::KeyCode::eF11) {
                        const auto next_mode = m_main.m_window.isFullscreen() ? win::WindowMode::eWindowed : win::WindowMode::eBorderlessFullscreen;
                        (void)m_main.m_window.setWindowMode(next_mode);
                    } else if (is_main and payload.getKey() == win::KeyCode::eGrave) {
                        ImGui::SetCurrentContext(m_main.m_renderer->getImGuiContext());
                        const bool ctrl = win::has_flags(payload.getMods(), win::KeyModFlags::eControl);
                        if (ctrl or not ImGui::GetIO().WantTextInput) { m_show_overlay_console = not m_show_overlay_console; }
                    }
                }
            }, ev.getPayload());
        }

        if (want_close_detached) {
            m_detached.destroy();
            m_show_overlay_console = true;
        }
    }

    void renderMainWindow(float dt, bool & want_toggle_detach)
    {
        const auto main_snap = m_main.m_window.getStateSnapshot();
        if (main_snap.isMinimized() or main_snap.getPixelSize().isEmpty()) { return; }
        lcf::console_sandbox::begin_imgui_window_frame(m_main.m_renderer->getImGuiContext(), main_snap, dt);
        if (not m_main.m_renderer->beginFrame(0.08f, 0.11f, 0.16f)) { return; }

        ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f), ImGuiCond_FirstUseEver);
        ImGui::Begin("App Host", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::Text("F11: Toggle Borderless Fullscreen  |  ~: Toggle In-Window Console");
        if (ImGui::Button("Log Info")) { log::info("Button clicked from GUI host!"); }
        ImGui::SameLine();
        if (ImGui::Button("Log Warn")) { log::warn("Sample warning via lcf::log"); }
        ImGui::SameLine();
        if (ImGui::Button("Log Error")) { log::error("Sample error via lcf::log"); }
        ImGui::SameLine();
        if (ImGui::Button("Log Rainbow")) { log::info<log::rainbow>("Logger TrueColor gradient via lcf::log."); }
        ImGui::SameLine();
        if (ImGui::Button(m_detached.isValid() ? "Dock Console" : "Pop Out Console")) { want_toggle_detach = true; }
        ImGui::End();

        if (not m_detached.isValid() and m_show_overlay_console) {
            const ImVec2 disp_sz = ImGui::GetIO().DisplaySize;
            const float pad = 16.0f;
            const float top_y = std::min(disp_sz.y * 0.25f, 130.0f * std::max(1.0f, main_snap.getScale().getX()));
            ImGui::SetNextWindowPos(ImVec2(pad, top_y), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(ImVec2(std::max(320.0f, disp_sz.x - pad * 2.0f), std::max(240.0f, disp_sz.y - top_y - pad)), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Console (In-Window)")) {
                const auto acts = m_console_widget.draw(m_console, false);
                if (acts.m_request_toggle_detach) { want_toggle_detach = true; }
                if (acts.m_request_close_overlay) { m_show_overlay_console = false; }
            }
            ImGui::End();
        }

        m_main.m_renderer->endFrame();
    }

    void renderDetachedConsoleWindow(float dt, bool & want_toggle_detach)
    {
        if (not m_detached.isValid()) { return; }
        const auto det_snap = m_detached.m_window.getStateSnapshot();
        if (det_snap.isMinimized() or det_snap.getPixelSize().isEmpty()) { return; }
        lcf::console_sandbox::begin_imgui_window_frame(m_detached.m_renderer->getImGuiContext(), det_snap, dt);
        if (not m_detached.m_renderer->beginFrame(0.07f, 0.08f, 0.10f)) { return; }

        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        constexpr ImGuiWindowFlags k_fill =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin("##detached_console", nullptr, k_fill)) {
            if (m_console_widget.draw(m_console, true).m_request_toggle_detach) { want_toggle_detach = true; }
        }
        ImGui::End();
        m_detached.m_renderer->endFrame();
    }
private:
    win::Display m_display {};
    WakeSignal m_input_wake {};
    con::Console m_console {};
    con::HistoryBuffer m_history_buffer {};
    WindowSurface m_main {};
    WindowSurface m_detached {};
    lcf::console_sandbox::ConsoleWidget m_console_widget {};
    std::atomic<bool> m_running {true};
    std::atomic<bool> m_interrupted {false};
    bool m_show_overlay_console = true;
};

#endif

} // namespace

int main(int argc, char ** argv)
{
    namespace log = lcf::log;

    const std::span<char * const> args {argv + 1, static_cast<std::size_t>(std::max(argc - 1, 0))};
    const bool cli_mode = stdr::any_of(args, [](const char * a) noexcept { return std::string_view {a} == "--cli"; });

    log::LogOptions log_options;
    log_options.setLoggerName("app")
        .setLevel(log::Level::eTrace)
        .setDispatchMode(log::DispatchMode::eSync)
        .setConsoleOptions(log::ConsoleSinkOptions {}.setColorMode(log::ColorMode::eAlways));
    (void)log::configure(log_options);
    log::LogGuard log_guard {};

#if LCF_CONSOLE_SANDBOX_HAS_GUI
    if (not cli_mode) {
        GuiSession session {};
        return session.init() ? session.run() : 1;
    }
#endif
    return run_cli_mode();
}
