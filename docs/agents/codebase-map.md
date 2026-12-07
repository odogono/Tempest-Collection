# Codebase Map

## Executables and entrypoints

| Binary | Bundle binary | Entrypoint | Core / runtime |
| --- | --- | --- | --- |
| `tempest` | `Contents/MacOS/TempestCollection` | `src/launcher.cpp` | Launcher UI (`src/launcher_view.cpp`, `src/launcher_sound.cpp`) |
| `t2k` | `Contents/MacOS/t2k` | **`src/main.cpp`** (not `t2k_main.cpp`) | Virtual Jaguar (`third_party/virtualjaguar`, `src/host.cpp`, `src/remaster.cpp`) |
| `t3k` | `Contents/MacOS/t3k` | `src/t3k_main.cpp` | Native T3K (`src/t3k_runtime/`, `src/t3k_native.cpp`) |
| `t81` | `Contents/MacOS/t81` | `src/t81_main.cpp` | MAME libretro (`src/lr_host.cpp`, `src/t81_vectors.cpp`) |
| `txk` | `Contents/MacOS/txk` | `src/txk_main.cpp` | Vita3K libretro + MoltenVK (`src/lr_host.cpp`) |

## macOS platform modules

- `src/path_util.h` — `.app` bundle path resolution (`ActiveGameDir`, `ActiveFirmwareDir`, writable `system/` fallback; see `docs/adr/0004-macos-app-bundle-paths.md`).
- `src/macos_dock_identity.h` / `src/macos_dock_identity.mm` — single Dock icon via `NSApplicationActivationPolicyAccessory` and activation forwarding (see `docs/adr/0006-macos-accessory-child-dock-identity.md`).
- `src/app_icon.h` — runtime window/Dock icon loading (`AppIcon.png` / `res/icon_macos_1024.png`).
- `src/fullscreen_util.h` — borderless fullscreen & macOS window-level helpers.
- `tools/macos/txk.entitlements` — JIT entitlements for `txk` under Hardened Runtime.

## Game-file discovery and import ownership

Keep format parsing and staging conventions in their owning headers rather than duplicating them in `src/launcher.cpp`:

- `src/vita_pkg.h` — `.pkg` / `.rif` / `work.bin` parsing and `vitapkg::FindLicence` (matches `<pkg-stem>.rif` or `<content_id>.rif`).
- `src/txk_persist.h` — TxK game layout detection (`HasTxkTitleLayout`, `FindGame`) and `.import-` staging prefix handling.
- `src/launcher_import.h` — drag-and-drop and file-picker classification, atomic staging, and rollback.
- `src/launcher.cpp` — `MissingGameFiles` readiness checks (must stay consistent with `launcher_import.h` and `txk_persist.h`).
