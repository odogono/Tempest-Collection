#!/usr/bin/env bash
# Builds the native macOS arm64 Tempest Collection executables (tempest, t2k, t3k, t81) and the MAME
# Tempest libretro core (tempest_libretro.dylib).
#
# Usage:
#   bash tools/build_macos.sh [--skip-cores] [--reconfigure] [--no-tests]
#
# Environment overrides:
#   BUILD_DIR                 CMake build directory (default: $ROOT/build)
#   MAME_SRC_DIR              Patched mame-libretro checkout (default: $ROOT/third_party/mame-libretro)
#   T81_CORE_PATH             Path to built tempest_libretro.dylib (default: $MAME_SRC_DIR/tempest_libretro.dylib)
#   MACOSX_DEPLOYMENT_TARGET  macOS minimum deployment target (default: 13.0)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
MAME_SRC_DIR="${MAME_SRC_DIR:-$ROOT/third_party/mame-libretro}"
CORE_PATH="${T81_CORE_PATH:-$MAME_SRC_DIR/tempest_libretro.dylib}"
DEPLOY_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.0}"

if [ "$(uname -s)" != "Darwin" ]; then
  echo "error: tools/build_macos.sh is for macOS (use build.bat on Windows)" >&2
  exit 1
fi

ARCH="${MACOS_ARCH:-$(uname -m)}"
if [ "$ARCH" != "arm64" ]; then
  echo "error: macOS build currently targets Apple Silicon (arm64), got: $ARCH" >&2
  exit 1
fi

SKIP_CORES=0
RECONFIGURE=0
BUILD_TESTING_FLAG="ON"
for arg in "$@"; do
  case "$arg" in
    --skip-cores) SKIP_CORES=1 ;;
    --reconfigure) RECONFIGURE=1 ;;
    --no-tests) BUILD_TESTING_FLAG="OFF" ;;
    *)
      echo "error: unknown option: $arg" >&2
      echo "Usage: bash tools/build_macos.sh [--skip-cores] [--reconfigure] [--no-tests]" >&2
      exit 1
      ;;
  esac
done

if [ ! -d "$ROOT/third_party/SDL" ]; then
  echo "error: $ROOT/third_party/SDL missing; run: bash tools/get_third_party.sh sdl" >&2
  exit 1
fi

if [ "$SKIP_CORES" = "0" ]; then
  if [ -d "$MAME_SRC_DIR" ]; then
    echo "== Building MAME Tempest core (tempest_libretro.dylib)"
    MAME_SRC_DIR="$MAME_SRC_DIR" MACOSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET" bash "$ROOT/tools/build_mame.sh"
  elif [ -f "$CORE_PATH" ]; then
    echo "== Using prebuilt MAME Tempest core: $CORE_PATH"
  else
    echo "error: MAME core not found at $CORE_PATH and source directory missing: $MAME_SRC_DIR" >&2
    echo "Run: bash tools/get_third_party.sh mame (or pass --skip-cores / set T81_CORE_PATH=...)" >&2
    exit 1
  fi
fi

export MACOSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET"
CC_BIN="${CC:-$(xcrun --find clang)}"
CXX_BIN="${CXX:-$(xcrun --find clang++)}"

CCACHE_ARGS=()
if command -v ccache >/dev/null 2>&1; then
  CCACHE_ARGS+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

if [ -f "$BUILD_DIR/CMakeCache.txt" ] && [ "$RECONFIGURE" = "0" ]; then
  CACHED_TARGET="$(grep '^CMAKE_OSX_DEPLOYMENT_TARGET:' "$BUILD_DIR/CMakeCache.txt" | head -n 1 | cut -d= -f2- || true)"
  if [ "$CACHED_TARGET" != "$DEPLOY_TARGET" ]; then
    echo "== Reconfiguring $BUILD_DIR (CMAKE_OSX_DEPLOYMENT_TARGET '${CACHED_TARGET:-<unset>}' -> '$DEPLOY_TARGET')"
    RECONFIGURE=1
  fi
fi

if [ ! -f "$BUILD_DIR/build.ninja" ] || [ "$RECONFIGURE" = "1" ]; then
  echo "== Configuring CMake in $BUILD_DIR (arm64, macOS >= $DEPLOY_TARGET)"
  cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$CC_BIN" \
    -DCMAKE_CXX_COMPILER="$CXX_BIN" \
    -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET" \
    -DBUILD_TESTING="$BUILD_TESTING_FLAG" \
    -DT81_CORE_PATH="$CORE_PATH" \
    ${CCACHE_ARGS[@]+"${CCACHE_ARGS[@]}"}
fi

echo "== Building tempest, t2k, t3k, t81, t81_runtime"
cmake --build "$BUILD_DIR" --target tempest t2k t3k t81 t81_runtime

for bin in tempest t2k t3k t81; do
  EXE="$BUILD_DIR/$bin"
  if [ ! -x "$EXE" ]; then
    echo "error: expected executable not built: $EXE" >&2
    exit 1
  fi
  if ! file "$EXE" | grep -q "arm64"; then
    echo "error: $EXE is not arm64: $(file "$EXE")" >&2
    exit 1
  fi
done

echo "OK: built macOS arm64 executables in $BUILD_DIR (tempest, t2k, t3k, t81)"
