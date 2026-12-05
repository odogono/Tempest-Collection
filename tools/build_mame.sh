#!/usr/bin/env bash
# Builds the MAME libretro core (third_party/mame-libretro, libretro/mame) with only the Tempest driver
# (src/mame/atari/tempest.cpp):
#   macOS (arm64): third_party/mame-libretro/tempest_libretro.dylib (Apple Clang, native arm64)
#   Windows:       third_party/mame-libretro/tempest_libretro.dll (MinGW-w64 gcc from third_party/strawberry)
#
# Environment overrides:
#   MAME_SRC_DIR              Path to the patched mame-libretro checkout (default: $ROOT/third_party/mame-libretro)
#   MACOSX_DEPLOYMENT_TARGET  macOS minimum deployment target (default: 13.0)
# Extra args go to make (e.g. -j8, REGENIE=1, clean).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MAME_DIR="${MAME_SRC_DIR:-$ROOT/third_party/mame-libretro}"

if [ ! -d "$MAME_DIR" ]; then
  echo "error: MAME source directory not found: $MAME_DIR" >&2
  echo "Run: bash tools/get_third_party.sh mame" >&2
  exit 1
fi

# MAME's Makefile.libretro unconditionally validates ANDROID_NDK_HOME whenever it is non-empty,
# even on platform=osx and platform=win. Unset stale Android env vars so host builds don't fail.
unset ANDROID_NDK_HOME ANDROID_NDK_ROOT

OS="$(uname -s)"
if [ "$OS" = "Darwin" ]; then
  ARCH="${MAME_ARCH:-$(uname -m)}"
  if [ "$ARCH" != "arm64" ]; then
    echo "error: macOS build currently targets Apple Silicon (arm64), got: $ARCH" >&2
    exit 1
  fi
  SDK_PATH="${LIBRETRO_APPLE_ISYSROOT:-$(xcrun --show-sdk-path)}"
  DEPLOY_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
  APPLE_PLATFORM="${LIBRETRO_APPLE_PLATFORM:-arm64-apple-macos${DEPLOY_TARGET}}"
  JOBS="$(sysctl -n hw.ncpu)"
  PYTHON_BIN="${PYTHON_EXECUTABLE:-$(command -v python3)}"

  cd "$MAME_DIR"
  # Upstream libretro/mame Makefile.libretro's `platform=osx` branch hardcodes x86_64 unless CROSS_COMPILE=1 is set
  # (its arm64 stanza lives under `ifeq ($(CROSS_COMPILE),1)` and selects `macosx_arm64_clang` + `PLATFORM=arm64`).
  # We also pass SDL3 include headers with -DSDLMAME_SDL3 in case any libretro OSD key-table TU includes SDL headers.
  make -f Makefile.libretro \
    platform=osx \
    CROSS_COMPILE=1 \
    LIBRETRO_APPLE_PLATFORM="$APPLE_PLATFORM" \
    LIBRETRO_APPLE_ISYSROOT="$SDK_PATH" \
    ARCHOPTS="-target ${APPLE_PLATFORM} -isysroot ${SDK_PATH} -arch arm64 -DSDLMAME_SDL3 -I${ROOT}/third_party/SDL/include" \
    SUBTARGET=tempest \
    SOURCES=src/mame/atari/tempest.cpp \
    PYTHON_EXECUTABLE="$PYTHON_BIN" \
    NOWERROR=1 \
    -j"$JOBS" "$@"

  CORE="$MAME_DIR/tempest_libretro.dylib"
  if [ ! -f "$CORE" ]; then
    echo "error: expected core not produced: $CORE" >&2
    exit 1
  fi

  # Normalize install name (MAME's GENie links with a relative ../../../../../tempest_libretro.dylib id)
  # and refresh the arm64 ad-hoc signature so dlopen / future .app bundling works cleanly.
  install_name_tool -id "@rpath/tempest_libretro.dylib" "$CORE"
  codesign --force --sign - "$CORE"

  # Verify arm64 slice and required exported C symbols (retro_run, llama_mame_lines, and llama_mame_ram).
  if ! file "$CORE" | grep -q "arm64"; then
    echo "error: $CORE is not arm64: $(file "$CORE")" >&2
    exit 1
  fi
  SYMS="$(nm -gU "$CORE")"
  for sym in _retro_run _llama_mame_lines _llama_mame_ram; do
    if ! printf '%s\n' "$SYMS" | grep -qE "[[:space:]]${sym}\$"; then
      echo "error: $CORE is missing required exported symbol ${sym}" >&2
      echo "hint: if third_party/mame-libretro is an older checkout, re-fetch and rebuild:" >&2
      echo "      rm -rf third_party/mame-libretro && bash tools/get_third_party.sh mame && bash tools/build_mame.sh" >&2
      exit 1
    fi
  done
  echo "OK: built and verified $CORE ($(file -b "$CORE"))"
else
  # Windows (Git Bash): MAME's makefiles want a POSIX shell + coreutils (Git's), and the compiler is the MinGW-w64 gcc
  # that ships with the portable Strawberry Perl in third_party/strawberry (GNU make 4.4 too).
  MINGW="$ROOT/third_party/strawberry/c"
  export PATH="$MINGW/bin:$PATH"
  export MSYSTEM=MINGW64
  cd "$MAME_DIR"
  # The libretro OSD's Windows key table wants SDL headers (its CI has MSYS2's SDL2): our SDL3 headers do, through
  # SDLMAME_SDL3 (only the scancode names are used; nothing links SDL).
  mingw32-make -f Makefile.libretro platform=win MINGW64="$MINGW" CC=gcc CXX=g++ AR=ar \
    ARCHOPTS="-DSDLMAME_SDL3 -I$ROOT/third_party/SDL/include" \
    SUBTARGET=tempest SOURCES=src/mame/atari/tempest.cpp PYTHON_EXECUTABLE=python NOWERROR=1 \
    -j"$(nproc)" "$@"
fi
