// macos_bundle_paths_test.cpp - unit tests for macOS .app bundle detection and path resolution (ADR 0004).
#include "path_util.h"

#include <cstdio>
#include <filesystem>
#include <random>
#include <string>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int g_fails = 0;

#define CHECK(cond)                                                                                     \
  do {                                                                                                  \
    if (!(cond)) {                                                                                      \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                              \
      ++g_fails;                                                                                        \
    }                                                                                                   \
  } while (0)

struct TempDir {
  fs::path path;
  explicit TempDir(const char* tag) {
    static std::mt19937_64 rng{std::random_device{}()};
#ifdef _WIN32
    const unsigned long pid = static_cast<unsigned long>(_getpid());
#else
    const unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
    path = fs::temp_directory_path() /
           (std::string("macos_bundle_paths_test_") + tag + "_" + std::to_string(pid) + "_" + std::to_string(rng()));
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path, ec);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

void TestBundleDetection() {
  const fs::path bundle = "/Applications/TempestCollection.app";
  const fs::path exe = bundle / "Contents" / "MacOS" / "TempestCollection";
  const fs::path res = bundle / "Contents" / "Resources" / "";

  CHECK(path_util::MacAppBundleRoot(exe) == bundle);
  CHECK(path_util::MacAppBundleRootFromDir(res) == bundle);
  CHECK(path_util::MacAppBundleRootFromDir(bundle / "Contents" / "MacOS") == bundle);
  CHECK(path_util::MacAppBundleRoot("/Users/dev/Tempest-Collection/build/tempest").empty());
  CHECK(path_util::MacAppBundleRootFromDir("/Users/dev/Tempest-Collection/build/").empty());
}

void TestBundledPaths() {
  const fs::path bundle = "/Applications/TempestCollection.app";
  const fs::path exe = bundle / "Contents" / "MacOS" / "TempestCollection";
  const fs::path base = bundle / "Contents" / "Resources" / "";
  const std::string fake_home = "/Users/player";
  const fs::path app_support = fs::path(fake_home) / "Library" / "Application Support" / "TempestCollection";

  // Finder launch: cwd is "/".
  const path_util::AppPaths finder = path_util::ResolveAppPaths(exe, base, "/", fake_home);
  CHECK(finder.is_bundle);
  CHECK(finder.bundle_root == bundle);
  CHECK(finder.exe_dir == bundle / "Contents" / "MacOS");
  CHECK(finder.resources_dir == bundle / "Contents" / "Resources");
  CHECK(finder.userdata_dir == app_support / "userdata");
  CHECK(finder.system_dir == app_support / "system");
  CHECK(finder.default_game_dir == app_support / "game");
  CHECK(finder.default_firmware_dir == app_support / "vita_firmware");
  CHECK(finder.game_dirs.size() == 2);
  if (finder.game_dirs.size() == 2) {
    CHECK(finder.game_dirs[0] == fs::path("/Applications/game"));
    CHECK(finder.game_dirs[1] == app_support / "game");
  }
  CHECK(finder.firmware_dirs.size() == 2);
  if (finder.firmware_dirs.size() == 2) {
    CHECK(finder.firmware_dirs[0] == fs::path("/Applications/vita_firmware"));
    CHECK(finder.firmware_dirs[1] == app_support / "vita_firmware");
  }

  // CLI launch from a non-root directory also probes cwd/game and cwd/vita_firmware after portable + Application Support.
  const path_util::AppPaths cli = path_util::ResolveAppPaths(exe, base, "/tmp/work", fake_home);
  CHECK(cli.is_bundle);
  CHECK(cli.game_dirs.size() == 3);
  if (cli.game_dirs.size() == 3) {
    CHECK(cli.game_dirs[0] == fs::path("/Applications/game"));
    CHECK(cli.game_dirs[1] == app_support / "game");
    CHECK(cli.game_dirs[2] == fs::path("/tmp/work/game"));
  }
  CHECK(cli.firmware_dirs.size() == 4);
  if (cli.firmware_dirs.size() == 4) {
    CHECK(cli.firmware_dirs[0] == fs::path("/Applications/vita_firmware"));
    CHECK(cli.firmware_dirs[1] == app_support / "vita_firmware");
    CHECK(cli.firmware_dirs[2] == fs::path("/tmp/work/vita_firmware"));
    CHECK(cli.firmware_dirs[3] == fs::path("/tmp/work/roms/vita_firmware"));
  }

  // GameSearchDirs inside a bundle keeps portable <parent-of-.app>/game first.
  const auto search = path_util::GameSearchDirs(base, "/", "tempest", exe, fake_home);
  CHECK(search.size() == 2);
  if (search.size() == 2) {
    CHECK(search[0] == fs::path("/Applications/game"));
    CHECK(search[1] == app_support / "game");
  }
}

void TestPortableBuildPaths() {
  const fs::path repo = "/Users/dev/Tempest-Collection";
  const fs::path build = repo / "build";
  const fs::path exe = build / "tempest";
  const fs::path base = build / "";

  const path_util::AppPaths dev = path_util::ResolveAppPaths(exe, base, repo, "/Users/dev");
  CHECK(!dev.is_bundle);
  CHECK(dev.bundle_root.empty());
  CHECK(dev.exe_dir == build);
  CHECK(dev.resources_dir == build);
  CHECK(dev.userdata_dir == build / "userdata");
  CHECK(dev.system_dir == build / "system");
  CHECK(dev.default_game_dir == build / "game");
  CHECK(dev.default_firmware_dir == build / "vita_firmware");
  CHECK(dev.game_dirs.size() == 4);
  if (dev.game_dirs.size() == 4) {
    CHECK(dev.game_dirs[0] == build);
    CHECK(dev.game_dirs[1] == build / "game");
    CHECK(dev.game_dirs[2] == repo);
    CHECK(dev.game_dirs[3] == repo / "game");
  }

  // Non-bundled BuildGameSearchDirs preserves legacy cwd priority before parent (t2k / t3k CLI launches).
  const fs::path separate_cwd = "/tmp/my_games";
  const auto t2k_dirs = path_util::BuildGameSearchDirs(dev, separate_cwd);
  CHECK(t2k_dirs.size() == 5);
  if (t2k_dirs.size() == 5) {
    CHECK(t2k_dirs[0] == build);
    CHECK(t2k_dirs[1] == build / "game");
    CHECK(t2k_dirs[2] == separate_cwd);
    CHECK(t2k_dirs[3] == repo);
    CHECK(t2k_dirs[4] == repo / "game");
  }
  const auto t3k_dirs = path_util::BuildGameSearchDirs(dev, separate_cwd, {"Nuance_067"}, {"Nuance_067"});
  CHECK(t3k_dirs.size() == 7);
  if (t3k_dirs.size() == 7) {
    CHECK(t3k_dirs[2] == separate_cwd);
    CHECK(t3k_dirs[3] == separate_cwd / "Nuance_067");
    CHECK(t3k_dirs[4] == repo);
    CHECK(t3k_dirs[6] == repo / "Nuance_067");
  }
}

void TestResolveSystemDirNeverMutatesBundle() {
  TempDir tmp("sysdir");
  const fs::path bundle_res = tmp.path / "TempestCollection.app" / "Contents" / "Resources";
  const fs::path app_support = tmp.path / "app_support";
  const fs::path udir = app_support / "userdata";
  const fs::path custom_udir = tmp.path / "custom_ud";
  fs::create_directories(bundle_res);
  fs::create_directories(udir);
  fs::create_directories(custom_udir);

#ifndef _WIN32
  // Default bundled launch places system/ as a sibling of userdata/ under Application Support (ADR 0004).
  const fs::path sys = path_util::ResolveSystemDir("", bundle_res / "", udir, false, app_support / "system");
  CHECK(sys == app_support / "system");
  CHECK(!fs::exists(bundle_res / "system"));

  // Explicit --userdata= isolates system/ inside the caller's userdata directory.
  const fs::path isolated = path_util::ResolveSystemDir("", bundle_res / "", custom_udir, true, app_support / "system");
  CHECK(isolated == custom_udir / "system");
  CHECK(!fs::exists(bundle_res / "system"));

  // Unwritable bundled system_dir falls back cleanly to <udir>/system.
  const fs::path ro_parent = tmp.path / "readonly_parent";
  fs::create_directories(ro_parent);
  fs::permissions(ro_parent, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
  const fs::path fallback_sys = path_util::ResolveSystemDir("", bundle_res / "", udir, false, ro_parent / "system");
  fs::permissions(ro_parent, fs::perms::owner_all, fs::perm_options::replace);
  CHECK(fallback_sys == udir / "system");
  CHECK(!fs::exists(ro_parent / "system"));
#endif
}

void TestActiveFolderResolution() {
  TempDir tmp("active_dirs");
  const fs::path bundle = tmp.path / "TempestCollection.app";
  const fs::path exe = bundle / "Contents" / "MacOS" / "TempestCollection";
  const fs::path res = bundle / "Contents" / "Resources";
  const std::string fake_home = (tmp.path / "home").string();
  fs::create_directories(exe.parent_path());
  fs::create_directories(res);

  const path_util::AppPaths bundled = path_util::ResolveAppPaths(exe, res / "", "/", fake_home);
  CHECK(bundled.is_bundle);

  // Without portable folders beside .app, Active*Dir falls back to Application Support defaults.
  CHECK(path_util::ActiveGameDir(bundled) == bundled.default_game_dir);
  CHECK(path_util::ActiveFirmwareDir(bundled) == bundled.default_firmware_dir);

  // A regular file named "game" beside .app is ignored (must be a directory).
  {
    std::ofstream f(tmp.path / "game");
    f << "not a dir";
  }
  CHECK(path_util::ActiveGameDir(bundled) == bundled.default_game_dir);
  fs::remove(tmp.path / "game");

  // Existing portable game/ beside .app takes precedence while vita_firmware still uses Application Support.
  const fs::path portable_game = tmp.path / "game";
  fs::create_directories(portable_game);
  CHECK(path_util::ActiveGameDir(bundled) == portable_game);
  CHECK(path_util::ActiveFirmwareDir(bundled) == bundled.default_firmware_dir);

  // Existing portable vita_firmware/ beside .app takes precedence too.
  const fs::path portable_fw = tmp.path / "vita_firmware";
  fs::create_directories(portable_fw);
  CHECK(path_util::ActiveFirmwareDir(bundled) == portable_fw);

  // Non-bundled build/ layout always uses default_game_dir / default_firmware_dir.
  const fs::path build = tmp.path / "build";
  fs::create_directories(build);
  const path_util::AppPaths dev = path_util::ResolveAppPaths(build / "tempest", build / "", tmp.path, fake_home);
  CHECK(!dev.is_bundle);
  CHECK(path_util::ActiveGameDir(dev) == build / "game");
  CHECK(path_util::ActiveFirmwareDir(dev) == build / "vita_firmware");
}

}  // namespace

int main() {
  TestBundleDetection();
  TestBundledPaths();
  TestPortableBuildPaths();
  TestResolveSystemDirNeverMutatesBundle();
  TestActiveFolderResolution();
  if (g_fails == 0) {
    std::printf("macos_bundle_paths_test: ALL PASSED\n");
    return 0;
  }
  std::fprintf(stderr, "macos_bundle_paths_test: %d FAILED\n", g_fails);
  return 1;
}
