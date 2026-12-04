#!/usr/bin/env bash
# Builds (unless --skip-build) and packages a self-contained, ad-hoc signed macOS arm64
# dist/TempestCollection.app bundle (never including copyrighted game ROMs, disc images,
# firmware, or user saves).
#
# Usage:
#   bash tools/package_macos.sh [--skip-build] [--zip|--release] [--no-libsndfile] [--allow-missing-mame] [--out=PATH]
#
# Environment overrides:
#   BUILD_DIR                 CMake build directory (default: $ROOT/build)
#   T81_CORE_PATH             Path to tempest_libretro.dylib (default: $BUILD_DIR/tempest_libretro.dylib or third_party/mame-libretro/tempest_libretro.dylib)
#   LIBSNDFILE_PATH           Explicit path to libsndfile.1.dylib (default: auto-detected from Homebrew)
#   MACOSX_DEPLOYMENT_TARGET  macOS minimum deployment target (default: 13.0)
#   APP_VERSION               CFBundleShortVersionString / CFBundleVersion (default: 1.4.0)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
DEPLOY_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
APP_VERSION="${APP_VERSION:-1.4.0}"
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
NO_LIBSNDFILE=0
ALLOW_MISSING_MAME=0
for arg in "$@"; do
  case "$arg" in
    --skip-build) SKIP_BUILD=1 ;;
    --zip|--release) MAKE_ZIP=1 ;;
    --no-libsndfile) NO_LIBSNDFILE=1 ;;
    --allow-missing-mame) ALLOW_MISSING_MAME=1 ;;
    --out=*) APP_OUT="${arg#--out=}" ;;
    *)
      echo "error: unknown option: $arg" >&2
      echo "Usage: bash tools/package_macos.sh [--skip-build] [--zip|--release] [--no-libsndfile] [--allow-missing-mame] [--out=PATH]" >&2
      exit 1
      ;;
  esac
done

if [ "$SKIP_BUILD" = "0" ]; then
  BUILD_FLAGS=()
  if [ "$ALLOW_MISSING_MAME" = "1" ]; then
    BUILD_FLAGS+=(--skip-cores)
  fi
  BUILD_DIR="$BUILD_DIR" MACOSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET" \
    bash "$ROOT/tools/build_macos.sh" ${BUILD_FLAGS[@]+"${BUILD_FLAGS[@]}"}
fi

for bin in tempest t2k t3k t81; do
  if [ ! -x "$BUILD_DIR/$bin" ]; then
    echo "error: missing built executable: $BUILD_DIR/$bin (run without --skip-build)" >&2
    exit 1
  fi
done

# Locate tempest_libretro.dylib.
MAME_CORE="${T81_CORE_PATH:-}"
if [ -z "$MAME_CORE" ]; then
  if [ -f "$BUILD_DIR/tempest_libretro.dylib" ]; then
    MAME_CORE="$BUILD_DIR/tempest_libretro.dylib"
  elif [ -f "$ROOT/third_party/mame-libretro/tempest_libretro.dylib" ]; then
    MAME_CORE="$ROOT/third_party/mame-libretro/tempest_libretro.dylib"
  fi
fi
if [ -z "$MAME_CORE" ] || [ ! -f "$MAME_CORE" ]; then
  if [ "$ALLOW_MISSING_MAME" = "1" ]; then
    echo "warning: packaging without tempest_libretro.dylib (--allow-missing-mame)" >&2
    MAME_CORE=""
  else
    echo "error: tempest_libretro.dylib not found (build with 'bash tools/build_mame.sh', set T81_CORE_PATH=..., or pass --allow-missing-mame)" >&2
    exit 1
  fi
fi

# Locate libsndfile.1.dylib (unless --no-libsndfile).
SNDFILE_SRC="${LIBSNDFILE_PATH:-}"
if [ "$NO_LIBSNDFILE" = "0" ] && [ -z "$SNDFILE_SRC" ]; then
  for cand in \
    /opt/homebrew/opt/libsndfile/lib/libsndfile.1.dylib \
    /usr/local/opt/libsndfile/lib/libsndfile.1.dylib; do
    if [ -f "$cand" ]; then
      SNDFILE_SRC="$cand"
      break
    fi
  done
  if [ -z "$SNDFILE_SRC" ] && command -v brew >/dev/null 2>&1; then
    BREW_PREFIX="$(brew --prefix libsndfile 2>/dev/null || true)"
    if [ -n "$BREW_PREFIX" ] && [ -f "$BREW_PREFIX/lib/libsndfile.1.dylib" ]; then
      SNDFILE_SRC="$BREW_PREFIX/lib/libsndfile.1.dylib"
    fi
  fi
fi
if [ "$NO_LIBSNDFILE" = "0" ] && { [ -z "$SNDFILE_SRC" ] || [ ! -f "$SNDFILE_SRC" ]; }; then
  echo "error: libsndfile.1.dylib not found (install via 'brew install libsndfile', set LIBSNDFILE_PATH=..., or pass --no-libsndfile)" >&2
  exit 1
fi

CONTENTS="$APP_OUT/Contents"
MACOS_DIR="$CONTENTS/MacOS"
FW_DIR="$CONTENTS/Frameworks"
RES_DIR="$CONTENTS/Resources"

echo "== Assembling $APP_OUT"
rm -rf "$APP_OUT"
mkdir -p "$MACOS_DIR" "$FW_DIR" "$RES_DIR"

# 1. Executables in Contents/MacOS/.
cp "$BUILD_DIR/tempest" "$MACOS_DIR/TempestCollection"
cp "$BUILD_DIR/t2k" "$MACOS_DIR/t2k"
cp "$BUILD_DIR/t3k" "$MACOS_DIR/t3k"
cp "$BUILD_DIR/t81" "$MACOS_DIR/t81"
chmod +x "$MACOS_DIR/TempestCollection" "$MACOS_DIR/t2k" "$MACOS_DIR/t3k" "$MACOS_DIR/t81"

# 2. Info.plist.
cat > "$CONTENTS/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key>
  <string>en</string>
  <key>CFBundleDisplayName</key>
  <string>Tempest Collection</string>
  <key>CFBundleExecutable</key>
  <string>TempestCollection</string>
  <key>CFBundleIconFile</key>
  <string>AppIcon</string>
  <key>CFBundleIdentifier</key>
  <string>io.github.odogono.TempestCollection</string>
  <key>CFBundleInfoDictionaryVersion</key>
  <string>6.0</string>
  <key>CFBundleName</key>
  <string>Tempest Collection</string>
  <key>CFBundlePackageType</key>
  <string>APPL</string>
  <key>CFBundleShortVersionString</key>
  <string>${APP_VERSION}</string>
  <key>CFBundleVersion</key>
  <string>${APP_VERSION}</string>
  <key>LSMinimumSystemVersion</key>
  <string>${DEPLOY_TARGET}</string>
  <key>NSHighResolutionCapable</key>
  <true/>
</dict>
</plist>
EOF
plutil -lint "$CONTENTS/Info.plist" >/dev/null

# 3. Generate AppIcon.icns from res/icon.png via sips + iconutil.
if [ ! -f "$ROOT/res/icon.png" ]; then
  echo "error: missing icon source $ROOT/res/icon.png" >&2
  exit 1
fi
ICON_TMP="$(mktemp -d "${TMPDIR:-/tmp}/tempest_icon.XXXXXX")"
trap 'rm -rf "$ICON_TMP"' EXIT
ICONSET="$ICON_TMP/AppIcon.iconset"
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
  sips -z "$sz" "$sz" "$ROOT/res/icon.png" --out "$ICONSET/$fname" >/dev/null
done
iconutil -c icns "$ICONSET" -o "$RES_DIR/AppIcon.icns"

# 4. Copy MAME core and recursively bundle + relocate libsndfile + transitive codec dylibs into Contents/Frameworks/.
if [ -n "$MAME_CORE" ]; then
  cp -L "$MAME_CORE" "$FW_DIR/tempest_libretro.dylib"
  chmod u+w "$FW_DIR/tempest_libretro.dylib"
  install_name_tool -id "@rpath/tempest_libretro.dylib" "$FW_DIR/tempest_libretro.dylib"
fi

if [ "$NO_LIBSNDFILE" = "0" ]; then
  python3 - "$SNDFILE_SRC" "$FW_DIR" <<'PY'
import os, shutil, subprocess, sys
from collections import deque

src_root = sys.argv[1]
fw_dir = sys.argv[2]

def is_system(dep: str) -> bool:
    return (
        dep.startswith("/usr/lib/")
        or dep.startswith("/System/Library/")
        or dep.startswith("@")
    )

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
    # Handle @loader_path / @rpath relative to Homebrew lib dir if present.
    base = os.path.basename(dep)
    cand = os.path.join(os.path.dirname(os.path.realpath(parent_src)), base)
    if os.path.exists(cand):
        return cand
    raise SystemExit(f"error: unable to resolve dylib dependency '{dep}' referenced by '{parent_src}'")

# Map bundle filename -> original source path
bundled = {}
queue = deque()
root_name = os.path.basename(src_root)
bundled[root_name] = src_root
queue.append((root_name, src_root))

while queue:
    name, src_path = queue.popleft()
    dst_path = os.path.join(fw_dir, name)
    if not os.path.exists(dst_path):
        shutil.copyfile(os.path.realpath(src_path), dst_path)
        os.chmod(dst_path, 0o755)
    for dep in list_deps(dst_path):
        if dep.startswith("/usr/lib/") or dep.startswith("/System/Library/"):
            continue
        dep_base = os.path.basename(dep)
        if dep_base == name:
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
        if dep.startswith("/usr/lib/") or dep.startswith("/System/Library/"):
            continue
        dep_base = os.path.basename(dep)
        if dep_base == name:
            continue
        target = f"@loader_path/{dep_base}"
        if dep != target:
            subprocess.check_call(["install_name_tool", "-change", dep, target, dst_path])

print(f"OK: bundled and relocated {len(bundled)} dylib(s) for libsndfile: {', '.join(sorted(bundled))}")
PY
fi

# 5. Art, sound stings, Steam art, licences, and macOS README in Contents/Resources/.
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
mkdir -p "$LIC_DIR/patches/mame-libretro"
[ -f "$ROOT/src/t3k_runtime/THIRD-PARTY.txt" ] && cp "$ROOT/src/t3k_runtime/THIRD-PARTY.txt" "$LIC_DIR/Tempest 3000 native attribution.txt"
[ -f "$ROOT/third_party/virtualjaguar/LICENSE" ] && cp "$ROOT/third_party/virtualjaguar/LICENSE" "$LIC_DIR/Virtual Jaguar (libretro) - LICENSE.txt"
[ -f "$ROOT/third_party/SDL/LICENSE.txt" ] && cp "$ROOT/third_party/SDL/LICENSE.txt" "$LIC_DIR/SDL 3 - LICENSE.txt"
[ -f "$ROOT/third_party/libsndfile/COPYING" ] && cp "$ROOT/third_party/libsndfile/COPYING" "$LIC_DIR/libsndfile - COPYING.txt"
[ -f "$ROOT/third_party/mame-libretro/COPYING" ] && cp "$ROOT/third_party/mame-libretro/COPYING" "$LIC_DIR/MAME (libretro) - COPYING.txt"
for p in "$ROOT/third_party/patches/mame-libretro"/*.patch; do
  [ -f "$p" ] && cp "$p" "$LIC_DIR/patches/mame-libretro/"
done

cat > "$LIC_DIR/SOURCE.txt" <<'EOF'
SOURCE
======

The complete source of this collection - our programs and every change made to the emulator cores - is in the
Tempest Collection GitHub repository:

  src/t3k_runtime/                native Tempest 3000 reconstruction and standalone NUZ / Vorbis readers
  src/                            the launcher and the game programs (t2k, t3k, t81, txk)
  third_party/virtualjaguar/      Virtual Jaguar (GPL-3), with our changes (LLAMASOFT-NOTES.txt)
  third_party/patches/            our changes to MAME (also in patches/ here), applied by tools/get_third_party.sh to:
                                    MAME (libretro) https://github.com/libretro/mame at 5f5a0774
  SDL 3.4.16 and libsndfile (LGPL-2.1, loaded dynamically at runtime) are used unmodified.
EOF

cat > "$RES_DIR/README.txt" <<'EOF'
TEMPEST COLLECTION (macOS Apple Silicon)
========================================

NO GAMES ARE INCLUDED: bring your own copies.

Where to put your game files:
  Option 1 (default): ~/Library/Application Support/TempestCollection/game/
  Option 2 (portable): a game/ folder right next to TempestCollection.app

Supported files:
  Tempest (1981 arcade)   tempest.zip             MAME romset (MAME 0.289+; merged set also enables Tempest Tubes)
  Tempest 2000 (Jaguar)   <name>.jag or .j64      cartridge image (file name must contain "Tempest")
  Tempest 3000 (Nuon)     <name>.iso, .mdf, .nuz  disc image (file name must contain "Tempest")
                                                  (the launcher offers to compress .iso/.mdf to .nuz on first start)

Settings, saves, and save states are stored in:
  ~/Library/Application Support/TempestCollection/userdata/

First launch (ad-hoc signed build):
  If macOS Gatekeeper warns about an unidentified developer, right-click TempestCollection.app -> Open
  (or run: xattr -dr com.apple.quarantine TempestCollection.app).

Controls:
  Esc / Back (View) opens each game's settings menu (where buttons can be remapped).
  F11 or Cmd+Ctrl+F toggles fullscreen.
EOF

# 6. Unconditional release safety check: refuse to ship any copyrighted game files, firmware, or user saves.
echo "== Running release safety audit"
python3 - "$APP_OUT" <<'PY'
import os, sys

app_root = os.path.abspath(sys.argv[1])
forbidden_exts = {
    ".jag", ".j64", ".rom", ".iso", ".mdf", ".mds", ".nuz", ".chd",
    ".pup", ".pkg", ".rif", ".zrif", ".state", ".eeprom", ".bak",
}
forbidden_names = {"tempest.zip", "eboot.bin"}
violations = []

for dirpath, _, filenames in os.walk(app_root):
    rel_dir = os.path.relpath(dirpath, app_root).replace("\\", "/").lower()
    for fn in filenames:
        rel = f"{rel_dir}/{fn}" if rel_dir != "." else fn
        low = fn.lower()
        _, ext = os.path.splitext(low)
        if (
            ext in forbidden_exts
            or low in forbidden_names
            or "/userdata/" in f"/{rel.lower()}"
            or "/system/vita3k/" in f"/{rel.lower()}"
        ):
            violations.append(rel)

if violations:
    print("error: forbidden game, firmware, or user files found in bundle:", file=sys.stderr)
    for v in violations:
        print(f"  NOT ALLOWED: {v}", file=sys.stderr)
    sys.exit(1)
print("OK: safety audit passed (0 forbidden game/firmware/save files)")
PY

# 7. Ad-hoc sign nested dylibs, helper executables, and the outer .app bundle.
echo "== Ad-hoc signing $APP_OUT"
for dylib in "$FW_DIR"/*.dylib; do
  [ -f "$dylib" ] && codesign --force --sign - "$dylib"
done
for helper in "$MACOS_DIR/t2k" "$MACOS_DIR/t3k" "$MACOS_DIR/t81"; do
  codesign --force --sign - "$helper"
done
codesign --deep --force --sign - "$APP_OUT"

# 8. Post-assembly verification: codesign, arm64 arch, and zero Homebrew/local linkage.
echo "== Verifying bundle signature and linkage"
codesign --verify --deep --strict "$APP_OUT"

for bin in "$MACOS_DIR"/* "$FW_DIR"/*.dylib; do
  [ -f "$bin" ] || continue
  if ! file "$bin" | grep -q "arm64"; then
    echo "error: $bin is missing arm64 slice: $(file "$bin")" >&2
    exit 1
  fi
  BAD_DEPS="$(otool -L "$bin" | tail -n +2 | awk '{print $1}' | grep -vE '^(/usr/lib/|/System/Library/|@rpath/|@loader_path/|@executable_path/)' || true)"
  if [ -n "$BAD_DEPS" ]; then
    echo "error: $bin links non-relocated external libraries:" >&2
    printf '%s\n' "$BAD_DEPS" >&2
    exit 1
  fi
done
echo "OK: verified codesign (--deep --strict), arm64 slices, and self-contained linkage"

BUNDLE_SIZE="$(du -sh "$APP_OUT" | awk '{print $1}')"
echo "OK: assembled $APP_OUT ($BUNDLE_SIZE)"

if [ "$MAKE_ZIP" = "1" ]; then
  ZIP_PATH="$(dirname "$APP_OUT")/TempestCollection-macos-arm64-$(date +%Y-%m-%d).zip"
  rm -f "$ZIP_PATH"
  ditto -c -k --sequesterRsrc --keepParent "$APP_OUT" "$ZIP_PATH"
  ZIP_SIZE="$(du -sh "$ZIP_PATH" | awk '{print $1}')"
  echo "OK: release zip $ZIP_PATH ($ZIP_SIZE)"
fi
