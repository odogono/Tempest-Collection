#!/usr/bin/env bash
# Builds the Vita3K libretro core (third_party/vita3k-libretro) on macOS arm64 ->
#   build_vita3k/lib/Release/vita3k_libretro.dylib
# and downloads/verifies Vita3K's SHA-256-pinned MoltenVK ->
#   build_vita3k/external/MoltenVK/dylib/macOS/libMoltenVK.dylib
#
# Mirrors upstream CI preset ci-macos-arm64: Ninja Multi-Config, Apple Clang,
# static Boost (VITA3K_FORCE_CUSTOM_BOOST=ON), static OpenSSL (FORCE_BUILD_OPENSSL_MAC=ON),
# and BUILD_LIBRETRO=ON. Also disables SDL3's macOS Objective-C backends inside the
# headless libretro core to avoid duplicate ObjC class warnings when loaded into txk.
#
# Environment overrides:
#   VITA3K_SRC_DIR            Path to patched vita3k-libretro checkout (default: $ROOT/third_party/vita3k-libretro)
#   VITA3K_BUILD_DIR          CMake build directory (default: $ROOT/build_vita3k)
#   MACOSX_DEPLOYMENT_TARGET  macOS minimum deployment target (default: 13.0)
#   VITA3K_RECONFIGURE        Set to 1 to force CMake reconfigure when build.ninja already exists
#
# CLI options:
#   --reconfigure             Force CMake reconfigure before building
#   Remaining arguments are forwarded to `cmake --build`.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="${VITA3K_SRC_DIR:-$ROOT/third_party/vita3k-libretro}"
OUT="${VITA3K_BUILD_DIR:-$ROOT/build_vita3k}"

if [ "$(uname -s)" != "Darwin" ]; then
  echo "error: tools/build_vita3k.sh is for macOS (use tools/build_vita3k.bat on Windows)" >&2
  exit 1
fi

ARCH="${VITA3K_ARCH:-$(uname -m)}"
if [ "$ARCH" != "arm64" ]; then
  echo "error: macOS build currently targets Apple Silicon (arm64), got: $ARCH" >&2
  exit 1
fi

if [ ! -d "$SRC" ]; then
  echo "error: Vita3K source directory not found: $SRC" >&2
  echo "Run: bash tools/get_third_party.sh vita3k" >&2
  exit 1
fi

RECONFIGURE="${VITA3K_RECONFIGURE:-0}"
BUILD_ARGS=()
for arg in "$@"; do
  if [ "$arg" = "--reconfigure" ]; then
    RECONFIGURE=1
  else
    BUILD_ARGS+=("$arg")
  fi
done

DEPLOY_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
export MACOSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET"
export CMAKE_POLICY_VERSION_MINIMUM=3.5

CCACHE_ARGS=()
if command -v ccache >/dev/null 2>&1; then
  CCACHE_ARGS+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

if [ ! -f "$OUT/build.ninja" ] || [ "$RECONFIGURE" = "1" ]; then
  cmake -S "$SRC" -B "$OUT" -G "Ninja Multi-Config" \
    -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET" \
    -DBUILD_LIBRETRO=ON \
    -DFORCE_BUILD_OPENSSL_MAC=ON \
    -DVITA3K_FORCE_CUSTOM_BOOST=ON \
    -DSDL_COCOA=OFF \
    -DSDL_METAL=OFF \
    -DSDL_RENDER_METAL=OFF \
    -DSDL_GPU=OFF \
    -DSDL_CAMERA=OFF \
    -DSDL_DIALOG=OFF \
    -DSDL_TRAY=OFF \
    -DSDL_JOYSTICK=OFF \
    -DSDL_HAPTIC=OFF \
    ${CCACHE_ARGS[@]+"${CCACHE_ARGS[@]}"}
fi

cmake --build "$OUT" --config Release --target vita3k_libretro ${BUILD_ARGS[@]+"${BUILD_ARGS[@]}"}

CORE="$OUT/lib/Release/vita3k_libretro.dylib"
MOLTENVK="$OUT/external/MoltenVK/dylib/macOS/libMoltenVK.dylib"

if [ ! -f "$CORE" ]; then
  echo "error: expected core not produced: $CORE" >&2
  exit 1
fi
if [ ! -f "$MOLTENVK" ]; then
  echo "error: expected MoltenVK dylib not produced: $MOLTENVK" >&2
  exit 1
fi

# Normalize install name and refresh ad-hoc arm64 signature for local dlopen and .app bundling.
install_name_tool -id "@rpath/vita3k_libretro.dylib" "$CORE"
codesign --force --sign - "$CORE"

# Verify arm64 architecture.
if ! file "$CORE" | grep -q "arm64"; then
  echo "error: $CORE is not arm64: $(file "$CORE")" >&2
  exit 1
fi

# Verify self-contained runtime linkage (only macOS system libraries/frameworks + own @rpath id).
BAD_DEPS="$(otool -L "$CORE" | tail -n +2 | awk '{print $1}' | grep -vE '^(@rpath/vita3k_libretro\.dylib|/usr/lib/|/System/Library/Frameworks/)' || true)"
if [ -n "$BAD_DEPS" ]; then
  echo "error: $CORE links non-system libraries:" >&2
  printf '%s\n' "$BAD_DEPS" >&2
  exit 1
fi

# Verify no duplicate Objective-C SDL3 classes were linked into the headless libretro core.
SDL_OBJC="$(nm -U "$CORE" | grep '_OBJC_CLASS_\$_SDL' || true)"
if [ -n "$SDL_OBJC" ]; then
  echo "error: $CORE contains Objective-C SDL3 classes that would collide with txk:" >&2
  printf '%s\n' "$SDL_OBJC" >&2
  exit 1
fi

# Verify required exported C symbols (retro_run + our 4 custom exports from patches 0003/0004/0006).
# Use herestrings instead of piped `grep -q` so early exit on large symbol tables doesn't trigger SIGPIPE under pipefail.
SYMS="$(nm -gU "$CORE")"
for sym in _retro_run _llama_vita_read _llama_vita_write _llama_vita_next_range _llama_vita_set_user_name; do
  if ! grep -qE "[[:space:]]${sym}\$" <<< "$SYMS"; then
    echo "error: $CORE is missing required exported symbol ${sym}" >&2
    exit 1
  fi
done

# Verify pinned libMoltenVK.dylib provides an arm64 slice and direct vkGetInstanceProcAddr export.
if ! file "$MOLTENVK" | grep -q "arm64"; then
  echo "error: $MOLTENVK does not contain an arm64 slice: $(file "$MOLTENVK")" >&2
  exit 1
fi
MVK_SYMS="$(nm -gU -arch arm64 "$MOLTENVK")"
if ! grep -qE '[[:space:]]_vkGetInstanceProcAddr$' <<< "$MVK_SYMS"; then
  echo "error: $MOLTENVK (arm64) is missing _vkGetInstanceProcAddr" >&2
  exit 1
fi

echo "OK: built and verified $CORE ($(file -b "$CORE"))"
echo "OK: verified MoltenVK $MOLTENVK ($(lipo -archs "$MOLTENVK"))"
