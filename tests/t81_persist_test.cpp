// t81_persist_test.cpp - unit tests for Tempest 1981 MAME Save State persistence, ROM CRC checks, path resolution, and spinner math.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "t81_persist.h"

namespace fs = std::filesystem;

namespace {

void Require(bool cond, const char* what) {
  if (!cond) {
    std::fprintf(stderr, "t81_persist_test: FAILED: %s\n", what);
    std::exit(1);
  }
}

// Writes a minimal ZIP archive containing central-directory entries with the requested CRC32s.
void WriteSyntheticZip(const fs::path& path, const std::vector<uint32_t>& crcs) {
  std::vector<uint8_t> buf;
  auto push16 = [&](uint16_t v) {
    buf.push_back(uint8_t(v & 0xFF));
    buf.push_back(uint8_t((v >> 8) & 0xFF));
  };
  auto push32 = [&](uint32_t v) {
    push16(uint16_t(v & 0xFFFF));
    push16(uint16_t((v >> 16) & 0xFFFF));
  };
  const uint32_t cd_offset = uint32_t(buf.size());
  for (size_t i = 0; i < crcs.size(); ++i) {
    const std::string name = "rom" + std::to_string(i);
    push32(0x02014b50);          // central directory file header signature
    push16(20);                  // version made by
    push16(20);                  // version needed
    push16(0);                   // flags
    push16(0);                   // compression
    push16(0);                   // mod time
    push16(0);                   // mod date
    push32(crcs[i]);             // crc32
    push32(0);                   // compressed size
    push32(0);                   // uncompressed size
    push16(uint16_t(name.size()));  // filename len
    push16(0);                   // extra len
    push16(0);                   // comment len
    push16(0);                   // disk start
    push16(0);                   // internal attrs
    push32(0);                   // external attrs
    push32(0);                   // local header offset
    buf.insert(buf.end(), name.begin(), name.end());
  }
  const uint32_t cd_size = uint32_t(buf.size()) - cd_offset;
  push32(0x06054b50);            // EOCD signature
  push16(0);                     // disk number
  push16(0);                     // cd start disk
  push16(uint16_t(crcs.size())); // entries on disk
  push16(uint16_t(crcs.size())); // total entries
  push32(cd_size);               // cd size
  push32(cd_offset);             // cd offset
  push16(0);                     // comment len

  fs::create_directories(path.parent_path());
  std::ofstream o(path, std::ios::binary);
  o.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(buf.size()));
  Require(bool(o), "write synthetic zip");
}

void TestSaveStatePersistence(const fs::path& tmp) {
  const fs::path udir = tmp / "ud";
  Require(t81_persist::StatePath(udir, "tempest", 1).filename() == "t81_slot1.state", "tempest state filename");
  Require(t81_persist::StatePath(udir, "temptube", 3).filename() == "t81_temptube_slot3.state",
          "temptube state filename");
  Require(t81_persist::SlotInfo(udir, "tempest", 1) == "slot 1: empty", "empty slot info");

  std::string err;
  Require(!t81_persist::SaveStateBytes(t81_persist::StatePath(udir, "tempest", 1), nullptr, 0, &err),
          "empty state rejected");

  const std::vector<uint8_t> payload = {0x54, 0x38, 0x31, 0x01, 0xAA, 0xBB, 0xCC, 0xDD};
  const fs::path sp = t81_persist::StatePath(udir, "tempest", 1);
  Require(t81_persist::SaveStateBytes(sp, payload.data(), payload.size(), &err), "atomic save state");
  Require(err.empty(), "save state cleared err");
  const std::string info = t81_persist::SlotInfo(udir, "tempest", 1);
  Require(info.rfind("slot 1: ", 0) == 0 && info != "slot 1: empty", "saved slot info has timestamp");

  std::vector<uint8_t> loaded;
  Require(t81_persist::LoadStateBytes(sp, loaded) && loaded == payload, "load state bytes round-trip");

  // Version isolation: temptube slot 1 must remain empty.
  Require(t81_persist::SlotInfo(udir, "temptube", 1) == "slot 1: empty", "temptube slot isolated from tempest");
}

void TestRomCrcs(const fs::path& tmp) {
  const std::vector<uint32_t> proms = {0x5903af03, 0x8b04f921, 0x2af82e87, 0xb31f6e24,
                                       0x8119b847, 0x09f5a4d5, 0x823b61ae, 0x276eadd5};
  const std::vector<uint32_t> tempest_roms = {0x1d0cc503, 0xc88e3524, 0xa4b2ce3f, 0x65a9a9f9, 0xde4e9e34, 0x9995256d};
  const std::vector<uint32_t> temptube_roms = {0x65d61fe7, 0x11077375, 0xf3e2827a, 0xaeb0f7e9, 0xef2eb645, 0xcefb03f0,
                                               0xa4de050f, 0x35619648, 0x73d38e47, 0x707bd5c3, 0x29f7e937, 0xc16ec351};

  std::vector<uint32_t> rev3 = proms;
  rev3.insert(rev3.end(), tempest_roms.begin(), tempest_roms.end());
  const fs::path rev3_zip = tmp / "roms_rev3" / "tempest.zip";
  WriteSyntheticZip(rev3_zip, rev3);
  Require(t81_persist::VersionPresent(rev3_zip.string(), "tempest", false), "rev3 tempest present");
  Require(!t81_persist::VersionPresent(rev3_zip.string(), "temptube", false), "temptube absent from rev3-only zip");
  Require(!t81_persist::VersionPresent(rev3_zip.string(), "unknown", false), "unknown version rejected");

  std::vector<uint32_t> merged = rev3;
  merged.insert(merged.end(), temptube_roms.begin(), temptube_roms.end());
  const fs::path merged_zip = tmp / "roms_merged" / "tempest.zip";
  WriteSyntheticZip(merged_zip, merged);
  Require(t81_persist::VersionPresent(merged_zip.string(), "tempest", false), "merged tempest present");
  Require(t81_persist::VersionPresent(merged_zip.string(), "temptube", false), "merged temptube present");
}

void TestPathResolution(const fs::path& tmp) {
  const fs::path app_root = tmp / "App.app" / "Contents";
  const fs::path macos_dir = app_root / "MacOS";
  const fs::path fw_dir = app_root / "Frameworks";
  fs::create_directories(macos_dir);
  fs::create_directories(fw_dir);

  // Explicit arg and env override take priority.
  Require(t81_persist::ResolveCorePath("/custom/core.dylib", macos_dir, "/env/core.dylib") == "/custom/core.dylib",
          "cli core overrides env");
  Require(t81_persist::ResolveCorePath("", macos_dir, "/env/core.dylib") == "/env/core.dylib",
          "env core overrides search");

#ifdef __APPLE__
  // Bundle Frameworks fallback works even when base has a trailing slash (SDL_GetBasePath behavior).
  const fs::path fw_core = fw_dir / t81_persist::DefaultCoreFilename();
  std::ofstream(fw_core) << "stub";
  const fs::path trailing_base = macos_dir / "";
  Require(t81_persist::ResolveCorePath("", trailing_base) == fw_core.string(),
          "Frameworks fallback with trailing slash");
#endif

  // Beside-binary core wins over Frameworks.
  const fs::path local_core = macos_dir / t81_persist::DefaultCoreFilename();
  std::ofstream(local_core) << "stub";
  Require(t81_persist::ResolveCorePath("", macos_dir / "") == local_core.string(), "beside-binary core wins");

  // FindRomset checks env override and roms/tempest/ fallback (and does NOT walk up to grandparent).
  const fs::path repo_dir = tmp / "repo";
  const fs::path build_dir = repo_dir / "build";
  const fs::path rom_file = repo_dir / "roms" / "tempest" / "tempest.zip";
  fs::create_directories(build_dir);
  fs::create_directories(rom_file.parent_path());
  std::ofstream(rom_file) << "stub";
  Require(t81_persist::FindRomset("", build_dir / "", build_dir) == rom_file.string(),
          "FindRomset finds parent/roms/tempest/tempest.zip");
  Require(t81_persist::FindRomset("", tmp, tmp, rom_file.string()) == rom_file.string(),
          "FindRomset honors T81_ROMSET");
  const fs::path deep_dir = repo_dir / "a" / "b";
  fs::create_directories(deep_dir);
  const fs::path gp_rom = repo_dir / "tempest.zip";
  std::ofstream(gp_rom) << "stub";
  Require(t81_persist::FindRomset("", deep_dir / "", deep_dir).empty(),
          "FindRomset does not search grandparent directory");

  // ResolveSystemDir uses udir/system when --userdata was explicitly specified on non-Windows.
  const fs::path udir = tmp / "explicit_ud";
  fs::create_directories(udir);
#ifndef _WIN32
  Require(t81_persist::ResolveSystemDir(macos_dir, udir, true) == udir / "system",
          "explicit userdata isolates system dir");
#endif
}

void TestSpinnerMath() {
  t81_persist::Spinner sp;
  // Deadzone suppresses tiny stick noise.
  Require(sp.Step(0.10f, false, false, 1.0, 0.f, 1.0) == 0, "stick deadzone");
  // Full stick right at 1.0 speed = -4.8 units/frame (negated for MAME's near-rim direction) -> -4, then -5.
  const int s1 = sp.Step(1.0f, false, false, 1.0, 0.f, 1.0);
  const int s2 = sp.Step(1.0f, false, false, 1.0, 0.f, 1.0);
  Require(s1 == -4 && s2 == -5, "stick fractional carry");

  // Mouse fractional carry works independently and sums with stick (negated to match near-rim direction).
  sp.Reset();
  Require(sp.Step(0.f, false, false, 1.0, 0.6f, 1.0) == 0, "mouse sub-unit carry 1");
  Require(sp.Step(0.f, false, false, 1.0, 0.6f, 1.0) == -1, "mouse sub-unit carry 2");
  // Sign flip resets mouse carry instead of dragging backwards.
  Require(sp.Step(0.f, false, false, 1.0, -0.6f, 1.0) == 0, "mouse sign flip resets carry");
  Require(sp.Step(0.f, false, false, 1.0, -0.6f, 1.0) == 1, "mouse negative carry");
  // mouse_speed == 0 disables mouse while preserving stick/d-pad.
  sp.Reset();
  Require(sp.Step(0.f, false, true, 1.0, 20.f, 0.0) == -4, "mouse disabled preserves d-pad");
  // Simultaneous d-pad + mouse sums both.
  sp.Reset();
  Require(sp.Step(0.f, false, true, 1.0, 3.0f, 1.0) == -7, "d-pad + mouse sum");
  // Choosing screens (RATE YOURSELF / high-score initials) pass reverse=false so clockwise stays positive.
  sp.Reset();
  Require(sp.Step(0.f, false, true, 1.0, 3.0f, 1.0, false) == 7, "unreversed d-pad + mouse sum");
}

}  // namespace

int main() {
  const fs::path tmp = fs::temp_directory_path() / "t81_persist_test_dir";
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp, ec);

  TestSaveStatePersistence(tmp);
  TestRomCrcs(tmp);
  TestPathResolution(tmp);
  TestSpinnerMath();

  fs::remove_all(tmp, ec);
  std::fprintf(stderr, "t81_persist_test: PASS\n");
  return 0;
}
