#!/usr/bin/env bash
# Builds the native macOS arm64 Tempest Collection executables (tempest, t2k, t3k, t81, txk),
# the MAME Tempest libretro core (tempest_libretro.dylib), and the Vita3K libretro core
# (vita3k_libretro.dylib + pinned libMoltenVK.dylib).
#
# Usage:
#   bash tools/build_macos.sh [--skip-cores] [--allow-missing-vita3k] [--reconfigure] [--no-tests]
#
# Environment overrides:
#   BUILD_DIR                 CMake build directory (default: $ROOT/build)
#   MAME_SRC_DIR              Patched mame-libretro checkout (default: $ROOT/third_party/mame-libretro)
#   T81_CORE_PATH             Path to built tempest_libretro.dylib (default: $MAME_SRC_DIR/tempest_libretro.dylib)
#   VITA3K_SRC_DIR            Patched vita3k-libretro checkout (default: $ROOT/third_party/vita3k-libretro)
#   VITA3K_BUILD_DIR          Vita3K CMake build directory (default: $ROOT/build_vita3k)
#   TXK_CORE_PATH             Path to built vita3k_libretro.dylib (default: $VITA3K_BUILD_DIR/lib/Release/vita3k_libretro.dylib)
#   TXK_MOLTENVK_PATH         Path to pinned libMoltenVK.dylib (default: $VITA3K_BUILD_DIR/external/MoltenVK/dylib/macOS/libMoltenVK.dylib)
#   TEMPEST_MACOS_CACHE       Shared cache dir for prebuilt dylibs across worktrees (default: $HOME/.cache/tempest-collection/macos)
#   MACOSX_DEPLOYMENT_TARGET  macOS minimum deployment target (default: 13.3)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
MACOS_CACHE_DIR="${TEMPEST_MACOS_CACHE:-$HOME/.cache/tempest-collection/macos}"
MAME_SRC_DIR="${MAME_SRC_DIR:-$ROOT/third_party/mame-libretro}"
CORE_PATH="${T81_CORE_PATH:-$MAME_SRC_DIR/tempest_libretro.dylib}"
VITA3K_SRC_DIR="${VITA3K_SRC_DIR:-$ROOT/third_party/vita3k-libretro}"
VITA3K_BUILD_DIR="${VITA3K_BUILD_DIR:-$ROOT/build_vita3k}"
TXK_CORE="${TXK_CORE_PATH:-$VITA3K_BUILD_DIR/lib/Release/vita3k_libretro.dylib}"
TXK_MOLTENVK="${TXK_MOLTENVK_PATH:-$VITA3K_BUILD_DIR/external/MoltenVK/dylib/macOS/libMoltenVK.dylib}"
DEPLOY_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.3}"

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
ALLOW_MISSING_MAME=0
ALLOW_MISSING_VITA3K=0
RECONFIGURE=0
BUILD_TESTING_FLAG="ON"
for arg in "$@"; do
  case "$arg" in
    --skip-cores) SKIP_CORES=1 ;;
    --allow-missing-mame) ALLOW_MISSING_MAME=1 ;;
    --allow-missing-vita3k) ALLOW_MISSING_VITA3K=1 ;;
    --reconfigure) RECONFIGURE=1 ;;
    --no-tests) BUILD_TESTING_FLAG="OFF" ;;
    *)
      echo "error: unknown option: $arg" >&2
      echo "Usage: bash tools/build_macos.sh [--skip-cores] [--allow-missing-mame] [--allow-missing-vita3k] [--reconfigure] [--no-tests]" >&2
      exit 1
      ;;
  esac
done

if [ ! -d "$ROOT/third_party/SDL" ]; then
  echo "error: $ROOT/third_party/SDL missing; run: bash tools/get_third_party.sh sdl" >&2
  exit 1
fi

# Fall back to shared prebuilt core cache when explicit env overrides and local builds are absent.
# Resolve Vita3K + MoltenVK as a paired unit so a local core is never mixed with a cached MoltenVK.
if [ -z "${T81_CORE_PATH:-}" ] && [ ! -f "$CORE_PATH" ] && { [ "$SKIP_CORES" = "1" ] || [ ! -d "$MAME_SRC_DIR" ]; }; then
  if [ -f "$MACOS_CACHE_DIR/tempest_libretro.dylib" ]; then
    CORE_PATH="$MACOS_CACHE_DIR/tempest_libretro.dylib"
    echo "== Using cached MAME Tempest core: $CORE_PATH"
  fi
fi
if [ -z "${TXK_CORE_PATH:-}" ] && [ -z "${TXK_MOLTENVK_PATH:-}" ] && [ ! -f "$TXK_CORE" ] && [ ! -f "$TXK_MOLTENVK" ] && { [ "$SKIP_CORES" = "1" ] || [ ! -d "$VITA3K_SRC_DIR" ]; }; then
  if [ -f "$MACOS_CACHE_DIR/vita3k_libretro.dylib" ] && [ -f "$MACOS_CACHE_DIR/libMoltenVK.dylib" ]; then
    TXK_CORE="$MACOS_CACHE_DIR/vita3k_libretro.dylib"
    TXK_MOLTENVK="$MACOS_CACHE_DIR/libMoltenVK.dylib"
    echo "== Using cached Vita3K core: $TXK_CORE"
    echo "== Using cached MoltenVK: $TXK_MOLTENVK"
  fi
fi

if [ "$SKIP_CORES" = "0" ]; then
  if [ -d "$MAME_SRC_DIR" ]; then
    echo "== Building MAME Tempest core (tempest_libretro.dylib)"
    MAME_SRC_DIR="$MAME_SRC_DIR" MACOSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET" bash "$ROOT/tools/build_mame.sh"
  elif [ -f "$CORE_PATH" ]; then
    echo "== Using prebuilt MAME Tempest core: $CORE_PATH"
  elif [ "$ALLOW_MISSING_MAME" = "1" ]; then
    echo "warning: MAME core not found ($CORE_PATH); continuing (--allow-missing-mame)" >&2
  else
    echo "error: MAME core not found at $CORE_PATH and source directory missing: $MAME_SRC_DIR" >&2
    echo "Run: bash tools/get_third_party.sh mame (or pass --skip-cores / --allow-missing-mame / set T81_CORE_PATH=...)" >&2
    exit 1
  fi

  if [ -d "$VITA3K_SRC_DIR" ]; then
    echo "== Building Vita3K libretro core (vita3k_libretro.dylib + libMoltenVK.dylib)"
    VITA3K_SRC_DIR="$VITA3K_SRC_DIR" VITA3K_BUILD_DIR="$VITA3K_BUILD_DIR" MACOSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET" \
      bash "$ROOT/tools/build_vita3k.sh"
  elif [ -f "$TXK_CORE" ] && [ -f "$TXK_MOLTENVK" ]; then
    echo "== Using prebuilt Vita3K core: $TXK_CORE"
    echo "== Using prebuilt MoltenVK: $TXK_MOLTENVK"
  elif [ "$ALLOW_MISSING_VITA3K" = "1" ]; then
    echo "warning: Vita3K core/MoltenVK not found ($TXK_CORE, $TXK_MOLTENVK); continuing (--allow-missing-vita3k)" >&2
  else
    echo "error: Vita3K core/MoltenVK not found ($TXK_CORE, $TXK_MOLTENVK) and source directory missing: $VITA3K_SRC_DIR" >&2
    echo "Run: bash tools/get_third_party.sh vita3k (or pass --skip-cores / --allow-missing-vita3k / set TXK_CORE_PATH=... TXK_MOLTENVK_PATH=...)" >&2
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
  cache_val() {
    grep "^$1:" "$BUILD_DIR/CMakeCache.txt" | head -n 1 | cut -d= -f2- || true
  }
  for pair in \
    "CMAKE_OSX_DEPLOYMENT_TARGET:$DEPLOY_TARGET" \
    "BUILD_TESTING:$BUILD_TESTING_FLAG" \
    "T81_CORE_PATH:$CORE_PATH" \
    "TXK_CORE_PATH:$TXK_CORE" \
    "TXK_MOLTENVK_PATH:$TXK_MOLTENVK"; do
    KEY="${pair%%:*}"
    WANT="${pair#*:}"
    CUR="$(cache_val "$KEY")"
    if [ "$CUR" != "$WANT" ]; then
      echo "== Reconfiguring $BUILD_DIR ($KEY '${CUR:-<unset>}' -> '$WANT')"
      RECONFIGURE=1
      break
    fi
  done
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
    -DTXK_CORE_PATH="$TXK_CORE" \
    -DTXK_MOLTENVK_PATH="$TXK_MOLTENVK" \
    ${CCACHE_ARGS[@]+"${CCACHE_ARGS[@]}"}
fi

if [ "$BUILD_TESTING_FLAG" = "ON" ]; then
  echo "== Building macOS arm64 executables and CTest targets"
  cmake --build "$BUILD_DIR"
else
  echo "== Building tempest, t2k, t3k, t81, t81_runtime, txk, txk_runtime (--no-tests)"
  cmake --build "$BUILD_DIR" --target tempest t2k t3k t81 t81_runtime txk txk_runtime
fi

for bin in tempest t2k t3k t81 txk; do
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

echo "OK: built macOS arm64 executables in $BUILD_DIR (tempest, t2k, t3k, t81, txk)"
