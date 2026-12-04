#!/usr/bin/env bash
# Builds a self-contained macOS arm64 libsndfile.1.dylib (LGPL-2.1, unmodified 1.2.2)
# with statically linked Xiph codecs (libogg, libvorbis, libFLAC, libopus) for Tempest 3000's
# .nuz Ogg Vorbis disc compression, targeting MACOSX_DEPLOYMENT_TARGET (default: 13.3) with
# zero Homebrew runtime dependencies.
#
# Output:
#   build_libsndfile/libsndfile.1.dylib
#
# Usage:
#   bash tools/build_libsndfile_macos.sh [--clean]
#
# Environment overrides:
#   LIBSNDFILE_BUILD_DIR      Build directory (default: $ROOT/build_libsndfile)
#   MACOSX_DEPLOYMENT_TARGET  macOS minimum deployment target (default: 13.3)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${LIBSNDFILE_BUILD_DIR:-$ROOT/build_libsndfile}"
DEPLOY_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.3}"

if [ "$(uname -s)" != "Darwin" ]; then
  echo "error: tools/build_libsndfile_macos.sh is for macOS" >&2
  exit 1
fi

ARCH="${MACOS_ARCH:-$(uname -m)}"
if [ "$ARCH" != "arm64" ]; then
  echo "error: macOS build currently targets Apple Silicon (arm64), got: $ARCH" >&2
  exit 1
fi

CLEAN=0
for arg in "$@"; do
  case "$arg" in
    --clean) CLEAN=1 ;;
    *)
      echo "error: unknown option: $arg" >&2
      echo "Usage: bash tools/build_libsndfile_macos.sh [--clean]" >&2
      exit 1
      ;;
  esac
done

OGG_VER="1.3.5"
OGG_URL="https://downloads.xiph.org/releases/ogg/libogg-${OGG_VER}.tar.xz"
OGG_SHA256="c4d91be36fc8e54deae7575241e03f4211eb102afb3fc0775fbbc1b740016705"

VORBIS_VER="1.3.7"
VORBIS_URL="https://downloads.xiph.org/releases/vorbis/libvorbis-${VORBIS_VER}.tar.xz"
VORBIS_SHA256="b33cc4934322bcbf6efcbacf49e3ca01aadbea4114ec9589d1b1e9d20f72954b"

FLAC_VER="1.4.3"
FLAC_URL="https://downloads.xiph.org/releases/flac/flac-${FLAC_VER}.tar.xz"
FLAC_SHA256="6c58e69cd22348f441b861092b825e591d0b822e106de6eb0ee4d05d27205b70"

OPUS_VER="1.5.2"
OPUS_URL="https://downloads.xiph.org/releases/opus/opus-${OPUS_VER}.tar.gz"
OPUS_SHA256="65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1"

SNDFILE_VER="1.2.2"
SNDFILE_URL="https://github.com/libsndfile/libsndfile/releases/download/${SNDFILE_VER}/libsndfile-${SNDFILE_VER}.tar.xz"
SNDFILE_SHA256="3799ca9924d3125038880367bf1468e53a1b7e3686a934f098b7e1d286cdb80e"

if [ "$CLEAN" = "1" ]; then
  rm -rf "$OUT/src" "$OUT/build-ogg" "$OUT/build-vorbis" "$OUT/build-flac" "$OUT/build-opus" "$OUT/build-sndfile" "$OUT/stage" "$OUT/libsndfile.1.dylib"
fi

DL_DIR="$OUT/downloads"
SRC_DIR="$OUT/src"
STAGE_DIR="$OUT/stage"
mkdir -p "$DL_DIR" "$SRC_DIR" "$STAGE_DIR"

fetch_verified() {
  local name="$1" url="$2" expected="$3"
  local dest="$DL_DIR/$name"
  if [ -f "$dest" ]; then
    local got
    got="$(shasum -a 256 "$dest" | awk '{print $1}')"
    if [ "$got" = "$expected" ]; then
      return 0
    fi
    echo "warning: checksum mismatch on cached $dest; re-downloading" >&2
    rm -f "$dest"
  fi
  echo "== Downloading $name"
  curl -fsSL "$url" -o "$dest"
  local got
  got="$(shasum -a 256 "$dest" | awk '{print $1}')"
  if [ "$got" != "$expected" ]; then
    rm -f "$dest"
    echo "error: SHA-256 mismatch for $name (got $got, expected $expected)" >&2
    exit 1
  fi
}

fetch_verified "libogg-${OGG_VER}.tar.xz" "$OGG_URL" "$OGG_SHA256"
fetch_verified "libvorbis-${VORBIS_VER}.tar.xz" "$VORBIS_URL" "$VORBIS_SHA256"
fetch_verified "flac-${FLAC_VER}.tar.xz" "$FLAC_URL" "$FLAC_SHA256"
fetch_verified "opus-${OPUS_VER}.tar.gz" "$OPUS_URL" "$OPUS_SHA256"
fetch_verified "libsndfile-${SNDFILE_VER}.tar.xz" "$SNDFILE_URL" "$SNDFILE_SHA256"

[ -d "$SRC_DIR/libogg-${OGG_VER}" ] || tar -xJf "$DL_DIR/libogg-${OGG_VER}.tar.xz" -C "$SRC_DIR"
[ -d "$SRC_DIR/libvorbis-${VORBIS_VER}" ] || tar -xJf "$DL_DIR/libvorbis-${VORBIS_VER}.tar.xz" -C "$SRC_DIR"
[ -d "$SRC_DIR/flac-${FLAC_VER}" ] || tar -xJf "$DL_DIR/flac-${FLAC_VER}.tar.xz" -C "$SRC_DIR"
[ -d "$SRC_DIR/opus-${OPUS_VER}" ] || tar -xzf "$DL_DIR/opus-${OPUS_VER}.tar.gz" -C "$SRC_DIR"
[ -d "$SRC_DIR/libsndfile-${SNDFILE_VER}" ] || tar -xJf "$DL_DIR/libsndfile-${SNDFILE_VER}.tar.xz" -C "$SRC_DIR"

export MACOSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET"
export CMAKE_POLICY_VERSION_MINIMUM=3.5
# Prevent pkg-config from picking up Homebrew .pc files / include paths during codec discovery.
export PKG_CONFIG_LIBDIR=""
export PKG_CONFIG_PATH=""
CC_BIN="${CC:-$(xcrun --find clang)}"
CXX_BIN="${CXX:-$(xcrun --find clang++)}"
JOBS="$(sysctl -n hw.ncpu)"

COMMON_CMAKE=(
  -G Ninja
  -DCMAKE_BUILD_TYPE=Release
  -DCMAKE_C_COMPILER="$CC_BIN"
  -DCMAKE_CXX_COMPILER="$CXX_BIN"
  -DCMAKE_OSX_ARCHITECTURES=arm64
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET"
  -DCMAKE_INSTALL_PREFIX="$STAGE_DIR"
  -DCMAKE_PREFIX_PATH="$STAGE_DIR"
  -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local"
)

echo "== Building static libogg ${OGG_VER} (arm64, macOS >= ${DEPLOY_TARGET})"
cmake -S "$SRC_DIR/libogg-${OGG_VER}" -B "$OUT/build-ogg" \
  "${COMMON_CMAKE[@]}" \
  -DBUILD_SHARED_LIBS=OFF \
  -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DINSTALL_DOCS=OFF \
  -DINSTALL_PKG_CONFIG_MODULE=OFF \
  -DINSTALL_CMAKE_PACKAGE_MODULE=ON
cmake --build "$OUT/build-ogg" -j "$JOBS"
cmake --install "$OUT/build-ogg"

echo "== Building static libvorbis ${VORBIS_VER} (arm64, macOS >= ${DEPLOY_TARGET})"
cmake -S "$SRC_DIR/libvorbis-${VORBIS_VER}" -B "$OUT/build-vorbis" \
  "${COMMON_CMAKE[@]}" \
  -DBUILD_SHARED_LIBS=OFF \
  -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DBUILD_TESTING=OFF
cmake --build "$OUT/build-vorbis" -j "$JOBS"
cmake --install "$OUT/build-vorbis"

echo "== Building static FLAC ${FLAC_VER} (arm64, macOS >= ${DEPLOY_TARGET})"
cmake -S "$SRC_DIR/flac-${FLAC_VER}" -B "$OUT/build-flac" \
  "${COMMON_CMAKE[@]}" \
  -DBUILD_SHARED_LIBS=OFF \
  -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DBUILD_CXXLIBS=OFF \
  -DBUILD_PROGRAMS=OFF \
  -DBUILD_EXAMPLES=OFF \
  -DBUILD_TESTING=OFF \
  -DBUILD_DOCS=OFF \
  -DINSTALL_MANPAGES=OFF \
  -DINSTALL_PKGCONFIG_MODULES=OFF
cmake --build "$OUT/build-flac" -j "$JOBS"
cmake --install "$OUT/build-flac"

echo "== Building static Opus ${OPUS_VER} (arm64, macOS >= ${DEPLOY_TARGET})"
cmake -S "$SRC_DIR/opus-${OPUS_VER}" -B "$OUT/build-opus" \
  "${COMMON_CMAKE[@]}" \
  -DBUILD_SHARED_LIBS=OFF \
  -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DOPUS_BUILD_TESTING=OFF \
  -DOPUS_BUILD_PROGRAMS=OFF \
  -DOPUS_INSTALL_PKG_CONFIG_MODULE=OFF
cmake --build "$OUT/build-opus" -j "$JOBS"
cmake --install "$OUT/build-opus"

echo "== Building self-contained libsndfile ${SNDFILE_VER} (arm64, macOS >= ${DEPLOY_TARGET})"
rm -rf "$OUT/build-sndfile"
cmake -S "$SRC_DIR/libsndfile-${SNDFILE_VER}" -B "$OUT/build-sndfile" \
  "${COMMON_CMAKE[@]}" \
  -DBUILD_SHARED_LIBS=ON \
  -DENABLE_EXTERNAL_LIBS=ON \
  -DENABLE_MPEG=OFF \
  -DBUILD_PROGRAMS=OFF \
  -DBUILD_EXAMPLES=OFF \
  -DBUILD_TESTING=OFF \
  -DINSTALL_MANPAGES=OFF \
  -DINSTALL_PKGCONFIG_MODULE=OFF \
  -DCMAKE_DISABLE_FIND_PACKAGE_Speex=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_ALSA=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_SQLite3=ON
cmake --build "$OUT/build-sndfile" -j "$JOBS"
if ! grep -q '^ENABLE_EXTERNAL_LIBS:BOOL=ON$' "$OUT/build-sndfile/CMakeCache.txt"; then
  echo "error: libsndfile configured with ENABLE_EXTERNAL_LIBS=OFF (Ogg/Vorbis codecs missing)" >&2
  exit 1
fi
rm -f "$STAGE_DIR/lib"/libsndfile.*
cmake --install "$OUT/build-sndfile"

BUILT_DYLIB="$(find "$STAGE_DIR/lib" -maxdepth 1 -name 'libsndfile.*.dylib' ! -type l | head -n 1)"
if [ -z "$BUILT_DYLIB" ] || [ ! -f "$BUILT_DYLIB" ]; then
  echo "error: expected libsndfile shared library not found under $STAGE_DIR/lib" >&2
  exit 1
fi

FINAL_DYLIB="$OUT/libsndfile.1.dylib"
cp -f "$BUILT_DYLIB" "$FINAL_DYLIB"
chmod 755 "$FINAL_DYLIB"
install_name_tool -id "@rpath/libsndfile.1.dylib" "$FINAL_DYLIB"

# Verify arm64 slice, zero non-system dependencies, required symbols, and minos <= DEPLOY_TARGET.
if ! file "$FINAL_DYLIB" | grep -q "arm64"; then
  echo "error: $FINAL_DYLIB is not arm64: $(file "$FINAL_DYLIB")" >&2
  exit 1
fi

BAD_DEPS="$(otool -L "$FINAL_DYLIB" | tail -n +2 | awk '{print $1}' | grep -vE '^(@rpath/libsndfile\.1\.dylib|/usr/lib/|/System/Library/)' || true)"
if [ -n "$BAD_DEPS" ]; then
  echo "error: $FINAL_DYLIB has non-system dependencies:" >&2
  echo "$BAD_DEPS" >&2
  exit 1
fi

SYMS="$(nm -gU "$FINAL_DYLIB")"
for sym in _sf_open _sf_open_virtual _sf_writef_short _sf_command _sf_close; do
  if ! grep -q " $sym\$" <<< "$SYMS"; then
    echo "error: $FINAL_DYLIB missing required symbol $sym" >&2
    exit 1
  fi
done

python3 - "$FINAL_DYLIB" "$DEPLOY_TARGET" <<'PY'
import ctypes, math, os, re, subprocess, sys, tempfile

path, target = sys.argv[1], sys.argv[2]
def parse_ver(s):
    p = [int(x) for x in s.split(".") if x.isdigit()]
    while len(p) < 2: p.append(0)
    return tuple(p[:3])
out = subprocess.check_output(["otool", "-l", path], text=True)
m = re.search(r"cmd LC_BUILD_VERSION.*?minos\s+([0-9]+(?:\.[0-9]+)*)", out, re.S)
if not m:
    raise SystemExit(f"error: unable to read LC_BUILD_VERSION minos from {path}")
minos = m.group(1)
if parse_ver(minos) > parse_ver(target):
    raise SystemExit(f"error: {path} minos {minos} > MACOSX_DEPLOYMENT_TARGET {target}")

# Smoke-test Ogg Vorbis encoding (used by Tempest 3000 .nuz compression) so missing codecs fail at build time.
class SF_INFO(ctypes.Structure):
    _fields_ = [
        ("frames", ctypes.c_int64), ("samplerate", ctypes.c_int), ("channels", ctypes.c_int),
        ("format", ctypes.c_int), ("sections", ctypes.c_int), ("seekable", ctypes.c_int),
    ]

lib = ctypes.CDLL(path)
lib.sf_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(SF_INFO)]
lib.sf_open.restype = ctypes.c_void_p
lib.sf_writef_short.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int16), ctypes.c_int64]
lib.sf_writef_short.restype = ctypes.c_int64
lib.sf_close.argtypes = [ctypes.c_void_p]
lib.sf_close.restype = ctypes.c_int

fd, ogg_path = tempfile.mkstemp(suffix=".ogg")
os.close(fd)
try:
    info = SF_INFO(0, 44100, 2, 0x200000 | 0x0060, 0, 0)  # SF_FORMAT_OGG | SF_FORMAT_VORBIS
    sf = lib.sf_open(ogg_path.encode(), 0x20, ctypes.byref(info))  # SFM_WRITE
    if not sf:
        raise SystemExit(f"error: {path} failed to open Ogg Vorbis encoder (SF_FORMAT_OGG | SF_FORMAT_VORBIS)")
    frames = 2205
    buf = (ctypes.c_int16 * (frames * 2))()
    for i in range(frames):
        v = int(12000 * math.sin(2 * math.pi * 440.0 * i / 44100.0))
        buf[2 * i] = v
        buf[2 * i + 1] = v
    written = lib.sf_writef_short(sf, buf, frames)
    rc = lib.sf_close(sf)
    data = open(ogg_path, "rb").read()
    if written != frames or rc != 0 or data[:4] != b"OggS" or len(data) < 200:
        raise SystemExit(f"error: {path} Ogg Vorbis encode smoke test failed (written={written}, rc={rc}, bytes={len(data)})")
finally:
    if os.path.exists(ogg_path):
        os.remove(ogg_path)

print(f"OK: built self-contained {path} (arm64, minos {minos}, zero external dylib deps, Ogg Vorbis encode verified)")
PY
