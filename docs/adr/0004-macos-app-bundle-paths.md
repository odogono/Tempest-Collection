# Split read-only macOS .app bundle contents from writable Application Support user data

On macOS, SDL3's `SDL_GetBasePath()` returns `TempestCollection.app/Contents/Resources/` inside an `.app` bundle (unlike Windows' flat folder or portable `build/` runs), and mutating anything inside the bundle invalidates code signatures or fails when installed in `/Applications/`. We detect bundled execution when the running executable lives under `*.app/Contents/MacOS/` (via `_NSGetExecutablePath`), keep sibling executables (`TempestCollection`, `t2k`, `t3k`, `t81`) in `Contents/MacOS/`, shared libraries in `Contents/Frameworks/`, and static assets (`art/`, `sounds/`, `steam_art/`, `licences/`, `README.txt`) in `Contents/Resources/`, while routing default writable `userdata/` to `~/Library/Application Support/TempestCollection/userdata` and discovering player game files from `<dir-containing-.app>/game` first and `~/Library/Application Support/TempestCollection/game` second (auto-created on first launch). Non-bundled runs (such as `build/tempest` during development) keep the existing flat `<base>/userdata` and `<base>` / repo-root search layout unchanged.

## Considered Options

- **Strictly `~/Library/Application Support/TempestCollection/{game,userdata}` with no beside-`.app` probe**: Keeps all user files in one canonical macOS directory, but breaks portable setups where a user keeps `TempestCollection.app` and a `game/` folder together on an external drive or Desktop.
- **Store `game/` and `userdata/` beside `TempestCollection.app` only**: Mirrors Windows' flat folder layout, but fails with permission errors when the `.app` is dragged into `/Applications/` and clutters `/Applications/` with loose folders.
- **Set `SDL_FILESYSTEM_BASE_DIR_TYPE=parent` in `Info.plist`**: Avoids `Contents/Resources/` for `SDL_GetBasePath()`, but breaks locating bundled `art/`, `sounds/`, `steam_art/`, and `Contents/Frameworks/` dylibs relative to `SDL_GetBasePath()`, and still attempts writes next to `/Applications/TempestCollection.app`.

## Consequences

- `TempestCollection.app` stays strictly read-only at runtime, preserving ad-hoc and future Developer ID code signatures even when installed in `/Applications/`.
- Both portable (`<parent-of-.app>/game`) and standard macOS (`~/Library/Application Support/TempestCollection/game`) game-file placements work out of the box, while `--userdata=` still overrides `userdata/` for scripted/test runs.
- Issue #15 (`txk` / Vita3K integration) can place writable `system/vita3k/` alongside `userdata/` under `~/Library/Application Support/TempestCollection/system` using the same bundle-detection helper.
