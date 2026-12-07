# macOS, SDL3, and Cross-Module Invariants

Non-obvious platform and cross-file contracts that have caused repeated regressions or deep source dives.

## SDL3 Cocoa behavior

- **`SDL_GetBasePath()` inside a `.app` returns `Contents/Resources/`**, not `Contents/MacOS/`. Use `src/path_util.h` (`ResolveAppPaths`, `ActiveGameDir`, `ActiveFirmwareDir`) rather than assuming the base path is the binary directory.
- **Avoid `SDL_OpenURL` for local file paths on macOS:** `CFURLCreateWithBytes` breaks on unencoded spaces and non-ASCII paths. Reveal folders/files via `/usr/bin/open` using `SDL_CreateProcess`.
- **File dialogs and cursor state:** `SDL_ShowOpenFileDialog` / `SDL_ShowOpenFolderDialog` distinguish errors (`files == nullptr` → report `SDL_GetError()`) from user cancellation (`files[0] == nullptr`). Restore cursor visibility after dismissing native `NSOpenPanel` sheets if you showed the cursor to open them.
- **`SDL_EVENT_QUIT` vs. `Cmd+Q`:** `SDL3Application -terminate:` calls `SDL_SendQuit()` directly without `applicationShouldTerminate:`. Do not treat every `SDL_EVENT_QUIT` on a child game as a `Cmd+Q` whole-collection exit without checking the `macos_dock_identity` quit path (closing a windowed game or receiving `SIGINT`/`SIGTERM` also posts `SDL_EVENT_QUIT`).
- **macOS `/var` symlink in tests:** `SDL_GetBasePath()` returns `/var/...` while `std::filesystem::canonical` returns `/private/var/...`. Compare paths with `std::filesystem::equivalent` in tests.
- **Borderless fullscreen window level:** `SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES="0"` drops `kCGMainMenuWindowLevel + 1` on focus loss (see `src/fullscreen_util.h`).

## Executable init order

- **`src/t3k_main.cpp` parses CLI arguments *after* `SDL_Init()`**, unlike `src/main.cpp`, `src/t81_main.cpp`, `src/txk_main.cpp`, and `src/launcher.cpp`. Anything that must run before `SDL_Init()` (such as setting `SDL_HINT_MAC_BACKGROUND_APP=1` for `--from-launcher`) must scan `argv` directly before `SDL_Init()`.
- **RAII for child window registration:** Use `ScopedChildWindow` (`src/macos_dock_identity.h`) across all 4 game entrypoints so early returns never leak notification observers.

## Game-file discovery and import contracts

- **TxK layout scanning (`src/txk_persist.h`):** `HasTxkTitleLayout` matches directories by `param.sfo` title ID regardless of folder name. Normalize trailing path separators and honor the `.import-` staging prefix so in-flight imports are never discovered as playable titles.
- **TxK licence files (`src/vita_pkg.h`):** `vitapkg::FindLicence` only matches `<pkg-stem>.rif` or `<content_id>.rif`. Reuse `src/vita_pkg.h` for `.rif`/`work.bin` header parsing and sanitize extracted content IDs before joining them onto destination paths.
- **T81 readiness (`src/launcher.cpp`):** `MissingGameFiles` checks `tempest.zip` for T81 readiness; keep `src/launcher_import.h` feedback aligned with `MissingGameFiles` (e.g., importing lone `temptube.zip` does not satisfy `tempest.zip`).
- **Launcher toast visibility (`src/launcher.cpp`):** Main-carousel `message` banners are hidden while Settings (`menu::IsOpen()`) or `MORE LLAMASOFT` (`more_open`) is open; surface status feedback in those overlays when triggered from them.
