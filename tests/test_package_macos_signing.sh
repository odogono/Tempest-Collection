#!/usr/bin/env bash
# Offline tests for tools/package_macos.sh Developer ID signing, notarization,
# stapling, pre-flight checks, and atomic staging.
set -euo pipefail

if [ "$(uname -s)" != "Darwin" ] || [ "$(uname -m)" != "arm64" ]; then
  echo "SKIP: macOS arm64 only"
  exit 0
fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PKG="$ROOT/tools/package_macos.sh"
TMP_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/tempest-pkg-sign-test.XXXXXX")"
trap 'rm -rf "$TMP_ROOT"' EXIT

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

assert_contains() {
  local haystack="$1" needle="$2" desc="$3"
  if ! grep -Fq -- "$needle" <<< "$haystack"; then
    fail "$desc (expected to find: $needle)"
  fi
}

assert_not_contains() {
  local haystack="$1" needle="$2" desc="$3"
  if grep -Fq -- "$needle" <<< "$haystack"; then
    fail "$desc (unexpectedly found: $needle)"
  fi
}

# Build minimal real arm64 Mach-O stubs targeting macOS 13.3 so package_macos.sh
# exercises its full linkage, minos, signing, and packaging pipeline offline.
STUB_BUILD="$TMP_ROOT/build"
mkdir -p "$STUB_BUILD"
cat > "$TMP_ROOT/stub_main.c" <<'EOF'
#include <string.h>
int main(int argc, char **argv) {
  (void)argc; (void)argv;
  return 0;
}
EOF
cat > "$TMP_ROOT/stub_dylib.c" <<'EOF'
int tempest_stub_sym(void) { return 42; }
EOF

for bin in tempest t2k t3k t81 txk; do
  clang -arch arm64 -mmacosx-version-min=13.3 "$TMP_ROOT/stub_main.c" -o "$STUB_BUILD/$bin"
done
for lib in tempest_libretro.dylib vita3k_libretro.dylib libMoltenVK.dylib libsndfile.1.dylib; do
  clang -arch arm64 -mmacosx-version-min=13.3 -dynamiclib "$TMP_ROOT/stub_dylib.c" \
    -install_name "@rpath/$lib" -o "$STUB_BUILD/$lib"
done

COMMON_ENV=(
  BUILD_DIR="$STUB_BUILD"
  T81_CORE_PATH="$STUB_BUILD/tempest_libretro.dylib"
  TXK_CORE_PATH="$STUB_BUILD/vita3k_libretro.dylib"
  TXK_MOLTENVK_PATH="$STUB_BUILD/libMoltenVK.dylib"
  LIBSNDFILE_PATH="$STUB_BUILD/libsndfile.1.dylib"
)

# ---------------------------------------------------------------------------
# 1. Pre-flight failure checks (fail fast before building/staging)
# ---------------------------------------------------------------------------
echo "== Test 1: Pre-flight validation"
out=""
if out="$(env "${COMMON_ENV[@]}" CODESIGN_IDENTITY="-" bash "$PKG" --skip-build --notarize --out="$TMP_ROOT/pf1.app" 2>&1)"; then
  fail "expected --notarize with ad-hoc '-' to fail"
fi
assert_contains "$out" "cannot use ad-hoc '-'" "ad-hoc --notarize error message"

if out="$(env -u NOTARY_KEYCHAIN_PROFILE -u NOTARY_KEYCHAIN -u NOTARY_KEY_PATH -u NOTARY_KEY_ID -u NOTARY_ISSUER_ID \
  "${COMMON_ENV[@]}" CODESIGN_IDENTITY="Developer ID Application: Test (TEAMID)" \
  bash "$PKG" --skip-build --notarize --out="$TMP_ROOT/pf2.app" 2>&1)"; then
  fail "expected --notarize without credentials to fail"
fi
assert_contains "$out" "NOTARY_KEYCHAIN_PROFILE" "missing notary credentials error message"

if out="$(env -u NOTARY_KEYCHAIN_PROFILE -u NOTARY_KEYCHAIN -u NOTARY_KEY_ID -u NOTARY_ISSUER_ID \
  "${COMMON_ENV[@]}" CODESIGN_IDENTITY="Developer ID Application: Test (TEAMID)" \
  NOTARY_KEY_PATH="$TMP_ROOT/fake.p8" \
  bash "$PKG" --skip-build --notarize --out="$TMP_ROOT/pf3.app" 2>&1)"; then
  fail "expected partial ASC API key env vars to fail"
fi
assert_contains "$out" "NOTARY_KEY_ID" "partial ASC env error lists missing vars"

if out="$(env -u NOTARY_KEYCHAIN_PROFILE -u NOTARY_KEYCHAIN \
  "${COMMON_ENV[@]}" CODESIGN_IDENTITY="Developer ID Application: Test (TEAMID)" \
  NOTARY_KEY_PATH="$TMP_ROOT/does-not-exist.p8" NOTARY_KEY_ID="KEY123" NOTARY_ISSUER_ID="ISSUER-UUID" \
  bash "$PKG" --skip-build --notarize --out="$TMP_ROOT/pf4.app" 2>&1)"; then
  fail "expected missing NOTARY_KEY_PATH file to fail"
fi
assert_contains "$out" "NOTARY_KEY_PATH file does not exist" "missing .p8 file error"

if out="$(env -u NOTARY_KEYCHAIN -u NOTARY_KEY_PATH -u NOTARY_KEY_ID -u NOTARY_ISSUER_ID \
  BUILD_DIR="$TMP_ROOT/empty_build" \
  CODESIGN_IDENTITY="Developer ID Application: Test (TEAMID)" \
  NOTARY_KEYCHAIN_PROFILE="__tempest_nonexistent_profile_$$__" \
  bash "$PKG" --skip-build --notarize --out="$TMP_ROOT/pf5.app" 2>&1)"; then
  fail "expected nonexistent NOTARY_KEYCHAIN_PROFILE to fail during preflight"
fi
assert_contains "$out" "keychain profile '__tempest_nonexistent_profile_$$__' is missing or unavailable" "nonexistent keychain profile preflight error"

# ---------------------------------------------------------------------------
# 2. Real offline ad-hoc packaging (--skip-build --zip --dmg)
# ---------------------------------------------------------------------------
echo "== Test 2: Real offline ad-hoc packaging"
ADHOC_DIR="$TMP_ROOT/adhoc"
mkdir -p "$ADHOC_DIR"
env "${COMMON_ENV[@]}" CODESIGN_IDENTITY="-" \
  bash "$PKG" --skip-build --zip --dmg --out="$ADHOC_DIR/TempestCollection.app" >/dev/null
[ -d "$ADHOC_DIR/TempestCollection.app" ] || fail "ad-hoc .app missing"
compgen -G "$ADHOC_DIR/TempestCollection-macos-arm64-*.zip" >/dev/null || fail "ad-hoc .zip missing"
compgen -G "$ADHOC_DIR/TempestCollection-macos-arm64-*.dmg" >/dev/null || fail "ad-hoc .dmg missing"
codesign --verify --deep --strict "$ADHOC_DIR/TempestCollection.app"
ADHOC_README="$(cat "$ADHOC_DIR/TempestCollection.app/Contents/Resources/README.txt")"
assert_contains "$ADHOC_README" "First launch (ad-hoc signed build):" "ad-hoc README includes Gatekeeper note"

# ---------------------------------------------------------------------------
# Create PATH shims for codesign / xcrun / spctl to test Developer ID + notary flows offline
# ---------------------------------------------------------------------------
SHIM_DIR="$TMP_ROOT/shims"
mkdir -p "$SHIM_DIR"

cat > "$SHIM_DIR/codesign" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
echo "codesign $*" >> "$SHIM_LOG"

is_display=0
is_entitlements=0
is_verify=0
target=""
for arg in "$@"; do
  case "$arg" in
    -d) is_display=1 ;;
    --entitlements) is_entitlements=1 ;;
    --verify) is_verify=1 ;;
  esac
  target="$arg"
done

if [ "$is_verify" = "1" ]; then
  exit 0
fi

if [ "$is_display" = "1" ] && [ "$is_entitlements" = "1" ]; then
  if [ "$(basename "$target")" = "txk" ]; then
    cat <<'XML'
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict><key>com.apple.security.cs.allow-jit</key><true/></dict></plist>
XML
  fi
  exit 0
fi

if [ "$is_display" = "1" ]; then
  cat >&2 <<INFO
Executable=$target
CodeDirectory v=20500 size=512 flags=0x10000(runtime) hashes=8+5 location=embedded
Authority=${SHIM_AUTHORITY:-Developer ID Application: Test (TEAMID)}
Timestamp=Dec 4, 2026 at 12:00:00 PM
INFO
  exit 0
fi

exit 0
EOF
chmod +x "$SHIM_DIR/codesign"

cat > "$SHIM_DIR/xcrun" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
echo "xcrun $*" >> "$SHIM_LOG"
tool="${1:-}"
sub="${2:-}"
if [ "$tool" = "notarytool" ] && [ "$sub" = "history" ]; then
  if [ "${SHIM_HISTORY_RC:-0}" != "0" ]; then
    echo "Error: No Keychain password item found for profile" >&2
    exit "${SHIM_HISTORY_RC}"
  fi
  echo '{"submissionHistory":[]}'
  exit 0
fi
if [ "$tool" = "notarytool" ] && [ "$sub" = "submit" ]; then
  artifact="${3:-}"
  if [[ "$artifact" == *.dmg ]] && [ -n "${SHIM_DMG_NOTARY_STATUS:-}" ]; then
    status="$SHIM_DMG_NOTARY_STATUS"
    sub_id="${SHIM_DMG_NOTARY_ID:-sub-dmg-999}"
  else
    status="${SHIM_NOTARY_STATUS:-Accepted}"
    sub_id="${SHIM_NOTARY_ID:-sub-12345}"
  fi
  printf '{"status":"%s","id":"%s","message":"Processing complete"}\n' "$status" "$sub_id"
  if [ "${SHIM_NOTARY_RC:-0}" != "0" ]; then
    exit "${SHIM_NOTARY_RC}"
  fi
  exit 0
fi
if [ "$tool" = "notarytool" ] && [ "$sub" = "log" ]; then
  echo '{"logFormatVersion":1,"issues":[{"severity":"Error","message":"Mock notary rejection detail"}]}'
  exit 0
fi
if [ "$tool" = "stapler" ]; then
  exit 0
fi
exec /usr/bin/xcrun "$@"
EOF
chmod +x "$SHIM_DIR/xcrun"

cat > "$SHIM_DIR/spctl" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
echo "spctl $*" >> "$SHIM_LOG"
exit 0
EOF
chmod +x "$SHIM_DIR/spctl"

# ---------------------------------------------------------------------------
# 3. Shimmed Developer ID + --notarize --zip --dmg (keychain profile + keychain)
# ---------------------------------------------------------------------------
echo "== Test 3: Shimmed Developer ID + --notarize --zip --dmg (keychain profile)"
NOTARY_DIR="$TMP_ROOT/notary_kc"
mkdir -p "$NOTARY_DIR"
FAKE_KEYCHAIN="$TMP_ROOT/ci.keychain-db"
: > "$FAKE_KEYCHAIN"
TRACE3="$TMP_ROOT/trace3.log"
: > "$TRACE3"
PATH="$SHIM_DIR:$PATH" \
  SHIM_LOG="$TRACE3" \
  env "${COMMON_ENV[@]}" \
  CODESIGN_IDENTITY="Developer ID Application: Test (TEAMID)" \
  NOTARY_KEYCHAIN_PROFILE="TempestProfile" \
  NOTARY_KEYCHAIN="$FAKE_KEYCHAIN" \
  bash "$PKG" --skip-build --zip --dmg --notarize --out="$NOTARY_DIR/TempestCollection.app" >/dev/null

TRACE3_TXT="$(cat "$TRACE3")"
assert_contains "$TRACE3_TXT" "codesign --force --sign Developer ID Application: Test (TEAMID) --options runtime --timestamp" "non-adhoc signing adds --options runtime --timestamp"
assert_contains "$TRACE3_TXT" "xcrun notarytool history --keychain-profile TempestProfile --keychain $FAKE_KEYCHAIN" "preflight checks keychain profile via notarytool history"
assert_contains "$TRACE3_TXT" "xcrun notarytool submit" "notarytool submit invoked"
assert_contains "$TRACE3_TXT" "--keychain-profile TempestProfile --keychain $FAKE_KEYCHAIN --wait --output-format json" "keychain profile + custom keychain passed"
assert_contains "$TRACE3_TXT" "xcrun stapler staple" "stapler staple invoked"
assert_contains "$TRACE3_TXT" "xcrun stapler validate" "stapler validate invoked"
assert_contains "$TRACE3_TXT" "spctl --assess --type execute --verbose=4" "spctl assess executed for .app"
assert_contains "$TRACE3_TXT" "spctl --assess --type open --context context:primary-signature --verbose=4" "spctl assess executed for .dmg"

# Verify inside-out signing order and two-stage notarization order via python3.
python3 - "$TRACE3" <<'PY'
import sys
lines = [l.strip() for l in open(sys.argv[1], encoding="utf-8") if l.strip()]

def first_idx(substr):
    for i, l in enumerate(lines):
        if substr in l:
            return i
    raise AssertionError(f"missing trace entry containing: {substr}")

# Inside-out order: dylibs -> helpers -> txk -> outer .app
idx_dylib = first_idx("tempest_libretro.dylib")
idx_t2k = first_idx("Contents/MacOS/t2k")
idx_txk = first_idx("--entitlements")
idx_app_sign = first_idx("codesign --force --sign Developer ID Application: Test (TEAMID) --options runtime --timestamp ")
# Find the outer .app sign line specifically (ends with TempestCollection.app)
idx_outer = next(i for i, l in enumerate(lines) if l.startswith("codesign --force ") and l.endswith("TempestCollection.app"))
assert idx_dylib < idx_t2k < idx_txk < idx_outer, f"signing order wrong: {idx_dylib}, {idx_t2k}, {idx_txk}, {idx_outer}"

# Two-stage notarization: app submit -> app staple -> app spctl -> dmg sign -> dmg submit -> dmg staple -> dmg spctl
idx_app_sub = first_idx("notary-app.zip")
idx_app_staple = next(i for i, l in enumerate(lines) if l.startswith("xcrun stapler staple ") and l.endswith("TempestCollection.app"))
idx_app_spctl = first_idx("spctl --assess --type execute")
idx_dmg_sign = next(i for i, l in enumerate(lines) if l.startswith("codesign --force ") and l.endswith("out.dmg"))
idx_dmg_sub = next(i for i, l in enumerate(lines) if l.startswith("xcrun notarytool submit ") and "out.dmg" in l)
idx_dmg_staple = next(i for i, l in enumerate(lines) if l.startswith("xcrun stapler staple ") and l.endswith("out.dmg"))
idx_dmg_spctl = first_idx("spctl --assess --type open --context context:primary-signature")
assert idx_outer < idx_app_sub < idx_app_staple < idx_app_spctl < idx_dmg_sign < idx_dmg_sub < idx_dmg_staple < idx_dmg_spctl, (
    f"two-stage order wrong: {idx_outer}, {idx_app_sub}, {idx_app_staple}, {idx_app_spctl}, {idx_dmg_sign}, {idx_dmg_sub}, {idx_dmg_staple}, {idx_dmg_spctl}"
)

# Ensure only txk received --entitlements
ent_lines = [l for l in lines if l.startswith("codesign --force ") and "--entitlements" in l]
assert len(ent_lines) == 1 and ent_lines[0].endswith("/txk"), f"unexpected --entitlements calls: {ent_lines}"
PY

NOTARY_README="$(cat "$NOTARY_DIR/TempestCollection.app/Contents/Resources/README.txt")"
assert_not_contains "$NOTARY_README" "First launch (ad-hoc signed build):" "notarized README omits ad-hoc Gatekeeper warning"

# ---------------------------------------------------------------------------
# 4. Shimmed ASC API key authentication
# ---------------------------------------------------------------------------
echo "== Test 4: Shimmed ASC API key authentication"
ASC_DIR="$TMP_ROOT/notary_asc"
mkdir -p "$ASC_DIR"
FAKE_P8="$TMP_ROOT/AuthKey_TEST.p8"
echo "-----BEGIN PRIVATE KEY-----" > "$FAKE_P8"
TRACE4="$TMP_ROOT/trace4.log"
: > "$TRACE4"
PATH="$SHIM_DIR:$PATH" \
  SHIM_LOG="$TRACE4" \
  env -u NOTARY_KEYCHAIN_PROFILE -u NOTARY_KEYCHAIN \
  "${COMMON_ENV[@]}" \
  CODESIGN_IDENTITY="Developer ID Application: Test (TEAMID)" \
  NOTARY_KEY_PATH="$FAKE_P8" \
  NOTARY_KEY_ID="KEY12345" \
  NOTARY_ISSUER_ID="00000000-0000-0000-0000-000000000000" \
  bash "$PKG" --skip-build --notarize --out="$ASC_DIR/TempestCollection.app" >/dev/null

TRACE4_TXT="$(cat "$TRACE4")"
assert_contains "$TRACE4_TXT" "--key $FAKE_P8 --key-id KEY12345 --issuer 00000000-0000-0000-0000-000000000000 --wait --output-format json" "ASC API key args passed"

# ---------------------------------------------------------------------------
# 5. Non-Developer-ID authority fails fast before notarytool upload
# ---------------------------------------------------------------------------
echo "== Test 5: Non-Developer-ID authority fails fast"
BADAUTH_APP="$TMP_ROOT/badauth/TempestCollection.app"
mkdir -p "$BADAUTH_APP/Contents"
echo "SENTINEL_KEEP" > "$BADAUTH_APP/Contents/Info.plist"
TRACE5="$TMP_ROOT/trace5.log"
: > "$TRACE5"
if out="$(PATH="$SHIM_DIR:$PATH" \
  SHIM_LOG="$TRACE5" \
  SHIM_AUTHORITY="Apple Development: Someone (TEAMID)" \
  env "${COMMON_ENV[@]}" \
  CODESIGN_IDENTITY="Apple Development: Someone (TEAMID)" \
  NOTARY_KEYCHAIN_PROFILE="TempestProfile" \
  bash "$PKG" --skip-build --notarize --out="$BADAUTH_APP" 2>&1)"; then
  fail "expected non-Developer-ID authority to fail under --notarize"
fi
assert_contains "$out" "Developer ID Application" "authority mismatch error message"
assert_not_contains "$(cat "$TRACE5")" "notarytool submit" "must not upload to notarytool when authority is wrong"
assert_contains "$(cat "$BADAUTH_APP/Contents/Info.plist")" "SENTINEL_KEEP" "existing APP_OUT preserved on authority failure"

# ---------------------------------------------------------------------------
# 6. Notary rejection fetches notarytool log and preserves existing APP_OUT
# ---------------------------------------------------------------------------
echo "== Test 6: Notary rejection log fetch and atomic staging preservation"
REJ_APP="$TMP_ROOT/rej/TempestCollection.app"
mkdir -p "$REJ_APP/Contents"
echo "SENTINEL_EXISTING_GOOD" > "$REJ_APP/Contents/Info.plist"
TRACE6="$TMP_ROOT/trace6.log"
: > "$TRACE6"
if out="$(PATH="$SHIM_DIR:$PATH" \
  SHIM_LOG="$TRACE6" \
  SHIM_NOTARY_STATUS="Invalid" \
  SHIM_NOTARY_ID="sub-bad-999" \
  env "${COMMON_ENV[@]}" \
  CODESIGN_IDENTITY="Developer ID Application: Test (TEAMID)" \
  NOTARY_KEYCHAIN_PROFILE="TempestProfile" \
  bash "$PKG" --skip-build --notarize --out="$REJ_APP" 2>&1)"; then
  fail "expected Invalid notarization status to fail"
fi
assert_contains "$out" "Mock notary rejection detail" "notarytool log output printed on rejection"
assert_contains "$(cat "$TRACE6")" "xcrun notarytool log sub-bad-999 --keychain-profile TempestProfile" "notarytool log called with submission ID"
assert_contains "$(cat "$REJ_APP/Contents/Info.plist")" "SENTINEL_EXISTING_GOOD" "existing APP_OUT preserved when notarization fails"

# ---------------------------------------------------------------------------
# 7. App accepted, DMG rejected preserves pre-existing .app, .zip, and .dmg
# ---------------------------------------------------------------------------
echo "== Test 7: DMG notarization rejection preserves previous .app, .zip, and .dmg"
DMG_REJ_DIR="$TMP_ROOT/dmg_rej"
DMG_REJ_APP="$DMG_REJ_DIR/TempestCollection.app"
TODAY="$(date +%Y-%m-%d)"
DMG_REJ_ZIP="$DMG_REJ_DIR/TempestCollection-macos-arm64-${TODAY}.zip"
DMG_REJ_DMG="$DMG_REJ_DIR/TempestCollection-macos-arm64-${TODAY}.dmg"
mkdir -p "$DMG_REJ_APP/Contents"
echo "SENTINEL_PREV_APP" > "$DMG_REJ_APP/Contents/Info.plist"
echo "SENTINEL_PREV_ZIP" > "$DMG_REJ_ZIP"
echo "SENTINEL_PREV_DMG" > "$DMG_REJ_DMG"
TRACE7="$TMP_ROOT/trace7.log"
: > "$TRACE7"
if out="$(PATH="$SHIM_DIR:$PATH" \
  SHIM_LOG="$TRACE7" \
  SHIM_NOTARY_STATUS="Accepted" \
  SHIM_NOTARY_ID="sub-app-ok-1" \
  SHIM_DMG_NOTARY_STATUS="Invalid" \
  SHIM_DMG_NOTARY_ID="sub-dmg-bad-2" \
  env "${COMMON_ENV[@]}" \
  CODESIGN_IDENTITY="Developer ID Application: Test (TEAMID)" \
  NOTARY_KEYCHAIN_PROFILE="TempestProfile" \
  bash "$PKG" --skip-build --zip --dmg --notarize --out="$DMG_REJ_APP" 2>&1)"; then
  fail "expected DMG Invalid notarization status to fail"
fi
assert_contains "$out" "Mock notary rejection detail" "DMG rejection fetches notarytool log"
assert_contains "$(cat "$TRACE7")" "xcrun notarytool log sub-dmg-bad-2 --keychain-profile TempestProfile" "notarytool log called with DMG submission ID"
assert_contains "$(cat "$DMG_REJ_APP/Contents/Info.plist")" "SENTINEL_PREV_APP" "previous .app preserved when DMG notarization fails"
assert_contains "$(cat "$DMG_REJ_ZIP")" "SENTINEL_PREV_ZIP" "previous .zip preserved when DMG notarization fails"
assert_contains "$(cat "$DMG_REJ_DMG")" "SENTINEL_PREV_DMG" "previous .dmg preserved when DMG notarization fails"

# ---------------------------------------------------------------------------
# 8. TEMPEST_MACOS_CACHE auto-discovers prebuilt dylibs across worktrees
# ---------------------------------------------------------------------------
echo "== Test 8: TEMPEST_MACOS_CACHE auto-discovery"
CACHE_BUILD="$TMP_ROOT/cache_build"
CACHE_DIR="$TMP_ROOT/macos_cache"
mkdir -p "$CACHE_BUILD" "$CACHE_DIR"
for bin in tempest t2k t3k t81 txk; do
  cp "$STUB_BUILD/$bin" "$CACHE_BUILD/$bin"
done
for lib in tempest_libretro.dylib vita3k_libretro.dylib libMoltenVK.dylib libsndfile.1.dylib; do
  cp "$STUB_BUILD/$lib" "$CACHE_DIR/$lib"
done
CACHE_APP="$TMP_ROOT/cached.app"
out="$(env -u T81_CORE_PATH -u TXK_CORE_PATH -u TXK_MOLTENVK_PATH -u LIBSNDFILE_PATH \
  BUILD_DIR="$CACHE_BUILD" \
  MAME_SRC_DIR="$TMP_ROOT/nonexistent_mame" \
  VITA3K_SRC_DIR="$TMP_ROOT/nonexistent_vita3k" \
  VITA3K_BUILD_DIR="$TMP_ROOT/nonexistent_vita3k_build" \
  LIBSNDFILE_BUILD_DIR="$TMP_ROOT/nonexistent_libsndfile" \
  TEMPEST_MACOS_CACHE="$CACHE_DIR" \
  bash "$PKG" --skip-build --out="$CACHE_APP" 2>&1)"
assert_contains "$out" "Using cached MAME Tempest core:" "MAME core discovered from TEMPEST_MACOS_CACHE"
assert_contains "$out" "Using cached Vita3K core:" "Vita3K core discovered from TEMPEST_MACOS_CACHE"
assert_contains "$out" "Using cached MoltenVK:" "MoltenVK discovered from TEMPEST_MACOS_CACHE"
assert_contains "$out" "Using cached libsndfile:" "libsndfile discovered from TEMPEST_MACOS_CACHE"
for lib in tempest_libretro.dylib vita3k_libretro.dylib libMoltenVK.dylib libsndfile.1.dylib; do
  [ -f "$CACHE_APP/Contents/Frameworks/$lib" ] || fail "expected cached $lib bundled in Contents/Frameworks/"
done

# Verify local build outputs beat TEMPEST_MACOS_CACHE.
LOCAL_MAME="$TMP_ROOT/local_mame"
LOCAL_SNDFILE="$TMP_ROOT/local_libsndfile"
mkdir -p "$LOCAL_MAME" "$LOCAL_SNDFILE"
cp "$STUB_BUILD/tempest_libretro.dylib" "$LOCAL_MAME/tempest_libretro.dylib"
cp "$STUB_BUILD/libsndfile.1.dylib" "$LOCAL_SNDFILE/libsndfile.1.dylib"
LOCAL_PREF_APP="$TMP_ROOT/local_pref.app"
out="$(env -u T81_CORE_PATH -u TXK_CORE_PATH -u TXK_MOLTENVK_PATH -u LIBSNDFILE_PATH \
  BUILD_DIR="$CACHE_BUILD" \
  MAME_SRC_DIR="$LOCAL_MAME" \
  VITA3K_SRC_DIR="$TMP_ROOT/nonexistent_vita3k" \
  VITA3K_BUILD_DIR="$TMP_ROOT/nonexistent_vita3k_build" \
  LIBSNDFILE_BUILD_DIR="$LOCAL_SNDFILE" \
  TEMPEST_MACOS_CACHE="$CACHE_DIR" \
  bash "$PKG" --skip-build --out="$LOCAL_PREF_APP" 2>&1)"
assert_not_contains "$out" "Using cached MAME Tempest core:" "local MAME core beats TEMPEST_MACOS_CACHE"
assert_not_contains "$out" "Using cached libsndfile:" "local libsndfile beats TEMPEST_MACOS_CACHE"
assert_contains "$out" "Using cached Vita3K core:" "Vita3K pair still falls back to TEMPEST_MACOS_CACHE"

# ---------------------------------------------------------------------------
# 9. --out accepts space-separated and relative paths
# ---------------------------------------------------------------------------
echo "== Test 9: --out space-separated and relative path handling"
REL_WORK="$TMP_ROOT/rel_work"
mkdir -p "$REL_WORK"
(
  cd "$REL_WORK"
  env "${COMMON_ENV[@]}" bash "$PKG" --skip-build --out "sub/RelTest.app" >/dev/null
)
[ -f "$REL_WORK/sub/RelTest.app/Contents/Info.plist" ] || fail "expected relative --out sub/RelTest.app to be packaged"
if out="$(env "${COMMON_ENV[@]}" bash "$PKG" --skip-build --out 2>&1)"; then
  fail "expected bare --out without value to fail"
fi
assert_contains "$out" "--out requires a destination path" "bare --out error message"

echo "PASS: all macOS packaging signing and notarization tests passed"
