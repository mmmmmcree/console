#include <console/Console.h>

#include <log/log.h>
#include <window/window.h>

#include "backend/imgui_lcf_win.h"
#include "backend/renderer.h"
#include "ui/console_widget.h"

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
namespace ex = lcf::console_example;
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

struct WindowSurface
{
    [[nodiscard]] static WindowSurface create(win::Display & display, const win::WindowOptions & options)
    {
        auto expected = display.createWindow(options);
        if (not expected) { return {}; }
        WindowSurface surface {.m_window = std::move(*expected)};
        const auto snap = surface.m_window.getStateSnapshot();
        surface.m_renderer = ex::WindowRenderer::create(surface.m_window.getNativeHandle(), snap.getPixelSize(), snap.getScale().getX());
        if (not surface.m_renderer) { surface.destroy(); }
        return surface;
    }

    [[nodiscard]] bool isValid() const noexcept { return static_cast<bool>(m_window) and static_cast<bool>(m_renderer); }

    void destroy()
    {
        m_renderer.reset();
        if (m_window) { (void)m_window.destroy(); }
    }

    void feedEvent(const win::Event & ev) const
    {
        ex::feed_window_event_to_imgui(m_renderer->getImGuiContext(), ev, m_window.getStateSnapshot().getScale().getX());
    }

    [[nodiscard]] bool beginFrame(float dt, std::array<float, 3> rgb, float & out_scale) const
    {
        const auto snap = m_window.getStateSnapshot();
        if (snap.isMinimized() or snap.getPixelSize().isEmpty()) { return false; }
        out_scale = snap.getScale().getX();
        ex::begin_imgui_window_frame(m_renderer->getImGuiContext(), snap, dt);
        return m_renderer->beginFrame(rgb[0], rgb[1], rgb[2]);
    }

    win::Window m_window {};
    std::unique_ptr<ex::WindowRenderer> m_renderer {};
};

void append_candidates(
    con::CompletionResult & out, std::span<const CommandSpec> specs,
    std::size_t begin_byte, std::size_t end_byte, std::string_view token, std::string_view suffix = {})
{
    for (const CommandSpec & spec : specs) {
        if (not spec.m_name.starts_with(token)) { continue; }
        out.m_candidates.push_back(con::CompletionCandidate {
            .m_replace_begin = begin_byte,
            .m_replace_end = end_byte,
            .m_insert_text = std::string {spec.m_name} + std::string {suffix},
            .m_label = suffix.empty() ? std::string {} : std::string {spec.m_name},
            .m_description = std::string {spec.m_description},
        });
    }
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
        m_console.setCompletionProvider([this](con::CompletionContext ctx) { return this->completeInput(ctx); });
        m_console.setInterruptCallback([this] { m_interrupted.store(true, std::memory_order_release); });

        m_main = WindowSurface::create(
            m_display,
            win::WindowOptions {}.setTitle("lcf::console + lcf::win + lcf::log Example (~ Console / F11 Fullscreen)").setSizeRatio(0.6f, 0.6f));
        if (not m_main.isValid()) {
            log::error("Failed to initialize main window or GPU renderer.");
            return false;
        }
        return true;
    }

    [[nodiscard]] int run()
    {
        std::thread io_thread([this] {
            while (not m_console.isStopRequested()) {
                m_console.drainReadyIo();
                if (m_console.canWait()) { (void)m_console.wait(); }
            }
            m_console.drainReadyIo();
        });

        std::thread cli_thread([this] {
            log::info("lcf::console imgui_host example ready. Type '/help' for slash commands.");
            while (m_running.load(std::memory_order_acquire)) {
                while (auto line = m_console.tryPopSubmittedLine()) {
                    if (not this->handleCommand(*line)) { return; }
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
            const float dt = std::chrono::duration<float>(now - std::exchange(last_frame, now)).count();
            bool want_toggle_detach = false;
            this->renderMainWindow(dt, want_toggle_detach);
            this->renderDetachedWindow(dt, want_toggle_detach);
            if (want_toggle_detach) { this->toggleDetachedConsole(); }
        }

        m_detached.destroy();
        m_main.destroy();
        m_running.store(false, std::memory_order_release);
        m_input_wake.wake();
        cli_thread.join();
        m_console.requestStop();
        io_thread.join();
        m_console.detachStandardStreams();
        return 0;
    }
private:
    [[nodiscard]] con::CompletionResult completeInput(con::CompletionContext ctx)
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
                append_candidates(result, k_log_levels, k_log_prefix.size(), cursor, token, " ");
            }
        } else if (prefix.front() == '/' and prefix.find(' ') == std::string_view::npos) {
            append_candidates(result, k_commands, 0u, cursor, prefix);
        }

        if (cursor != input.size()) { return result; }
        if (not result.m_candidates.empty()) {
            const auto & first = result.m_candidates.front();
            const std::string_view token = prefix.substr(first.getReplaceBegin());
            if (first.getInsertText().size() > token.size() and first.getInsertText().starts_with(token)) {
                result.m_inline_hint.assign(first.getInsertText().substr(token.size()));
                return result;
            }
        }
        (void)m_console.readHistory(m_history_buffer);
        for (std::string_view entry : m_history_buffer | stdv::reverse) {
            if (entry.size() > prefix.size() and entry.starts_with(prefix)) {
                result.m_inline_hint.assign(entry.substr(prefix.size()));
                break;
            }
        }
        return result;
    }

    [[nodiscard]] bool handleCommand(std::string_view line)
    {
        if (line.empty()) { return true; }
        if (line.front() != '/') { log::info("[stdin] {}", line); return true; }
        if (line == "/quit" or line == "/exit") {
            log::info("Shutdown requested from CLI.");
            m_running.store(false, std::memory_order_release);
            m_display.wake();
            return false;
        }
        if (line == "/help") {
            std::string help = "Commands:";
            for (const CommandSpec & cmd : k_commands) {
                help += std::format("\n  {:<12} {}", cmd.m_name, cmd.m_description);
            }
            log::info("{}", help);
        } else if (line == "/clear") {
            std::cout << "\x1b[2J" << std::flush;
        } else if (line == "/colors") {
            log::info<log::rainbow>("Logger TrueColor gradient via lcf::log.");
        } else if (line == "/progress") {
            this->runProgressDemo();
        } else if (line.starts_with("/cout ")) {
            std::cout << line.substr(6u) << '\n';
        } else if (line.starts_with("/cerr ")) {
            std::cerr << line.substr(6u) << '\n';
        } else if (line.starts_with("/log ")) {
            const std::string_view args = line.substr(5u);
            const std::size_t sp = args.find(' ');
            std::string_view lvl = "info";
            std::string_view msg = args;
            if (sp != std::string_view::npos) {
                lvl = args.substr(0u, sp);
                msg = args.substr(sp + 1u);
            }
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

    void runProgressDemo()
    {
        m_interrupted.store(false, std::memory_order_release);
        (void)m_console.setInputPrompt("busy> ");
        bool cancelled = false;
        for (int pct = 0; pct <= 100; pct += 5) {
            if (m_interrupted.load(std::memory_order_acquire) or not m_running.load(std::memory_order_acquire)) {
                cancelled = true;
                break;
            }
            std::cout << std::format("\r\x1b[33mWorking: [{:<20}] {:3d}%\x1b[0m", std::string(static_cast<std::size_t>(pct / 5), '#'), pct) << std::flush;
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
        std::cout << '\n' << std::flush;
        (void)m_console.setInputPrompt("> ");
        if (cancelled) { log::warn("Progress interrupted."); }
        else { log::info("Progress complete."); }
    }

    [[nodiscard]] WindowSurface * surfaceForWindow(win::WindowId id) noexcept
    {
        if (id == m_main.m_window.getId()) { return &m_main; }
        if (m_detached.isValid() and id == m_detached.m_window.getId()) { return &m_detached; }
        return nullptr;
    }

    void toggleDetachedConsole()
    {
        if (m_detached.isValid()) {
            m_detached.destroy();
            m_show_overlay_console = true;
            return;
        }
        m_detached = WindowSurface::create(
            m_display, win::WindowOptions {}.setTitle("lcf::console (Detached)").setLogicalSize({760u, 480u}));
    }

    void processWindowEvents()
    {
        (void)m_display.dispatchOsEvents();
        std::array<win::Event, 128> batch {};
        bool want_close_detached = false;

        for (const auto & ev : m_display.drainEvents(batch)) {
            WindowSurface * surface_p = this->surfaceForWindow(ev.getWindowId());
            if (not surface_p) { continue; }
            surface_p->feedEvent(ev);
            const bool is_main = (surface_p == &m_main);

            std::visit([&](const auto & payload) {
                using T = std::decay_t<decltype(payload)>;
                if constexpr (std::is_same_v<T, win::CloseRequestedEvent>) {
                    if (is_main) { m_running.store(false, std::memory_order_release); }
                    else { want_close_detached = true; }
                } else if constexpr (std::is_same_v<T, win::ResizeEvent>) {
                    surface_p->m_renderer->resize(payload.getPixelSize());
                } else if constexpr (std::is_same_v<T, win::KeyPressedEvent>) {
                    if (not is_main) { return; }
                    if (payload.getKey() == win::KeyCode::eF11) {
                        const auto mode = m_main.m_window.isFullscreen() ? win::WindowMode::eWindowed : win::WindowMode::eBorderlessFullscreen;
                        (void)m_main.m_window.setWindowMode(mode);
                    } else if (payload.getKey() == win::KeyCode::eGrave) {
                        ImGui::SetCurrentContext(m_main.m_renderer->getImGuiContext());
                        if (win::has_flags(payload.getMods(), win::KeyModFlags::eControl) or not ImGui::GetIO().WantTextInput) {
                            m_show_overlay_console = not m_show_overlay_console;
                        }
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
        float scale = 1.0f;
        if (not m_main.beginFrame(dt, {0.08f, 0.11f, 0.16f}, scale)) { return; }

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
            const float top_y = std::min(disp_sz.y * 0.25f, 130.0f * std::max(1.0f, scale));
            ImGui::SetNextWindowPos(ImVec2(pad, top_y), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(ImVec2(std::max(320.0f, disp_sz.x - pad * 2.0f), std::max(240.0f, disp_sz.y - top_y - pad)), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Console (In-Window)")) {
                const auto acts = m_console_widget.draw(m_console, false);
                want_toggle_detach |= acts.m_request_toggle_detach;
                if (acts.m_request_close_overlay) { m_show_overlay_console = false; }
            }
            ImGui::End();
        }
        m_main.m_renderer->endFrame();
    }

    void renderDetachedWindow(float dt, bool & want_toggle_detach)
    {
        float scale = 1.0f;
        if (not m_detached.isValid() or not m_detached.beginFrame(dt, {0.07f, 0.08f, 0.10f}, scale)) { return; }

        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        constexpr ImGuiWindowFlags k_fill =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin("##detached_console", nullptr, k_fill)) {
            want_toggle_detach |= m_console_widget.draw(m_console, true).m_request_toggle_detach;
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
    ex::ConsoleWidget m_console_widget {};
    std::atomic<bool> m_running {true};
    std::atomic<bool> m_interrupted {false};
    bool m_show_overlay_console = true;
};

} // namespace

int main()
{
    namespace log = lcf::log;
    log::LogOptions log_options;
    log_options.setLoggerName("app")
        .setLevel(log::Level::eTrace)
        .setDispatchMode(log::DispatchMode::eSync)
        .setConsoleOptions(log::ConsoleSinkOptions {}.setColorMode(log::ColorMode::eAlways));
    (void)log::configure(log_options);
    log::LogGuard log_guard {};

    GuiSession session {};
    return session.init() ? session.run() : 1;
}
