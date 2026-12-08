# lcf::console

Zero-third-party-dependency C++23 headless console core library (`LCFConsole::console`, module `lcf.console`) for process standard stream takeover (`stdin`/`stdout`/`stderr`), ANSI SGR styled ring buffering, and UTF-8 line editing.

## Features

- **Zero external dependencies, zero internal threads**: Pure C++23 + minimal private OS APIs (Win32 Overlapped Named Pipes + `WaitForMultipleObjects`, Linux `poll` + `eventfd`, macOS `poll` + self-pipe). No windowing or rendering dependencies in the core library.
- **Externally driven I/O pump & wake interface**: Exposes `StepReport`, `driveOne()`, `pump()`, `waitUntil()`, `canWait()`, `hasPending()`, `wake()` (`wakeable_c<Console>`), `requestStop()`, `setWakeTarget()`, `getSnapshot()`, and non-blocking `tryPopSubmittedLine()` so the host thread or event loop drives I/O and waits without spawning internal threads.
- **Standard stream takeover + Tee mirroring**: Intercepts `std::cout`, `std::cerr`, `printf`, and any logger writing to `stdout`/`stderr`, while optionally mirroring back to the parent terminal (`pwsh`/`bash`) and forwarding parent terminal input alongside in-app input into `std::cin`.
- **ANSI SGR parser + PMR ring buffer**: Streaming parser supporting 16-color, 256-color, 24-bit TrueColor RGB, text style flags, `\r` in-place progress overwrites, and `ESC[2J]`/`ESC[2K]` clears with zero steady-state heap allocations when backed by a fixed PMR resource.
- **UTF-8 line editor**: Codepoint-safe cursor editing, history ring with draft preservation, and completion callback hook.
- **Renderer-agnostic read-only snapshots**: Exposes a lock-free caller-owned contiguous range buffer (`ReadBuffer` via `sync(console)` or `console.readLines()`), `ConsoleSnapshot`, owned `InputState` (`copyInputState()`), and wakeable notifications (`AnyWakeableRef`) so any renderer (Dear ImGui, custom GPU text renderer, or CLI/remote host) can present the same console in-window or in a detached OS window without ever holding internal locks.

## Build & Sandbox

```bash
cmake --preset clang -DLCF_CONSOLE_USE_MODULES=ON
cmake --build build/clang --config Debug
```

`tests/sandbox` registers the top-level `console_sandbox` executable demonstrating `lcf::console` + `lcf::win` + `lcf::log` + Dear ImGui (Direct3D 11 on Windows, Metal on macOS, OpenGL 3 + EGL via `dlopen` on Linux):
- `--cli`: pure terminal CLI mode (no window)
- `--smoke`: headless automated verification (in-window + detached window + `std::cin`/`std::cout`/`lcf::log`)
- Default GUI mode: `F11` toggles borderless fullscreen, `` ` `` / `Ctrl+`` ` `` toggles the in-window console overlay, and **Pop Out / Dock** moves the live console between the main window and a second OS window.
