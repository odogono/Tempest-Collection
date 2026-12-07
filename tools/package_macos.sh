#!/usr/bin/env bash
# Builds (unless --skip-build) and packages a self-contained, signed macOS arm64
# dist/TempestCollection.app bundle (never including copyrighted game ROMs, disc images,
# firmware, or user saves).
#
# Usage:
#   bash tools/package_macos.sh [--skip-build] [--zip|--release] [--dmg] [--no-libsndfile] \
#     [--allow-missing-mame] [--allow-missing-vita3k] [--strict-minos] [--hardened-runtime] \
#     [--notarize] [--out=PATH]
#
# Environment overrides:
#   BUILD_DIR                 CMake build directory (default: $ROOT/build)
#   MAME_SRC_DIR              Patched mame-libretro checkout (default: $ROOT/third_party/mame-libretro)
#   T81_CORE_PATH             Path to tempest_libretro.dylib (default: $MAME_SRC_DIR or $BUILD_DIR)
#   VITA3K_SRC_DIR            Patched vita3k-libretro checkout (default: $ROOT/third_party/vita3k-libretro)
#   VITA3K_BUILD_DIR          Vita3K CMake build directory (default: $ROOT/build_vita3k)
#   TXK_CORE_PATH             Path to vita3k_libretro.dylib (default: $VITA3K_BUILD_DIR/lib/Release or $BUILD_DIR)
#   TXK_MOLTENVK_PATH         Path to pinned libMoltenVK.dylib (default: $VITA3K_BUILD_DIR/external/MoltenVK/dylib/macOS or $BUILD_DIR)
#   LIBSNDFILE_BUILD_DIR      Self-contained libsndfile build directory (default: $ROOT/build_libsndfile)
#   LIBSNDFILE_PATH           Explicit path to libsndfile dylib (default: $LIBSNDFILE_BUILD_DIR/libsndfile.1.dylib, $TEMPEST_MACOS_CACHE, else Homebrew)
#   TEMPEST_MACOS_CACHE       Shared cache dir for prebuilt dylibs across worktrees (default: $HOME/.cache/tempest-collection/macos)
#   CODESIGN_IDENTITY         codesign signing identity (default: "-" for ad-hoc signing; non-"-" enables Hardened Runtime + --timestamp and signs .dmg)
#   NOTARY_KEYCHAIN_PROFILE   notarytool keychain profile name for --notarize (takes precedence over ASC API key vars)
#   NOTARY_KEYCHAIN           Optional keychain path passed via --keychain alongside NOTARY_KEYCHAIN_PROFILE
#   NOTARY_KEY_PATH           Path to App Store Connect API .p8 key file for --notarize (requires NOTARY_KEY_ID and NOTARY_ISSUER_ID)
#   NOTARY_KEY_ID             App Store Connect API Key ID for --notarize
#   NOTARY_ISSUER_ID          App Store Connect API Issuer UUID for --notarize
#   MACOSX_DEPLOYMENT_TARGET  Target minimum macOS version for built binaries (default: 13.3)
#   APP_VERSION               CFBundleShortVersionString / CFBundleVersion (default: root VERSION file, else latest v* git tag)
#   APP_BUNDLE_ID             CFBundleIdentifier (default: io.github.odogono.TempestCollection)
#   DMG_NO_FINDER             Set to 1 to skip Finder AppleScript window layout when building --dmg
#   DMG_REQUIRE_FINDER        Set to 1 to fail --dmg if Finder window layout cannot be applied (default: 0, warn and continue)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
MACOS_CACHE_DIR="${TEMPEST_MACOS_CACHE:-$HOME/.cache/tempest-collection/macos}"
MAME_SRC_DIR="${MAME_SRC_DIR:-$ROOT/third_party/mame-libretro}"
VITA3K_SRC_DIR="${VITA3K_SRC_DIR:-$ROOT/third_party/vita3k-libretro}"
VITA3K_BUILD_DIR="${VITA3K_BUILD_DIR:-$ROOT/build_vita3k}"
LIBSNDFILE_BUILD_DIR="${LIBSNDFILE_BUILD_DIR:-$ROOT/build_libsndfile}"
CODESIGN_IDENTITY="${CODESIGN_IDENTITY:--}"
DEPLOY_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.3}"
APP_BUNDLE_ID="${APP_BUNDLE_ID:-io.github.odogono.TempestCollection}"
if [ -z "${APP_VERSION:-}" ]; then
  if [ -f "$ROOT/VERSION" ]; then
    APP_VERSION="$(python3 -c 'import pathlib, sys; print(pathlib.Path(sys.argv[1]).read_text(encoding="utf-8").strip())' "$ROOT/VERSION")"
  else
    APP_VERSION="$(git -C "$ROOT" describe --tags --abbrev=0 --match 'v*' 2>/dev/null | sed 's/^v//' || true)"
  fi
fi
if [ -z "${APP_VERSION:-}" ]; then
  echo "error: unable to determine APP_VERSION (set APP_VERSION, commit a root VERSION file, or tag a v* release)" >&2
  exit 1
fi
if ! [[ "$APP_VERSION" =~ ^[0-9]+(\.[0-9]+){1,2}$ ]]; then
  echo "error: invalid APP_VERSION '$APP_VERSION' (expected numeric X.Y or X.Y.Z)" >&2
  exit 1
fi
if [[ "$APP_VERSION" =~ ^[0-9]+\.[0-9]+$ ]]; then
  APP_VERSION="${APP_VERSION}.0"
fi
if ! [[ "$APP_BUNDLE_ID" =~ ^[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)+$ ]]; then
  echo "error: invalid APP_BUNDLE_ID '$APP_BUNDLE_ID' (expected reverse-DNS identifier, e.g. io.github.odogono.TempestCollection)" >&2
  exit 1
fi
APP_OUT="$ROOT/dist/TempestCollection.app"

if [ "$(uname -s)" != "Darwin" ]; then
  echo "error: tools/package_macos.sh is for macOS (use tools/package_collection.ps1 on Windows)" >&2
  exit 1
fi

ARCH="${MACOS_ARCH:-$(uname -m)}"
if [ "$ARCH" != "arm64" ]; then
  echo "error: macOS packaging currently targets Apple Silicon (arm64), got: $ARCH" >&2
  exit 1
fi

SKIP_BUILD=0
MAKE_ZIP=0
MAKE_DMG=0
NO_LIBSNDFILE=0
ALLOW_MISSING_MAME=0
ALLOW_MISSING_VITA3K=0
STRICT_MINOS=0
HARDENED_RUNTIME=0
NOTARIZE=0
while [ "$#" -gt 0 ]; do
  arg="$1"
  shift
  case "$arg" in
    --skip-build) SKIP_BUILD=1 ;;
    --zip|--release) MAKE_ZIP=1; STRICT_MINOS=1 ;;
    --dmg) MAKE_DMG=1; STRICT_MINOS=1 ;;
    --no-libsndfile) NO_LIBSNDFILE=1 ;;
    --allow-missing-mame) ALLOW_MISSING_MAME=1 ;;
    --allow-missing-vita3k) ALLOW_MISSING_VITA3K=1 ;;
    --strict-minos) STRICT_MINOS=1 ;;
    --hardened-runtime) HARDENED_RUNTIME=1 ;;
    --notarize) NOTARIZE=1; STRICT_MINOS=1 ;;
    --out=*) APP_OUT="${arg#--out=}" ;;
    --out)
      if [ "$#" -eq 0 ]; then
        echo "error: --out requires a destination path" >&2
        exit 1
      fi
      APP_OUT="$1"
      shift
      ;;
    *)
      echo "error: unknown option: $arg" >&2
      echo "Usage: bash tools/package_macos.sh [--skip-build] [--zip|--release] [--dmg] [--no-libsndfile] [--allow-missing-mame] [--allow-missing-vita3k] [--strict-minos] [--hardened-runtime] [--notarize] [--out PATH|--out=PATH]" >&2
      exit 1
      ;;
  esac
done

NOTARY_AUTH_ARGS=()
if [ "$NOTARIZE" = "1" ]; then
  if [ -z "$CODESIGN_IDENTITY" ] || [ "$CODESIGN_IDENTITY" = "-" ]; then
    echo "error: --notarize requires a Developer ID CODESIGN_IDENTITY (cannot use ad-hoc '-')" >&2
    exit 1
  fi
  if [ -n "${NOTARY_KEYCHAIN_PROFILE:-}" ]; then
    NOTARY_AUTH_ARGS=(--keychain-profile "$NOTARY_KEYCHAIN_PROFILE")
    if [ -n "${NOTARY_KEYCHAIN:-}" ]; then
      if [ ! -f "$NOTARY_KEYCHAIN" ]; then
        echo "error: NOTARY_KEYCHAIN file does not exist: $NOTARY_KEYCHAIN" >&2
        exit 1
      fi
      NOTARY_AUTH_ARGS+=(--keychain "$NOTARY_KEYCHAIN")
    fi
    if ! xcrun notarytool history "${NOTARY_AUTH_ARGS[@]}" >/dev/null; then
      echo "error: --notarize keychain profile '$NOTARY_KEYCHAIN_PROFILE' is missing or unavailable" >&2
      exit 1
    fi
  elif [ -n "${NOTARY_KEY_PATH:-}" ] || [ -n "${NOTARY_KEY_ID:-}" ] || [ -n "${NOTARY_ISSUER_ID:-}" ]; then
    MISSING_ASC=()
    [ -z "${NOTARY_KEY_PATH:-}" ] && MISSING_ASC+=(NOTARY_KEY_PATH)
    [ -z "${NOTARY_KEY_ID:-}" ] && MISSING_ASC+=(NOTARY_KEY_ID)
    [ -z "${NOTARY_ISSUER_ID:-}" ] && MISSING_ASC+=(NOTARY_ISSUER_ID)
    if [ "${#MISSING_ASC[@]}" -gt 0 ]; then
      echo "error: --notarize App Store Connect API key auth is missing: ${MISSING_ASC[*]}" >&2
      exit 1
    fi
    if [ ! -f "$NOTARY_KEY_PATH" ]; then
      echo "error: NOTARY_KEY_PATH file does not exist: $NOTARY_KEY_PATH" >&2
      exit 1
    fi
    NOTARY_AUTH_ARGS=(--key "$NOTARY_KEY_PATH" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER_ID")
  else
    echo "error: --notarize requires NOTARY_KEYCHAIN_PROFILE or App Store Connect API key env vars (NOTARY_KEY_PATH, NOTARY_KEY_ID, NOTARY_ISSUER_ID)" >&2
    exit 1
  fi
fi

# Validate and normalize --out before touching anything on disk.
APP_OUT="${APP_OUT%/}"
if [ -z "$APP_OUT" ] || [ "$APP_OUT" = "/" ] || [ "$APP_OUT" = "." ] || [ "$APP_OUT" = ".." ]; then
  echo "error: invalid --out destination: '$APP_OUT'" >&2
  exit 1
fi
case "$APP_OUT" in
  /*) ;;
  *) APP_OUT="$PWD/$APP_OUT" ;;
esac
case "$APP_OUT" in
  *.app) ;;
  *)
    echo "error: --out destination must end in .app (got: '$APP_OUT')" >&2
    exit 1
    ;;
esac
if [ -e "$APP_OUT" ]; then
  if [ ! -d "$APP_OUT" ] || [ ! -f "$APP_OUT/Contents/Info.plist" ]; then
    echo "error: refusing to overwrite '$APP_OUT' (exists and is not an .app bundle with Contents/Info.plist)" >&2
    exit 1
  fi
fi

TXK_ENTITLEMENTS_SRC="$ROOT/tools/macos/txk.entitlements"
if [ ! -f "$TXK_ENTITLEMENTS_SRC" ]; then
  echo "error: missing entitlements plist: $TXK_ENTITLEMENTS_SRC" >&2
  exit 1
fi
plutil -lint "$TXK_ENTITLEMENTS_SRC" >/dev/null

if [ "$SKIP_BUILD" = "0" ]; then
  BUILD_FLAGS=()
  if [ "$ALLOW_MISSING_MAME" = "1" ]; then
    BUILD_FLAGS+=(--allow-missing-mame)
  fi
  if [ "$ALLOW_MISSING_VITA3K" = "1" ]; then
    BUILD_FLAGS+=(--allow-missing-vita3k)
  fi
  BUILD_DIR="$BUILD_DIR" \
    TEMPEST_MACOS_CACHE="$MACOS_CACHE_DIR" \
    MAME_SRC_DIR="$MAME_SRC_DIR" \
    VITA3K_SRC_DIR="$VITA3K_SRC_DIR" \
    VITA3K_BUILD_DIR="$VITA3K_BUILD_DIR" \
    MACOSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET" \
    bash "$ROOT/tools/build_macos.sh" ${BUILD_FLAGS[@]+"${BUILD_FLAGS[@]}"}
fi

# Locate tempest_libretro.dylib (honoring T81_CORE_PATH and MAME_SRC_DIR before BUILD_DIR and cache fallback).
MAME_CORE="${T81_CORE_PATH:-}"
if [ -z "$MAME_CORE" ]; then
  if [ -f "$MAME_SRC_DIR/tempest_libretro.dylib" ]; then
    MAME_CORE="$MAME_SRC_DIR/tempest_libretro.dylib"
  elif [ -f "$BUILD_DIR/tempest_libretro.dylib" ]; then
    MAME_CORE="$BUILD_DIR/tempest_libretro.dylib"
  elif [ -f "$MACOS_CACHE_DIR/tempest_libretro.dylib" ]; then
    MAME_CORE="$MACOS_CACHE_DIR/tempest_libretro.dylib"
    echo "== Using cached MAME Tempest core: $MAME_CORE"
  fi
fi
if [ -z "$MAME_CORE" ] || [ ! -f "$MAME_CORE" ]; then
  if [ "$ALLOW_MISSING_MAME" = "1" ]; then
    echo "warning: packaging without tempest_libretro.dylib (--allow-missing-mame)" >&2
    MAME_CORE=""
  else
    echo "error: tempest_libretro.dylib not found (build with 'bash tools/build_mame.sh', set T81_CORE_PATH=... / MAME_SRC_DIR=..., or pass --allow-missing-mame)" >&2
    exit 1
  fi
fi

# Locate vita3k_libretro.dylib and pinned libMoltenVK.dylib as a paired unit from the same source
# (unless explicit TXK_CORE_PATH / TXK_MOLTENVK_PATH overrides are provided).
VITA3K_CORE="${TXK_CORE_PATH:-}"
MOLTENVK_LIB="${TXK_MOLTENVK_PATH:-}"
if [ -z "$VITA3K_CORE" ] && [ -z "$MOLTENVK_LIB" ]; then
  if [ -f "$VITA3K_BUILD_DIR/lib/Release/vita3k_libretro.dylib" ] && [ -f "$VITA3K_BUILD_DIR/external/MoltenVK/dylib/macOS/libMoltenVK.dylib" ]; then
    VITA3K_CORE="$VITA3K_BUILD_DIR/lib/Release/vita3k_libretro.dylib"
    MOLTENVK_LIB="$VITA3K_BUILD_DIR/external/MoltenVK/dylib/macOS/libMoltenVK.dylib"
  elif [ -f "$BUILD_DIR/vita3k_libretro.dylib" ] && [ -f "$BUILD_DIR/libMoltenVK.dylib" ]; then
    VITA3K_CORE="$BUILD_DIR/vita3k_libretro.dylib"
    MOLTENVK_LIB="$BUILD_DIR/libMoltenVK.dylib"
  elif [ -f "$MACOS_CACHE_DIR/vita3k_libretro.dylib" ] && [ -f "$MACOS_CACHE_DIR/libMoltenVK.dylib" ]; then
    VITA3K_CORE="$MACOS_CACHE_DIR/vita3k_libretro.dylib"
    MOLTENVK_LIB="$MACOS_CACHE_DIR/libMoltenVK.dylib"
    echo "== Using cached Vita3K core: $VITA3K_CORE"
    echo "== Using cached MoltenVK: $MOLTENVK_LIB"
  fi
else
  if [ -z "$VITA3K_CORE" ]; then
    if [ -f "$VITA3K_BUILD_DIR/lib/Release/vita3k_libretro.dylib" ]; then
      VITA3K_CORE="$VITA3K_BUILD_DIR/lib/Release/vita3k_libretro.dylib"
    elif [ -f "$BUILD_DIR/vita3k_libretro.dylib" ]; then
      VITA3K_CORE="$BUILD_DIR/vita3k_libretro.dylib"
    fi
  fi
  if [ -z "$MOLTENVK_LIB" ]; then
    if [ -f "$VITA3K_BUILD_DIR/external/MoltenVK/dylib/macOS/libMoltenVK.dylib" ]; then
      MOLTENVK_LIB="$VITA3K_BUILD_DIR/external/MoltenVK/dylib/macOS/libMoltenVK.dylib"
    elif [ -f "$BUILD_DIR/libMoltenVK.dylib" ]; then
      MOLTENVK_LIB="$BUILD_DIR/libMoltenVK.dylib"
    fi
  fi
fi
BUNDLE_TXK=1
if [ -z "$VITA3K_CORE" ] || [ ! -f "$VITA3K_CORE" ] || [ -z "$MOLTENVK_LIB" ] || [ ! -f "$MOLTENVK_LIB" ]; then
  if [ "$ALLOW_MISSING_VITA3K" = "1" ]; then
    echo "warning: packaging without txk / vita3k_libretro.dylib / libMoltenVK.dylib (--allow-missing-vita3k)" >&2
    VITA3K_CORE=""
    MOLTENVK_LIB=""
    BUNDLE_TXK=0
  else
    echo "error: vita3k_libretro.dylib or libMoltenVK.dylib not found (build with 'bash tools/build_vita3k.sh', set TXK_CORE_PATH=... TXK_MOLTENVK_PATH=..., or pass --allow-missing-vita3k)" >&2
    exit 1
  fi
fi

REQUIRED_BINS=(tempest t2k t3k t81)
if [ "$BUNDLE_TXK" = "1" ]; then
  REQUIRED_BINS+=(txk)
fi
for bin in "${REQUIRED_BINS[@]}"; do
  if [ ! -x "$BUILD_DIR/$bin" ]; then
    echo "error: missing built executable: $BUILD_DIR/$bin (run without --skip-build)" >&2
    exit 1
  fi
done

# Locate libsndfile dylib (unless --no-libsndfile): prefer self-contained LIBSNDFILE_BUILD_DIR or shared cache over Homebrew.
SNDFILE_SRC="${LIBSNDFILE_PATH:-}"
SNDFILE_FROM_HOMEBREW=0
if [ "$NO_LIBSNDFILE" = "0" ] && [ -z "$SNDFILE_SRC" ]; then
  if [ -f "$LIBSNDFILE_BUILD_DIR/libsndfile.1.dylib" ]; then
    SNDFILE_SRC="$LIBSNDFILE_BUILD_DIR/libsndfile.1.dylib"
  elif [ -f "$MACOS_CACHE_DIR/libsndfile.1.dylib" ]; then
    SNDFILE_SRC="$MACOS_CACHE_DIR/libsndfile.1.dylib"
    echo "== Using cached libsndfile: $SNDFILE_SRC"
  else
    for cand in \
      /opt/homebrew/opt/libsndfile/lib/libsndfile.1.dylib \
      /usr/local/opt/libsndfile/lib/libsndfile.1.dylib; do
      if [ -f "$cand" ]; then
        SNDFILE_SRC="$cand"
        SNDFILE_FROM_HOMEBREW=1
        break
      fi
    done
    if [ -z "$SNDFILE_SRC" ] && command -v brew >/dev/null 2>&1; then
      BREW_PREFIX="$(brew --prefix libsndfile 2>/dev/null || true)"
      if [ -n "$BREW_PREFIX" ] && [ -f "$BREW_PREFIX/lib/libsndfile.1.dylib" ]; then
        SNDFILE_SRC="$BREW_PREFIX/lib/libsndfile.1.dylib"
        SNDFILE_FROM_HOMEBREW=1
      fi
    fi
  fi
fi
if [ "$SNDFILE_FROM_HOMEBREW" = "1" ]; then
  echo "warning: build_libsndfile/libsndfile.1.dylib not found; falling back to host Homebrew $SNDFILE_SRC (run 'bash tools/build_libsndfile_macos.sh' for a self-contained macOS ${DEPLOY_TARGET} dylib)" >&2
fi
if [ "$NO_LIBSNDFILE" = "0" ] && { [ -z "$SNDFILE_SRC" ] || [ ! -f "$SNDFILE_SRC" ]; }; then
  echo "error: libsndfile.1.dylib not found (build with 'bash tools/build_libsndfile_macos.sh', install via 'brew install libsndfile', set LIBSNDFILE_PATH=..., or pass --no-libsndfile)" >&2
  exit 1
fi

# Assemble and verify in a same-filesystem staging directory so an existing --out bundle is replaced atomically on full success.
OUT_PARENT="$(dirname "$APP_OUT")"
mkdir -p "$OUT_PARENT"
STAGE_TMP="$(mktemp -d "$OUT_PARENT/.tempest_stage.XXXXXX")"
DMG_ATTACH_DEV=""
DMG_ATTACH_PLIST=""
cleanup_stage() {
  if [ -z "${DMG_ATTACH_DEV:-}" ] && [ -n "${DMG_ATTACH_PLIST:-}" ] && [ -s "$DMG_ATTACH_PLIST" ]; then
    DMG_ATTACH_DEV="$(python3 - "$DMG_ATTACH_PLIST" <<'PY' 2>/dev/null || true
import plistlib, sys
with open(sys.argv[1], "rb") as f:
    data = plistlib.load(f)
for ent in data.get("system-entities", []):
    if ent.get("dev-entry"):
        print(ent["dev-entry"])
        break
PY
)"
  fi
  if [ -n "${DMG_ATTACH_DEV:-}" ]; then
    hdiutil detach "$DMG_ATTACH_DEV" -quiet >/dev/null 2>&1 || hdiutil detach "$DMG_ATTACH_DEV" -force -quiet >/dev/null 2>&1 || true
    DMG_ATTACH_DEV=""
  fi
  rm -rf "$STAGE_TMP"
}
trap cleanup_stage EXIT
STAGE_APP="$STAGE_TMP/$(basename "$APP_OUT")"
CONTENTS="$STAGE_APP/Contents"
MACOS_DIR="$CONTENTS/MacOS"
FW_DIR="$CONTENTS/Frameworks"
RES_DIR="$CONTENTS/Resources"

echo "== Assembling $APP_OUT (staged in $STAGE_APP)"
mkdir -p "$MACOS_DIR" "$FW_DIR" "$RES_DIR"

# 1. Executables in Contents/MacOS/.
cp "$BUILD_DIR/tempest" "$MACOS_DIR/TempestCollection"
cp "$BUILD_DIR/t2k" "$MACOS_DIR/t2k"
cp "$BUILD_DIR/t3k" "$MACOS_DIR/t3k"
cp "$BUILD_DIR/t81" "$MACOS_DIR/t81"
chmod +x "$MACOS_DIR/TempestCollection" "$MACOS_DIR/t2k" "$MACOS_DIR/t3k" "$MACOS_DIR/t81"
if [ "$BUNDLE_TXK" = "1" ]; then
  cp "$BUILD_DIR/txk" "$MACOS_DIR/txk"
  chmod +x "$MACOS_DIR/txk"
fi

# 2. Generate AppIcon.icns (and 512x512 runtime AppIcon.png) from native 1024x1024 res/icon_macos_1024.png via sips + iconutil.
ICON_SRC="$ROOT/res/icon_macos_1024.png"
if [ ! -f "$ICON_SRC" ]; then
  echo "error: missing native macOS icon source $ICON_SRC (run 'python3 -I tools/make_icon.py')" >&2
  exit 1
fi
ICON_W="$(sips -g pixelWidth "$ICON_SRC" 2>/dev/null | awk '/pixelWidth:/{print $2}')"
ICON_H="$(sips -g pixelHeight "$ICON_SRC" 2>/dev/null | awk '/pixelHeight:/{print $2}')"
if [ -z "$ICON_W" ] || [ -z "$ICON_H" ] || [ "$ICON_W" -lt 1024 ] || [ "$ICON_H" -lt 1024 ]; then
  echo "error: macOS icon source $ICON_SRC must be at least 1024x1024 to avoid upscaling (got ${ICON_W:-?}x${ICON_H:-?})" >&2
  exit 1
fi
ICONSET="$STAGE_TMP/AppIcon.iconset"
mkdir -p "$ICONSET"
for spec in \
  "16:icon_16x16.png" \
  "32:icon_16x16@2x.png" \
  "32:icon_32x32.png" \
  "64:icon_32x32@2x.png" \
  "128:icon_128x128.png" \
  "256:icon_128x128@2x.png" \
  "256:icon_256x256.png" \
  "512:icon_256x256@2x.png" \
  "512:icon_512x512.png" \
  "1024:icon_512x512@2x.png"; do
  sz="${spec%%:*}"
  fname="${spec#*:}"
  if [ "$sz" = "1024" ] && [ "$ICON_W" = "1024" ] && [ "$ICON_H" = "1024" ]; then
    cp "$ICON_SRC" "$ICONSET/$fname"
  else
    sips -z "$sz" "$sz" "$ICON_SRC" --out "$ICONSET/$fname" >/dev/null
  fi
done
iconutil -c icns "$ICONSET" -o "$RES_DIR/AppIcon.icns"
cp "$ICONSET/icon_512x512.png" "$RES_DIR/AppIcon.png"
if [ ! -s "$RES_DIR/AppIcon.icns" ] || [ ! -s "$RES_DIR/AppIcon.png" ]; then
  echo "error: failed to bundle AppIcon.icns and AppIcon.png into $RES_DIR" >&2
  exit 1
fi

# 3. Copy MAME core, Vita3K core + arm64 MoltenVK, and recursively bundle + relocate libsndfile + transitive codec dylibs into Contents/Frameworks/.
if [ -n "$MAME_CORE" ]; then
  cp -L "$MAME_CORE" "$FW_DIR/tempest_libretro.dylib"
  chmod u+w "$FW_DIR/tempest_libretro.dylib"
  install_name_tool -id "@rpath/tempest_libretro.dylib" "$FW_DIR/tempest_libretro.dylib"
fi

if [ -n "$VITA3K_CORE" ] && [ -n "$MOLTENVK_LIB" ]; then
  cp -L "$VITA3K_CORE" "$FW_DIR/vita3k_libretro.dylib"
  chmod u+w "$FW_DIR/vita3k_libretro.dylib"
  install_name_tool -id "@rpath/vita3k_libretro.dylib" "$FW_DIR/vita3k_libretro.dylib"

  MVK_ARCHS="$(lipo -archs "$MOLTENVK_LIB" 2>/dev/null || true)"
  if [[ "$MVK_ARCHS" == *"arm64"* ]] && [[ "$MVK_ARCHS" != "arm64" ]]; then
    lipo -thin arm64 "$MOLTENVK_LIB" -output "$FW_DIR/libMoltenVK.dylib"
  else
    cp -L "$MOLTENVK_LIB" "$FW_DIR/libMoltenVK.dylib"
  fi
  chmod u+w "$FW_DIR/libMoltenVK.dylib"
  install_name_tool -id "@rpath/libMoltenVK.dylib" "$FW_DIR/libMoltenVK.dylib"
fi

if [ "$NO_LIBSNDFILE" = "0" ]; then
  python3 - "$SNDFILE_SRC" "$FW_DIR" <<'PY'
import os, shutil, subprocess, sys
from collections import deque

src_root = sys.argv[1]
fw_dir = sys.argv[2]

def is_macos_system(dep: str) -> bool:
    return dep.startswith("/usr/lib/") or dep.startswith("/System/Library/")

def list_deps(path: str):
    out = subprocess.check_output(["otool", "-L", path], text=True)
    deps = []
    for line in out.splitlines()[1:]:
        dep = line.strip().split(" ", 1)[0]
        if dep:
            deps.append(dep)
    return deps

def resolve_dep(dep: str, parent_src: str) -> str:
    if os.path.exists(dep):
        return dep
    base = os.path.basename(dep)
    cand = os.path.join(os.path.dirname(os.path.realpath(parent_src)), base)
    if os.path.exists(cand):
        return cand
    raise SystemExit(f"error: unable to resolve dylib dependency '{dep}' referenced by '{parent_src}'")

# Always store the root libsndfile dylib under the canonical filename probed by t3k_compress.cpp.
canonical_root = "libsndfile.1.dylib"
orig_root_names = {os.path.basename(src_root), os.path.basename(os.path.realpath(src_root))}
bundled = {canonical_root: src_root}
queue = deque([(canonical_root, src_root)])

while queue:
    name, src_path = queue.popleft()
    dst_path = os.path.join(fw_dir, name)
    if not os.path.exists(dst_path):
        shutil.copyfile(os.path.realpath(src_path), dst_path)
        os.chmod(dst_path, 0o755)
    for dep in list_deps(dst_path):
        if is_macos_system(dep):
            continue
        dep_base = os.path.basename(dep)
        if dep_base == name or (name == canonical_root and dep_base in orig_root_names):
            continue
        if dep_base not in bundled:
            resolved = resolve_dep(dep, src_path)
            bundled[dep_base] = resolved
            queue.append((dep_base, resolved))

# Rewrite install IDs and inter-dylib load commands.
for name in sorted(bundled):
    dst_path = os.path.join(fw_dir, name)
    subprocess.check_call(["install_name_tool", "-id", f"@rpath/{name}", dst_path])
    for dep in list_deps(dst_path):
        if is_macos_system(dep):
            continue
        dep_base = os.path.basename(dep)
        if dep_base == name or (name == canonical_root and dep_base in orig_root_names):
            continue
        target_name = canonical_root if dep_base in orig_root_names else dep_base
        target = f"@loader_path/{target_name}"
        if dep != target:
            subprocess.check_call(["install_name_tool", "-change", dep, target, dst_path])

print(f"OK: bundled and relocated {len(bundled)} dylib(s) for libsndfile: {', '.join(sorted(bundled))}")
PY
fi

# 4. Verify Mach-O deployment targets (minos) and compute truthful LSMinimumSystemVersion for Info.plist.
EFFECTIVE_MINOS="$(python3 - "$STAGE_APP" "$DEPLOY_TARGET" "$STRICT_MINOS" <<'PY'
import glob, os, re, subprocess, sys

app_root, target_str, strict_flag = sys.argv[1], sys.argv[2], sys.argv[3] == "1"

def parse_ver(s: str):
    parts = [int(x) for x in s.split(".") if x.isdigit()]
    while len(parts) < 2:
        parts.append(0)
    return tuple(parts[:3])

def get_minos(path: str):
    out = subprocess.check_output(["otool", "-l", path], text=True)
    m = re.search(r"cmd LC_BUILD_VERSION.*?minos\s+([0-9]+(?:\.[0-9]+)*)", out, re.S)
    if m:
        return m.group(1)
    m = re.search(r"cmd LC_VERSION_MIN_MACOSX.*?version\s+([0-9]+(?:\.[0-9]+)*)", out, re.S)
    return m.group(1) if m else None

target_ver = parse_ver(target_str)
max_ver = target_ver
max_str = target_str
max_who = None

macos_bins = sorted(glob.glob(os.path.join(app_root, "Contents", "MacOS", "*")))
fw_dylibs = sorted(glob.glob(os.path.join(app_root, "Contents", "Frameworks", "*.dylib")))

for path in macos_bins:
    if not os.path.isfile(path):
        continue
    minos = get_minos(path)
    if minos and parse_ver(minos) > target_ver:
        print(
            f"error: bundled executable {os.path.basename(path)} has minos {minos} > MACOSX_DEPLOYMENT_TARGET {target_str} "
            f"(rebuild with 'bash tools/build_macos.sh --reconfigure')",
            file=sys.stderr,
        )
        sys.exit(1)

for path in fw_dylibs:
    if not os.path.isfile(path):
        continue
    minos = get_minos(path)
    if minos and parse_ver(minos) > max_ver:
        max_ver = parse_ver(minos)
        max_str = minos
        max_who = os.path.basename(path)

if max_who is not None:
    msg = (
        f"bundled {max_who} requires macOS {max_str} (exceeds MACOSX_DEPLOYMENT_TARGET={target_str}); "
        f"supply a macOS {target_str}-built dylib or adjust MACOSX_DEPLOYMENT_TARGET / pass --no-libsndfile"
    )
    if strict_flag:
        print(f"error: {msg}", file=sys.stderr)
        sys.exit(1)
    print(f"warning: raising Info.plist LSMinimumSystemVersion from {target_str} to {max_str}: {msg}", file=sys.stderr)

print(max_str)
PY
)"

# 5. Write and lint Info.plist with truthful LSMinimumSystemVersion and Game Mode metadata.
python3 - "$CONTENTS/Info.plist" "$APP_BUNDLE_ID" "$APP_VERSION" "$EFFECTIVE_MINOS" <<'PY'
import plistlib, sys

out_path, bundle_id, app_version, effective_minos = sys.argv[1:5]
info = {
    "CFBundleDevelopmentRegion": "en",
    "CFBundleDisplayName": "Tempest Collection",
    "CFBundleExecutable": "TempestCollection",
    "CFBundleIconFile": "AppIcon",
    "CFBundleIdentifier": bundle_id,
    "CFBundleInfoDictionaryVersion": "6.0",
    "CFBundleName": "Tempest Collection",
    "CFBundlePackageType": "APPL",
    "CFBundleShortVersionString": app_version,
    "CFBundleVersion": app_version,
    "GCSupportsGameMode": True,
    "LSApplicationCategoryType": "public.app-category.arcade-games",
    "LSMinimumSystemVersion": effective_minos,
    "LSSupportsGameMode": True,
    "NSHighResolutionCapable": True,
    "NSHumanReadableCopyright": (
        "Includes GPL-licensed components; see Contents/Resources/licences/ "
        "for component licences and attribution. "
        "Original games © Atari / Llamasoft — not included."
    ),
}
with open(out_path, "wb") as f:
    plistlib.dump(info, f, fmt=plistlib.FMT_XML, sort_keys=True)
PY
plutil -lint "$CONTENTS/Info.plist" >/dev/null

# 6. Art, sound stings, Steam art, licences, and macOS README in Contents/Resources/.
if [ -d "$ROOT/art/panels" ]; then
  mkdir -p "$RES_DIR/art"
  for id in t81 t2k t3k sg txk t4k more; do
    for f in "${id}.png" "${id}_logo.png"; do
      [ -f "$ROOT/art/panels/$f" ] && cp "$ROOT/art/panels/$f" "$RES_DIR/art/"
    done
  done
  for f in "$ROOT/art/panels"/more_*.png; do
    [ -f "$f" ] && cp "$f" "$RES_DIR/art/"
  done
else
  echo "warning: missing art/panels; launcher will show placeholders" >&2
fi

if [ -d "$ROOT/art/sounds" ]; then
  mkdir -p "$RES_DIR/sounds"
  for f in "$ROOT/art/sounds"/*_move.wav "$ROOT/art/sounds"/*_launch.wav; do
    [ -f "$f" ] && cp "$f" "$RES_DIR/sounds/"
  done
else
  echo "warning: missing art/sounds; launcher will be silent" >&2
fi

if [ -d "$ROOT/art/steam" ]; then
  cp -R "$ROOT/art/steam" "$RES_DIR/steam_art"
fi

LIC_DIR="$RES_DIR/licences"
mkdir -p "$LIC_DIR/patches/mame-libretro" "$LIC_DIR/patches/vita3k-libretro"
[ -f "$ROOT/src/t3k_runtime/THIRD-PARTY.txt" ] && cp "$ROOT/src/t3k_runtime/THIRD-PARTY.txt" "$LIC_DIR/Tempest 3000 native attribution.txt"
[ -f "$ROOT/third_party/virtualjaguar/LICENSE" ] && cp "$ROOT/third_party/virtualjaguar/LICENSE" "$LIC_DIR/Virtual Jaguar (libretro) - LICENSE.txt"
[ -f "$ROOT/third_party/SDL/LICENSE.txt" ] && cp "$ROOT/third_party/SDL/LICENSE.txt" "$LIC_DIR/SDL 3 - LICENSE.txt"
if [ "$NO_LIBSNDFILE" = "0" ]; then
  if [ ! -f "$ROOT/third_party/libsndfile/COPYING" ]; then
    echo "error: libsndfile LGPL-2.1 licence text not found: $ROOT/third_party/libsndfile/COPYING" >&2
    exit 1
  fi
  cp "$ROOT/third_party/libsndfile/COPYING" "$LIC_DIR/libsndfile - COPYING.txt"
  if [ ! -f "$ROOT/third_party/licences/Xiph-codecs-LICENSE.txt" ]; then
    echo "error: Xiph codec BSD licence notices not found: $ROOT/third_party/licences/Xiph-codecs-LICENSE.txt" >&2
    exit 1
  fi
  cp "$ROOT/third_party/licences/Xiph-codecs-LICENSE.txt" "$LIC_DIR/Xiph codecs (libogg, libvorbis, FLAC, Opus) - LICENSE.txt"
fi
if [ -n "$MAME_CORE" ]; then
  MAME_LIC=""
  for cand in "$MAME_SRC_DIR/COPYING" "$ROOT/third_party/licences/MAME-COPYING.txt"; do
    if [ -f "$cand" ]; then MAME_LIC="$cand"; break; fi
  done
  if [ -z "$MAME_LIC" ]; then
    echo "error: MAME licence text not found (expected $MAME_SRC_DIR/COPYING or $ROOT/third_party/licences/MAME-COPYING.txt)" >&2
    exit 1
  fi
  cp "$MAME_LIC" "$LIC_DIR/MAME (libretro) - COPYING.txt"
  MAME_LEGAL_DIR=""
  for cand in "$MAME_SRC_DIR/docs/legal" "$ROOT/third_party/licences/mame-legal"; do
    if [ -f "$cand/GPL-2.0" ]; then MAME_LEGAL_DIR="$cand"; break; fi
  done
  if [ -z "$MAME_LEGAL_DIR" ]; then
    echo "error: MAME docs/legal GPL-2.0 text not found (expected $MAME_SRC_DIR/docs/legal/GPL-2.0 or $ROOT/third_party/licences/mame-legal/GPL-2.0)" >&2
    exit 1
  fi
  mkdir -p "$LIC_DIR/mame-legal"
  cp "$MAME_LEGAL_DIR"/* "$LIC_DIR/mame-legal/"
fi
if [ -n "$VITA3K_CORE" ]; then
  VITA3K_LIC=""
  for cand in "$VITA3K_SRC_DIR/COPYING.txt" "$ROOT/third_party/licences/Vita3K-COPYING.txt"; do
    if [ -f "$cand" ]; then VITA3K_LIC="$cand"; break; fi
  done
  if [ -z "$VITA3K_LIC" ]; then
    echo "error: Vita3K licence text not found (expected $VITA3K_SRC_DIR/COPYING.txt or $ROOT/third_party/licences/Vita3K-COPYING.txt)" >&2
    exit 1
  fi
  cp "$VITA3K_LIC" "$LIC_DIR/Vita3K (libretro) - COPYING.txt"
fi
if [ -n "$MOLTENVK_LIB" ]; then
  MVK_LIC="$ROOT/third_party/licences/MoltenVK-LICENSE.txt"
  if [ ! -f "$MVK_LIC" ]; then
    echo "error: MoltenVK Apache-2.0 licence text not found: $MVK_LIC" >&2
    exit 1
  fi
  cp "$MVK_LIC" "$LIC_DIR/MoltenVK - LICENSE.txt"
fi
for p in "$ROOT/third_party/patches/mame-libretro"/*.patch; do
  [ -f "$p" ] && cp "$p" "$LIC_DIR/patches/mame-libretro/"
done
for p in "$ROOT/third_party/patches/vita3k-libretro"/*.patch; do
  [ -f "$p" ] && cp "$p" "$LIC_DIR/patches/vita3k-libretro/"
done

cat > "$LIC_DIR/SOURCE.txt" <<'EOF'
SOURCE
======

The complete source of this collection - our programs and every change made to the emulator cores - is in the
Tempest Collection GitHub repository:

  src/t3k_runtime/                native Tempest 3000 reconstruction and standalone NUZ / Vorbis readers
  src/                            the launcher and the game programs (t2k, t3k, t81, txk)
  third_party/virtualjaguar/      Virtual Jaguar (GPL-3), with our changes (LLAMASOFT-NOTES.txt)
  third_party/patches/            our changes to MAME and Vita3K (also in patches/ here), applied by tools/get_third_party.sh to:
                                    MAME (libretro) https://github.com/libretro/mame at 5f5a0774 (GPL-2.0, full texts in mame-legal/)
                                    Vita3K (libretro) https://github.com/WizzardSK/vita3k-libretro at 29ad0e79 (GPL-2.0)
  SDL 3.4.16 (zlib) and MoltenVK (Apache-2.0, loaded dynamically at runtime) are used unmodified.
  libsndfile 1.2.2 (LGPL-2.1, loaded dynamically at runtime) is built unmodified by tools/build_libsndfile_macos.sh
  with statically linked Xiph BSD codecs (libogg 1.3.5, libvorbis 1.3.7, FLAC 1.4.3, Opus 1.5.2; notices included here).
EOF

cat > "$RES_DIR/README.txt" <<'EOF'
TEMPEST COLLECTION (macOS Apple Silicon)
========================================

NO GAMES OR FIRMWARE ARE INCLUDED: bring your own copies.

Where to put your game files:
  Option 1 (default): ~/Library/Application Support/TempestCollection/game/
  Option 2 (portable): a game/ folder right next to TempestCollection.app

Supported files:
  Tempest (1981 arcade)   tempest.zip             MAME romset (MAME 0.289+; merged set also enables Tempest Tubes)
  Tempest 2000 (Jaguar)   <name>.jag or .j64      cartridge image (file name must contain "Tempest")
  Tempest 3000 (Nuon)     <name>.iso, .mdf, .nuz  disc image (file name must contain "Tempest")
                                                  (the launcher offers to compress .iso/.mdf to .nuz on first start)
  TxK (PS Vita)           PCSB00494 / PCSE00397   unpacked NoNpDrm/FAGDec folder, or .pkg + .zrif / work.bin licence

TxK Vita firmware (free from Sony):
  Place PSVUPDAT.PUP (and optional PSP2UPDAT.PUP font package) in:
    ~/Library/Application Support/TempestCollection/vita_firmware/
  (or a portable vita_firmware/ folder right next to TempestCollection.app).

Settings, saves, save states, and Vita3K core data are stored outside the app bundle in:
  ~/Library/Application Support/TempestCollection/userdata/
  ~/Library/Application Support/TempestCollection/system/
EOF
if [ "$NOTARIZE" = "0" ]; then
  cat >> "$RES_DIR/README.txt" <<'EOF'

First launch (ad-hoc signed build):
  If macOS Gatekeeper warns about an unidentified developer, right-click TempestCollection.app -> Open
  (or run: xattr -dr com.apple.quarantine TempestCollection.app).
EOF
fi
cat >> "$RES_DIR/README.txt" <<'EOF'

Controls:
  Esc / Back (View) opens each game's settings menu (where buttons can be remapped).
  F11 or Cmd+Ctrl+F toggles fullscreen.
EOF

# 7. Unconditional release safety check: refuse to ship any copyrighted game files, firmware, or user saves.
echo "== Running release safety audit"
python3 - "$STAGE_APP" <<'PY'
import os, sys

app_root = os.path.abspath(sys.argv[1])
forbidden_exts = {
    ".jag", ".j64", ".rom", ".iso", ".mdf", ".mds", ".nuz", ".chd",
    ".pup", ".pkg", ".rif", ".zrif", ".vpk", ".suprx", ".self", ".sprx",
    ".state", ".eeprom", ".bak",
}
forbidden_names = {"tempest.zip", "eboot.bin", "work.bin", "param.sfo"}
forbidden_dirs = {"userdata", "vita_firmware", "pcsb00494", "pcse00397", "vs0", "os0", "sa0"}
violations = []

for dirpath, _, filenames in os.walk(app_root):
    rel_dir = os.path.relpath(dirpath, app_root).replace("\\", "/").lower()
    dir_parts = set(rel_dir.split("/")) if rel_dir != "." else set()
    bad_dir = bool(dir_parts & forbidden_dirs) or "/system/vita3k/" in f"/{rel_dir}/"
    for fn in filenames:
        rel = f"{rel_dir}/{fn}" if rel_dir != "." else fn
        low = fn.lower()
        _, ext = os.path.splitext(low)
        if ext in forbidden_exts or low in forbidden_names or bad_dir:
            violations.append(rel)

if violations:
    print("error: forbidden game, firmware, or user files found in bundle:", file=sys.stderr)
    for v in violations:
        print(f"  NOT ALLOWED: {v}", file=sys.stderr)
    sys.exit(1)
print("OK: safety audit passed (0 forbidden game/firmware/save files)")
PY

# 8. Inside-out code signing: nested dylibs -> helper executables -> txk (with JIT entitlements) -> outer .app.
# Signing inside-out (without --deep) preserves txk's per-binary entitlements without leaking allow-jit onto other binaries.
SIGN_OPTS=(--force --sign "$CODESIGN_IDENTITY")
TXK_ENTITLEMENTS="$TXK_ENTITLEMENTS_SRC"
ADHOC_DL_ENTITLEMENTS=""
if [ "$CODESIGN_IDENTITY" != "-" ]; then
  HARDENED_RUNTIME=1
  SIGN_OPTS+=(--options runtime --timestamp)
elif [ "$HARDENED_RUNTIME" = "1" ]; then
  SIGN_OPTS+=(--options runtime)
  TXK_ENTITLEMENTS="$STAGE_TMP/txk-adhoc-runtime.entitlements"
  python3 - "$TXK_ENTITLEMENTS_SRC" "$TXK_ENTITLEMENTS" <<'PY'
import plistlib, sys
with open(sys.argv[1], "rb") as f:
    data = plistlib.load(f)
data["com.apple.security.cs.disable-library-validation"] = True
with open(sys.argv[2], "wb") as f:
    plistlib.dump(data, f, fmt=plistlib.FMT_XML)
PY
  plutil -lint "$TXK_ENTITLEMENTS" >/dev/null
  ADHOC_DL_ENTITLEMENTS="$STAGE_TMP/adhoc-runtime-dlopen.entitlements"
  cat > "$ADHOC_DL_ENTITLEMENTS" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>com.apple.security.cs.disable-library-validation</key>
  <true/>
</dict>
</plist>
EOF
  plutil -lint "$ADHOC_DL_ENTITLEMENTS" >/dev/null
  echo "== Hardened runtime + ad-hoc signing: enabling disable-library-validation for ad-hoc dylibs (txk also gets allow-jit)"
fi

echo "== Signing $STAGE_APP (identity: '$CODESIGN_IDENTITY', hardened-runtime: $HARDENED_RUNTIME, notarize: $NOTARIZE)"
for dylib in "$FW_DIR"/*.dylib; do
  [ -f "$dylib" ] && codesign "${SIGN_OPTS[@]}" "$dylib"
done
for helper in "$MACOS_DIR/t2k" "$MACOS_DIR/t3k"; do
  codesign "${SIGN_OPTS[@]}" "$helper"
done
if [ -n "$ADHOC_DL_ENTITLEMENTS" ]; then
  codesign "${SIGN_OPTS[@]}" --entitlements "$ADHOC_DL_ENTITLEMENTS" "$MACOS_DIR/t81"
else
  codesign "${SIGN_OPTS[@]}" "$MACOS_DIR/t81"
fi
if [ "$BUNDLE_TXK" = "1" ]; then
  codesign "${SIGN_OPTS[@]}" --entitlements "$TXK_ENTITLEMENTS" "$MACOS_DIR/txk"
fi
if [ -n "$ADHOC_DL_ENTITLEMENTS" ]; then
  codesign "${SIGN_OPTS[@]}" --entitlements "$ADHOC_DL_ENTITLEMENTS" "$STAGE_APP"
else
  codesign "${SIGN_OPTS[@]}" "$STAGE_APP"
fi

# 9. Post-assembly verification: codesign, txk entitlements isolation, txk runtime/JIT smoke check, arm64 slices, and resolved linkage.
echo "== Verifying bundle signature, entitlements, and linkage"
codesign --verify --deep --strict "$STAGE_APP"
if [ "$BUNDLE_TXK" = "1" ]; then
  TXK_ENT_OUT="$(codesign -d --entitlements - --xml "$MACOS_DIR/txk" 2>/dev/null || true)"
  if ! grep -q "com.apple.security.cs.allow-jit" <<< "$TXK_ENT_OUT"; then
    echo "error: signed Contents/MacOS/txk is missing com.apple.security.cs.allow-jit entitlement" >&2
    exit 1
  fi
fi
for macho in "$MACOS_DIR"/* "$FW_DIR"/*.dylib; do
  [ -f "$macho" ] || continue
  [ "$macho" = "$MACOS_DIR/txk" ] && continue
  ENT_OUT="$(codesign -d --entitlements - --xml "$macho" 2>/dev/null || true)"
  if grep -q "com.apple.security.cs.allow-jit" <<< "$ENT_OUT"; then
    echo "error: com.apple.security.cs.allow-jit leaked onto $macho" >&2
    exit 1
  fi
done
if [ "$CODESIGN_IDENTITY" != "-" ]; then
  for target in "$MACOS_DIR"/* "$FW_DIR"/*.dylib "$STAGE_APP"; do
    [ -e "$target" ] || continue
    SIGN_INFO="$(codesign -d --verbose=4 "$target" 2>&1)"
    if ! grep -Eq 'flags=0x[0-9a-fA-F]+\([^)]*runtime[^)]*\)' <<< "$SIGN_INFO"; then
      echo "error: signed target is missing Hardened Runtime flag: $target" >&2
      exit 1
    fi
    if ! grep -Eq '^Timestamp=' <<< "$SIGN_INFO"; then
      echo "error: signed target is missing a sealed secure Timestamp: $target" >&2
      exit 1
    fi
    TARGET_ENT="$(codesign -d --entitlements - --xml "$target" 2>/dev/null || true)"
    if grep -q "com.apple.security.cs.disable-library-validation" <<< "$TARGET_ENT"; then
      echo "error: unexpected com.apple.security.cs.disable-library-validation on non-ad-hoc signed target: $target" >&2
      exit 1
    fi
  done
  if [ "$NOTARIZE" = "1" ]; then
    APP_SIGN_INFO="$(codesign -d --verbose=4 "$STAGE_APP" 2>&1)"
    if ! grep -Eq '^Authority=Developer ID Application:' <<< "$APP_SIGN_INFO"; then
      echo "error: --notarize requires a 'Developer ID Application' certificate; signed bundle authority does not match:" >&2
      grep -E '^Authority=' <<< "$APP_SIGN_INFO" >&2 || true
      exit 1
    fi
  fi
fi
if [ "$BUNDLE_TXK" = "1" ]; then
  (cd / && "$MACOS_DIR/txk" --check-runtime)
fi

python3 - "$STAGE_APP" <<'PY'
import glob, os, re, subprocess, sys

app_root = os.path.realpath(sys.argv[1])
macos_dir = os.path.join(app_root, "Contents", "MacOS")
fw_dir = os.path.join(app_root, "Contents", "Frameworks")
machos = [p for p in sorted(glob.glob(os.path.join(macos_dir, "*")) + glob.glob(os.path.join(fw_dir, "*.dylib"))) if os.path.isfile(p)]

def is_inside_app(p: str) -> bool:
    rp = os.path.realpath(p)
    return rp == app_root or rp.startswith(app_root + os.sep)

def parse_rpaths(path: str):
    out = subprocess.check_output(["otool", "-l", path], text=True)
    rpaths = []
    lines = out.splitlines()
    for i, line in enumerate(lines):
        if "cmd LC_RPATH" in line:
            for j in range(i + 1, min(i + 6, len(lines))):
                m = re.search(r"path\s+(.+?)\s+\(offset", lines[j])
                if m:
                    rpaths.append(m.group(1))
                    break
    return rpaths

def get_install_id(path: str):
    out = subprocess.check_output(["otool", "-D", path], text=True).splitlines()
    return out[1].strip() if len(out) >= 2 else ""

def expand_token(p: str, loader_dir: str) -> str:
    if p.startswith("@loader_path/"):
        return os.path.normpath(os.path.join(loader_dir, p[len("@loader_path/"):]))
    if p.startswith("@executable_path/"):
        return os.path.normpath(os.path.join(macos_dir, p[len("@executable_path/"):]))
    return p

errors = []
for bin_path in machos:
    file_out = subprocess.check_output(["file", bin_path], text=True)
    if "arm64" not in file_out:
        errors.append(f"{bin_path}: missing arm64 slice ({file_out.strip()})")

    loader_dir = os.path.dirname(bin_path)
    install_id = get_install_id(bin_path) if bin_path.endswith(".dylib") else ""

    # Audit LC_RPATH entries: reject any rpath resolving outside the bundle.
    rpaths = parse_rpaths(bin_path)
    resolved_rpaths = []
    for rp in rpaths:
        exp = expand_token(rp, loader_dir)
        if not exp.startswith("/") or not is_inside_app(exp):
            errors.append(f"{bin_path}: LC_RPATH '{rp}' resolves outside bundle ({exp})")
        else:
            resolved_rpaths.append(exp)

    # Audit every LC_LOAD_DYLIB entry.
    deps_out = subprocess.check_output(["otool", "-L", bin_path], text=True).splitlines()[1:]
    for line in deps_out:
        dep = line.strip().split(" ", 1)[0]
        if not dep or dep == install_id:
            continue
        if dep.startswith("/usr/lib/") or dep.startswith("/System/Library/"):
            continue
        if dep.startswith("@loader_path/") or dep.startswith("@executable_path/"):
            target = expand_token(dep, loader_dir)
            if not os.path.isfile(target) or not is_inside_app(target):
                errors.append(f"{bin_path}: dependency '{dep}' does not resolve inside bundle ({target})")
        elif dep.startswith("@rpath/"):
            rel = dep[len("@rpath/"):]
            found = None
            for rp in resolved_rpaths:
                cand = os.path.normpath(os.path.join(rp, rel))
                if os.path.isfile(cand) and is_inside_app(cand):
                    found = cand
                    break
            if not found:
                errors.append(f"{bin_path}: @rpath dependency '{dep}' not found inside bundle (rpaths={resolved_rpaths})")
        else:
            errors.append(f"{bin_path}: external non-system dependency '{dep}'")

if errors:
    print("error: bundle linkage audit failed:", file=sys.stderr)
    for e in errors:
        print(f"  {e}", file=sys.stderr)
    sys.exit(1)

print(f"OK: verified arm64 slices and self-contained resolved linkage across {len(machos)} Mach-O files")
PY

notarize_and_staple() {
  local submit_artifact="$1"
  local staple_target="$2"
  local label="$3"
  local out_json="$STAGE_TMP/notary-submit-${label}.json"
  local out_err="$STAGE_TMP/notary-submit-${label}.err"
  local rc=0

  echo "== Submitting $label to Apple notary service ($submit_artifact)"
  xcrun notarytool submit "$submit_artifact" "${NOTARY_AUTH_ARGS[@]}" --wait --output-format json >"$out_json" 2>"$out_err" || rc=$?

  local parsed status sub_id msg
  parsed="$(python3 - "$out_json" <<'PY'
import json, sys
try:
    with open(sys.argv[1], "r", encoding="utf-8") as f:
        data = json.load(f)
except Exception:
    data = {}
print(data.get("status", ""))
print(data.get("id", ""))
print(data.get("message", ""))
PY
)"
  status="$(sed -n '1p' <<< "$parsed")"
  sub_id="$(sed -n '2p' <<< "$parsed")"
  msg="$(sed -n '3p' <<< "$parsed")"

  if [ "$rc" -ne 0 ] || [ "$status" != "Accepted" ]; then
    echo "error: notarization failed for $label (exit=$rc, status='${status:-unknown}', id='${sub_id:-none}', message='${msg:-}')" >&2
    [ -s "$out_err" ] && cat "$out_err" >&2
    [ -s "$out_json" ] && cat "$out_json" >&2
    if [ -n "$sub_id" ]; then
      echo "== Fetching notarytool log for submission $sub_id" >&2
      xcrun notarytool log "$sub_id" "${NOTARY_AUTH_ARGS[@]}" >&2 || true
    fi
    exit 1
  fi

  echo "== Stapling and validating notarization ticket on $staple_target (submission $sub_id)"
  xcrun stapler staple "$staple_target"
  xcrun stapler validate "$staple_target"
}

if [ "$NOTARIZE" = "1" ]; then
  NOTARY_APP_ZIP="$STAGE_TMP/notary-app.zip"
  rm -f "$NOTARY_APP_ZIP"
  ditto -c -k --sequesterRsrc --keepParent "$STAGE_APP" "$NOTARY_APP_ZIP"
  notarize_and_staple "$NOTARY_APP_ZIP" "$STAGE_APP" "app"
  rm -f "$NOTARY_APP_ZIP"
  echo "== Assessing Gatekeeper policy on $STAGE_APP"
  spctl --assess --type execute --verbose=4 "$STAGE_APP"
fi

# Build staged release archives from $STAGE_APP before publishing any outputs so a failed
# DMG signing/notarization step leaves any previously published .app/.zip/.dmg intact.
RELEASE_DATE="$(date +%Y-%m-%d)"
ZIP_PATH=""
ZIP_TMP=""
if [ "$MAKE_ZIP" = "1" ]; then
  ZIP_PATH="$(dirname "$APP_OUT")/TempestCollection-macos-arm64-${RELEASE_DATE}.zip"
  ZIP_TMP="$STAGE_TMP/out.zip"
  rm -f "$ZIP_TMP"
  ditto -c -k --sequesterRsrc --keepParent "$STAGE_APP" "$ZIP_TMP"
fi

DMG_PATH=""
DMG_TMP=""
if [ "$MAKE_DMG" = "1" ]; then
  DMG_PATH="$(dirname "$APP_OUT")/TempestCollection-macos-arm64-${RELEASE_DATE}.dmg"
  DMG_STAGE="$STAGE_TMP/dmg_root"
  DMG_RW="$STAGE_TMP/out-rw.dmg"
  DMG_TMP="$STAGE_TMP/out.dmg"
  DMG_VOLNAME="Tempest Collection"
  DMG_APP_NAME="$(basename "$APP_OUT")"
  DMG_NO_FINDER="${DMG_NO_FINDER:-0}"
  DMG_REQUIRE_FINDER="${DMG_REQUIRE_FINDER:-0}"

  mkdir -p "$DMG_STAGE"
  ditto "$STAGE_APP" "$DMG_STAGE/$DMG_APP_NAME"
  ln -s /Applications "$DMG_STAGE/Applications"
  cp "$STAGE_APP/Contents/Resources/README.txt" "$DMG_STAGE/README.txt"

  STAGE_KB="$(du -sk "$DMG_STAGE" | awk '{print $1}')"
  DMG_MB=$(( (STAGE_KB / 1024) + 32 ))
  rm -f "$DMG_RW" "$DMG_TMP"
  hdiutil create -volname "$DMG_VOLNAME" -srcfolder "$DMG_STAGE" -ov -format UDRW -fs HFS+ -size "${DMG_MB}m" "$DMG_RW" >/dev/null

  ATTACH_PLIST="$STAGE_TMP/dmg_attach.plist"
  DMG_ATTACH_PLIST="$ATTACH_PLIST"
  hdiutil attach -readwrite -noverify -noautoopen -plist "$DMG_RW" >"$ATTACH_PLIST"
  ATTACH_PARSED="$(python3 - "$ATTACH_PLIST" <<'PY'
import plistlib, sys
with open(sys.argv[1], "rb") as f:
    data = plistlib.load(f)
dev = ""
mnt = ""
for ent in data.get("system-entities", []):
    if ent.get("mount-point"):
        dev = ent.get("dev-entry", "")
        mnt = ent.get("mount-point", "")
        break
if not dev:
    for ent in data.get("system-entities", []):
        if ent.get("dev-entry"):
            dev = ent["dev-entry"]
            break
print(dev)
print(mnt)
PY
)"
  DMG_ATTACH_DEV="$(sed -n '1p' <<< "$ATTACH_PARSED")"
  DMG_MOUNT="$(sed -n '2p' <<< "$ATTACH_PARSED")"
  if [ -z "$DMG_ATTACH_DEV" ] || [ -z "$DMG_MOUNT" ] || [ ! -d "$DMG_MOUNT" ]; then
    echo "error: failed to attach temporary UDRW DMG for layout ($DMG_RW)" >&2
    exit 1
  fi
  DMG_DISK_NAME="$(basename "$DMG_MOUNT")"

  # Attach AppIcon.icns as the volume's custom icon (works in both GUI and headless/CI runs).
  cp "$STAGE_APP/Contents/Resources/AppIcon.icns" "$DMG_MOUNT/.VolumeIcon.icns"
  chflags hidden "$DMG_MOUNT/.VolumeIcon.icns" 2>/dev/null || true
  if command -v SetFile >/dev/null 2>&1; then
    SetFile -a C "$DMG_MOUNT"
  else
    python3 - "$DMG_MOUNT" <<'PY'
import struct, subprocess, sys
mnt = sys.argv[1]
attr = "com.apple.FinderInfo"
r = subprocess.run(["xattr", "-px", attr, mnt], capture_output=True, text=True)
if r.returncode == 0:
    raw = bytearray(bytes.fromhex("".join(r.stdout.split())))
else:
    raw = bytearray(32)
if len(raw) < 32:
    raw.extend(b"\x00" * (32 - len(raw)))
flags = struct.unpack_from(">H", raw, 8)[0] | 0x0400  # kHasCustomIcon
struct.pack_into(">H", raw, 8, flags)
subprocess.run(["xattr", "-wx", attr, raw.hex(), mnt], check=True)
PY
  fi

  # Best-effort Finder window geometry and icon placement (graceful fallback when headless).
  FINDER_APPLIED=0
  FINDER_SKIP_REASON=""
  if [ "$DMG_NO_FINDER" = "1" ]; then
    FINDER_SKIP_REASON="DMG_NO_FINDER=1"
  elif [ "$(launchctl managername 2>/dev/null || true)" != "Aqua" ] || ! pgrep -x Finder >/dev/null 2>&1; then
    FINDER_SKIP_REASON="no active Aqua Finder GUI session"
  else
    FINDER_ERR="$STAGE_TMP/dmg_finder.err"
    rm -f "$FINDER_ERR"
    if python3 - "$DMG_DISK_NAME" "$DMG_APP_NAME" "$FINDER_ERR" <<'PY'
import subprocess, sys

disk_name, app_name, err_path = sys.argv[1:4]
script = r'''
on run argv
  set diskName to item 1 of argv
  set appName to item 2 of argv
  tell application "Finder"
    tell disk diskName
      open
      set win to container window
      set current view of win to icon view
      set toolbar visible of win to false
      set statusbar visible of win to false
      try
        set pathbar visible of win to false
      end try
      try
        set sidebar width of win to 0
      end try
      set the bounds of win to {200, 120, 740, 480}
      set opts to the icon view options of win
      set arrangement of opts to not arranged
      set icon size of opts to 104
      set text size of opts to 13
      set position of item appName of win to {155, 135}
      set position of item "Applications" of win to {385, 135}
      set position of item "README.txt" of win to {270, 275}
      update without registering applications
      delay 1
      close
    end tell
  end tell
end run
'''
try:
    r = subprocess.run(
        ["osascript", "-", disk_name, app_name],
        input=script,
        text=True,
        capture_output=True,
        timeout=20,
    )
except subprocess.TimeoutExpired:
    with open(err_path, "w", encoding="utf-8") as f:
        f.write("Finder AppleScript timed out after 20s (check Automation permission or set DMG_NO_FINDER=1)\n")
    sys.exit(1)
except Exception as e:
    with open(err_path, "w", encoding="utf-8") as f:
        f.write(f"Finder AppleScript invocation error: {e}\n")
    sys.exit(1)
if r.returncode != 0:
    with open(err_path, "w", encoding="utf-8") as f:
        f.write(r.stderr or r.stdout or f"osascript exited {r.returncode}\n")
    sys.exit(r.returncode)
PY
    then
      FINDER_APPLIED=1
      echo "OK: applied Finder DMG window layout ($DMG_VOLNAME)"
    else
      if [ -s "$FINDER_ERR" ]; then
        FINDER_SKIP_REASON="$(tr '\n' ' ' < "$FINDER_ERR" | sed 's/ *$//')"
      else
        FINDER_SKIP_REASON="Finder AppleScript helper failed"
      fi
    fi
  fi

  if [ "$FINDER_APPLIED" != "1" ]; then
    if [ "$DMG_REQUIRE_FINDER" = "1" ]; then
      echo "error: Finder DMG layout required (DMG_REQUIRE_FINDER=1) but unavailable: ${FINDER_SKIP_REASON:-unknown error}" >&2
      exit 1
    fi
    echo "warning: skipping Finder DMG layout (${FINDER_SKIP_REASON:-unknown error}); DMG will still include custom volume icon" >&2
  fi

  # Wait briefly for Finder/disk buffers to flush, then detach cleanly before converting to UDZO.
  sync
  DETACHED=0
  for _ in 1 2 3 4 5; do
    if hdiutil detach "$DMG_ATTACH_DEV" -quiet >/dev/null 2>&1; then
      DETACHED=1
      break
    fi
    sleep 1
  done
  if [ "$DETACHED" != "1" ]; then
    hdiutil detach "$DMG_ATTACH_DEV" -force -quiet
  fi
  DMG_ATTACH_DEV=""
  DMG_ATTACH_PLIST=""

  hdiutil convert "$DMG_RW" -format UDZO -imagekey zlib-level=9 -ov -o "$DMG_TMP" >/dev/null
  rm -f "$DMG_RW"

  if [ "$CODESIGN_IDENTITY" != "-" ]; then
    echo "== Signing $DMG_TMP (identity: '$CODESIGN_IDENTITY')"
    codesign --force --sign "$CODESIGN_IDENTITY" --timestamp "$DMG_TMP"
    codesign --verify --verbose=2 "$DMG_TMP"
    DMG_SIGN_INFO="$(codesign -d --verbose=4 "$DMG_TMP" 2>&1)"
    if ! grep -Eq '^Timestamp=' <<< "$DMG_SIGN_INFO"; then
      echo "error: signed DMG is missing a sealed secure Timestamp: $DMG_TMP" >&2
      exit 1
    fi
  fi
  if [ "$NOTARIZE" = "1" ]; then
    notarize_and_staple "$DMG_TMP" "$DMG_TMP" "dmg"
    echo "== Assessing Gatekeeper policy on $DMG_TMP"
    spctl --assess --type open --context context:primary-signature --verbose=4 "$DMG_TMP"
  fi
fi

# 10. Atomically publish verified staging bundle and archives into final destination.
if [ -d "$APP_OUT" ]; then
  BACKUP_APP="$STAGE_TMP/prev_backup.app"
  mv "$APP_OUT" "$BACKUP_APP"
  if ! mv "$STAGE_APP" "$APP_OUT"; then
    mv "$BACKUP_APP" "$APP_OUT"
    exit 1
  fi
  rm -rf "$BACKUP_APP"
else
  mv "$STAGE_APP" "$APP_OUT"
fi

codesign --verify --deep --strict "$APP_OUT"
BUNDLE_SIZE="$(du -sh "$APP_OUT" | awk '{print $1}')"
echo "OK: assembled $APP_OUT ($BUNDLE_SIZE, version $APP_VERSION, LSMinimumSystemVersion $EFFECTIVE_MINOS)"

if [ "$MAKE_ZIP" = "1" ]; then
  mv -f "$ZIP_TMP" "$ZIP_PATH"
  ZIP_SIZE="$(du -sh "$ZIP_PATH" | awk '{print $1}')"
  echo "OK: release zip $ZIP_PATH ($ZIP_SIZE)"
fi

if [ "$MAKE_DMG" = "1" ]; then
  mv -f "$DMG_TMP" "$DMG_PATH"
  DMG_SIZE="$(du -sh "$DMG_PATH" | awk '{print $1}')"
  echo "OK: release dmg $DMG_PATH ($DMG_SIZE)"
fi
