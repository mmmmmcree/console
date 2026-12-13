# lcf::console

Zero-third-party-dependency C++23 headless console core library (`LCFConsole::console`, module `lcf.console`) for process standard stream takeover (`stdin`/`stdout`/`stderr`), ANSI SGR styled ring buffering, and UTF-8 line editing.

## Features

- **Zero external dependencies, zero internal threads**: Pure C++23 + minimal private OS APIs (Win32 Overlapped Named Pipes + `WaitForMultipleObjects`, POSIX `poll` with `eventfd` when detected by CMake or a self-pipe otherwise). No windowing or rendering dependencies in the core library.
- **Externally driven I/O draining & wake interface**: Exposes `drainReadyIo()`, `wait()`, `waitUntil(deadline)`, `canWait()`, `wake()` (`wakeable_c<Console>`), `requestStop()`, `setWakeTarget()`, `getSnapshot()`, and non-blocking `tryPopSubmittedLine()` so the host thread or event loop drives I/O and waits without spawning internal threads.
- **Standard stream takeover + Tee mirroring**: Intercepts `std::cout`, `std::cerr`, `printf`, and any logger writing to `stdout`/`stderr`, mirroring back to the host terminal (`pwsh`/`bash`) and accepting host terminal input alongside in-app input into `std::cin` by default (each individually disableable via `ConsoleFlags`).
- **ANSI SGR parser + PMR ring buffer**: Streaming parser supporting 16-color, 256-color, 24-bit TrueColor RGB, text style flags, `\r` in-place progress overwrites, and `ESC[2J]`/`ESC[2K]` clears with zero steady-state heap allocations when backed by a fixed PMR resource.
- **UTF-8 line editor + minimal extension protocols**: Codepoint-safe cursor/word/range editing driven by semantic `EditAction`s, history ring with draft preservation and seed/snapshot hooks (`pushHistory`, `readHistory(HistoryBuffer)`), dynamic prompt (`setInputPrompt`), interrupt hook (`setInterruptCallback`, `triggerInterrupt`), and stateless completion/hint protocol (`setCompletionProvider`, `queryCompletions`).
- **Renderer-agnostic read-only snapshots**: Exposes a lock-free caller-owned contiguous range buffer (`ReadBuffer` via `console.readLines(buffer)`), `ConsoleSnapshot`, owned `InputState` (`copyInputState()`), and wakeable notifications (`AnyWakeableRef`) so any renderer (Dear ImGui, custom GPU text renderer, or CLI/remote host) can present the same console in-window or in a detached OS window without ever holding internal locks.

## Resource and threading contracts

- Use `storage_requirements_of<Console>(options)` and `storage_requirements_of<ReadBuffer>(options.getReadBufferCapacity())` (or `console.getReadBufferCapacity()`) with matching capacities for construction and reservation. The budget covers one editor snapshot. Overlapping or reentrant long inputs may need extra PMR storage. Owned string results and user callbacks (including `std::function` copies) can allocate independently.
- Standard streams are process-wide. Use one owner and serialize attach, detach, drain, wait and destruction. Pipe writes can block until a reader makes progress. Keep non-owning wake targets alive until all in-flight notifications finish.

## Build, Examples & Sandbox

```bash
cmake --preset clang -DLCF_CONSOLE_USE_MODULES=ON
cmake --build build/clang --config Debug
```

- `sandbox/sandbox.cpp` registers `console_sandbox` (smoke test / quick scratchpad, built by default).
- `examples/cli/cli_main.cpp` registers `console_example_cli` (zero-dependency terminal CLI example, built by default).
- `examples/imgui_host/imgui_host_main.cpp` registers `console_example_imgui_host` when `-DLCF_CONSOLE_EXAMPLE_IMGUI_HOST=ON` is set, demonstrating `lcf::console` + `lcf::win` + `lcf::log` + Dear ImGui (Direct3D 11 on Windows, Metal on macOS, OpenGL 3 + EGL via `dlopen` on Linux): `F11` toggles borderless fullscreen, `` ` `` / `Ctrl+`` ` `` toggles the in-window console overlay, and **Pop Out / Dock** moves the live console between the main window and a second OS window.
