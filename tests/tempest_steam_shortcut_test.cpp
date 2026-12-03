// tempest_steam_shortcut_test.cpp - tests binary VDF shortcuts, macOS .app resolution, atomic backup, and grid art.
#include "steam_shortcut.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void Check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

void WriteText(const fs::path& p, const std::string& s) {
  fs::create_directories(p.parent_path());
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f.write(s.data(), std::streamsize(s.size()));
}

std::string ReadBytes(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), {});
}

struct TempDir {
  fs::path path;
  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() / ("tempest_steam_sc_test_" + std::to_string(stamp));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

}  // namespace

int main() {
  TempDir tmp;

  // 1. ResolveTarget: bare binary vs macOS .app bundle
  {
    std::vector<std::string> names;
    const fs::path dev_bin = tmp.path / "build" / "tempest";
    const fs::path resolved = steamsc::ResolveTarget(dev_bin, &names);
    Check(resolved == dev_bin, "bare binary resolves to itself");
    Check(names.size() == 1 && names[0] == "tempest", "bare binary match names contain tempest");
  }
#ifdef __APPLE__
  {
    std::vector<std::string> names;
    const fs::path bundle_bin = tmp.path / "Apps" / "TempestCollection.app" / "Contents" / "MacOS" / "tempest";
    const fs::path resolved = steamsc::ResolveTarget(bundle_bin, &names);
    Check(resolved == tmp.path / "Apps" / "TempestCollection.app", "macOS .app binary resolves to enclosing .app");
    Check(names.size() == 2 && names[0] == "TempestCollection.app" && names[1] == "tempest",
          "macOS .app match names include bundle and binary");
  }
#endif

  // 2. Account discovery picks the most recently modified localconfig.vdf
  const fs::path steam_root = tmp.path / "Steam";
  const fs::path old_cfg = steam_root / "userdata" / "10001" / "config";
  const fs::path new_cfg = steam_root / "userdata" / "20002" / "config";
  WriteText(old_cfg / "localconfig.vdf", "\"UserLocalConfigStore\" {}");
  fs::last_write_time(old_cfg / "localconfig.vdf", fs::file_time_type::clock::now() - std::chrono::hours(2));
  WriteText(new_cfg / "localconfig.vdf", "\"UserLocalConfigStore\" {}");

  steamsc::Shortcut sc = steamsc::Find({steam_root}, "tempest");
  Check(!sc.found, "Find reports not found when shortcuts.vdf is absent");
  Check(sc.config == new_cfg, "AccountConfig selects the newest account config dir");

  // 3. Add writes shortcuts.vdf with POSIX StartDir and finds it back
  const fs::path target_exe = tmp.path / "dist" / "TempestCollection.app";
  const fs::path icon_path = tmp.path / "steam_art" / "icon_256.png";
  WriteText(icon_path, "PNG-ICON");
  std::string err = steamsc::Add(sc, "Tempest Collection", target_exe, icon_path);
  Check(err.empty(), "Add succeeds on fresh shortcuts.vdf");
  Check(sc.found, "Add sets sc.found");
  Check((sc.appid & 0x80000000u) != 0, "Add sets high bit on non-Steam appid");

  const std::string vdf1 = ReadBytes(new_cfg / "shortcuts.vdf");
  Check(!vdf1.empty(), "shortcuts.vdf written and non-empty");
#ifdef _WIN32
  const std::string want_dir = "\"" + target_exe.parent_path().string() + "\\\"";
#else
  const std::string want_dir = "\"" + target_exe.parent_path().string() + "/\"";
#endif
  Check(vdf1.find(want_dir) != std::string::npos, "StartDir has platform trailing separator");
  Check(vdf1.find(icon_path.string()) != std::string::npos, "icon path stored in shortcuts.vdf");

  const steamsc::Shortcut found_by_bundle =
      steamsc::Find({steam_root}, std::vector<std::string>{"TempestCollection.app", "tempest"});
  Check(found_by_bundle.found, "Find locates added shortcut by .app name");
  Check(found_by_bundle.appid == sc.appid, "Find recovers exact appid");

  // 4. Second Add creates shortcuts.vdf.bak atomically and preserves first entry
  steamsc::Shortcut sc2;
  sc2.config = new_cfg;
  err = steamsc::Add(sc2, "Other Game", tmp.path / "other" / "gamebin", {});
  Check(err.empty(), "second Add succeeds");
  Check(fs::exists(new_cfg / "shortcuts.vdf.bak"), "second Add writes shortcuts.vdf.bak backup");
  Check(ReadBytes(new_cfg / "shortcuts.vdf.bak") == vdf1, "backup matches prior shortcuts.vdf byte-for-byte");
  Check(steamsc::Find({steam_root}, "TempestCollection.app").found, "first shortcut preserved after second Add");
  Check(steamsc::Find({steam_root}, "gamebin").found, "second shortcut found after second Add");

  // 5. WriteArt copies all 4 grid files and fails cleanly if any is missing
  const fs::path art_dir = tmp.path / "steam_art";
  WriteText(art_dir / "capsule_600x900.png", "P");
  WriteText(art_dir / "wide_capsule_920x430.png", "W");
  WriteText(art_dir / "hero_1920x620.png", "H");
  Check(!steamsc::WriteArt(found_by_bundle, art_dir).empty(), "WriteArt fails when logo.png is missing");
  WriteText(art_dir / "logo.png", "L");
  Check(steamsc::WriteArt(found_by_bundle, art_dir).empty(), "WriteArt succeeds when all 4 files exist");

  const std::string id = std::to_string(found_by_bundle.appid);
  const fs::path grid = new_cfg / "grid";
  Check(ReadBytes(grid / (id + "p.png")) == "P", "portrait capsule written");
  Check(ReadBytes(grid / (id + ".png")) == "W", "wide capsule written");
  Check(ReadBytes(grid / (id + "_hero.png")) == "H", "hero art written");
  Check(ReadBytes(grid / (id + "_logo.png")) == "L", "logo art written");

  if (g_failures != 0) {
    std::fprintf(stderr, "tempest_steam_shortcut_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::fprintf(stdout, "tempest_steam_shortcut_test: passed (appid=%u)\n", found_by_bundle.appid);
  return 0;
}
