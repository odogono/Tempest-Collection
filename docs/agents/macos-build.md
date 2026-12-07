# macOS Build, Test, and Packaging Guide

## Fast build and unit tests (no core rebuilds)

Use CMake + Ninja directly when iterating on C++/ObjC++ code and tests:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure -j
```

Run repo hygiene checks (ADR numbering, `third_party/patches/` format, conflict markers):

```sh
python3 tools/check_repo_hygiene.py
```

## Full macOS build and `.app` / `.dmg` packaging

- **Build app binaries, tests, and cores:** `bash tools/build_macos.sh [--skip-cores] [--allow-missing-mame] [--allow-missing-vita3k] [--reconfigure] [--no-tests]`
  - Builds CTest targets by default (omit with `--no-tests`).
- **Package `.app` / `.zip` / `.dmg`:**
  ```sh
  bash tools/package_macos.sh [--skip-build] [--zip|--release] [--dmg] [--out PATH]
  ```
  - Accepts both `--out PATH` and `--out=PATH` (relative paths resolve against `$PWD`).
  - Inside the packaged `.app`, the launcher binary is `Contents/MacOS/TempestCollection` (renamed from `build/tempest`), while game binaries keep `t2k`, `t3k`, `t81`, `txk`.
- **Regenerate macOS app icon (`res/icon_macos_1024.png`):** Pillow is not in macOS system Python; run via `uv`:
  ```sh
  uv run --with pillow python3 tools/make_icon.py
  ```

## Shared prebuilt core cache across worktrees

Fresh worktrees do not contain gitignored core builds (`tempest_libretro.dylib`, `vita3k_libretro.dylib`, `libMoltenVK.dylib`, `libsndfile.1.dylib`). Both scripts auto-discover prebuilt dylibs from:

```text
${TEMPEST_MACOS_CACHE:-$HOME/.cache/tempest-collection/macos}
```

- `tools/build_macos.sh` resolves the 3 emulator dylibs (`tempest_libretro.dylib`, and `vita3k_libretro.dylib` + `libMoltenVK.dylib` as a matched pair):
  1. Explicit env override (`T81_CORE_PATH`, `TXK_CORE_PATH`, `TXK_MOLTENVK_PATH`)
  2. Local checkout output (`third_party/mame-libretro/`, `build_vita3k/`)
  3. Shared cache (`$TEMPEST_MACOS_CACHE/<filename>`)
- `tools/package_macos.sh` resolves all 4 dylibs (including `libsndfile.1.dylib`), checking explicit env overrides (`*_PATH`), then local build outputs (`MAME_SRC_DIR`, `VITA3K_BUILD_DIR`, `LIBSNDFILE_BUILD_DIR`, `BUILD_DIR`), then `$TEMPEST_MACOS_CACHE` (and Homebrew last for `libsndfile`).

Populate the cache once after building cores:

```sh
mkdir -p ~/.cache/tempest-collection/macos
cp third_party/mame-libretro/tempest_libretro.dylib \
   build_vita3k/lib/Release/vita3k_libretro.dylib \
   build_vita3k/external/MoltenVK/dylib/macOS/libMoltenVK.dylib \
   build_libsndfile/libsndfile.1.dylib \
   ~/.cache/tempest-collection/macos/
```
