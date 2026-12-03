# Load libsndfile dynamically at runtime on macOS for T3K disc compression

Tempest Collection's launcher compresses Tempest 3000 disc images (`.iso` / `.mdf` / `.img`) into a **Compressed Disc** (`.nuz`) by encoding the 19 PCM music tracks to Ogg Vorbis using `libsndfile` (LGPL-2.1). On macOS, instead of linking `libsndfile` at build time (statically or dynamically), the launcher loads `libsndfile` at runtime via `SDL_LoadObject` / `SDL_LoadFunction` — matching the Windows DLL pattern and the libretro host (`lr_host.cpp`). At runtime, `t3k_compress` probes in order: `<base>/libsndfile.1.dylib`, `<base>/libsndfile.dylib`, `<base>/../Frameworks/libsndfile.1.dylib` (for `.app` bundles), `/opt/homebrew/opt/libsndfile/lib/libsndfile.1.dylib`, `/usr/local/opt/libsndfile/lib/libsndfile.1.dylib`, and bare `libsndfile.1.dylib` / `libsndfile.dylib` (honoring `@rpath` and `DYLD_LIBRARY_PATH`). If no library is found, the launcher still runs normally and reports an actionable error only if compression is invoked.

## Considered Options

- **Build-time dynamic linking (`find_package(SndFile)` / `-lsndfile`)**: Replaces function-pointer loading with direct C API calls and preserves LGPL-2.1 compliance, but makes `libsndfile` a hard build and launch dependency — `tempest` would refuse to start at all on machines without `libsndfile` even when the user never compresses a Tempest 3000 disc.
- **Static linking (`libsndfile.a` + codec archives)**: Avoids `.dylib` relocation in `.app` packaging, but introduces LGPL-2.1 relinking obligations for distributed binaries and pulls in Homebrew's 7 transitive codec dependencies (`libogg`, `libvorbis`, `libvorbisenc`, `libFLAC`, `libopus`, `libmpg123`, `libmp3lame`).

## Consequences

- `tempest` builds cleanly on macOS without requiring `libsndfile` to be installed at compile time, and runs cleanly even if `libsndfile` is absent at runtime.
- Issue #8 (`.app` bundle packaging) can place `libsndfile.1.dylib` (and its rewritten transitive codec dylibs) in `Contents/Frameworks/` or beside the executable without changing the launcher binary or linking strategy.
- LGPL-2.1 dynamic-loading separation matches the existing Windows architecture (`third_party/libsndfile/NOTES.txt`).
