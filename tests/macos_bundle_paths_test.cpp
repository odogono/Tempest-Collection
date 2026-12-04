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
  CHECK(finder.default_game_dir == app_support / "game");
  CHECK(finder.game_dirs.size() == 2);
  if (finder.game_dirs.size() == 2) {
    CHECK(finder.game_dirs[0] == fs::path("/Applications/game"));
    CHECK(finder.game_dirs[1] == app_support / "game");
  }

  // CLI launch from a non-root directory also probes cwd/game after portable + Application Support.
  const path_util::AppPaths cli = path_util::ResolveAppPaths(exe, base, "/tmp/work", fake_home);
  CHECK(cli.is_bundle);
  CHECK(cli.game_dirs.size() == 3);
  if (cli.game_dirs.size() == 3) {
    CHECK(cli.game_dirs[0] == fs::path("/Applications/game"));
    CHECK(cli.game_dirs[1] == app_support / "game");
    CHECK(cli.game_dirs[2] == fs::path("/tmp/work/game"));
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
  CHECK(dev.default_game_dir == build / "game");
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
  const fs::path udir = tmp.path / "app_support" / "userdata";
  fs::create_directories(bundle_res);
  fs::create_directories(udir);

#ifndef _WIN32
  const fs::path sys = path_util::ResolveSystemDir("", bundle_res / "", udir, false);
  CHECK(sys == udir / "system");
  CHECK(!fs::exists(bundle_res / "system"));
#endif
}

}  // namespace

int main() {
  TestBundleDetection();
  TestBundledPaths();
  TestPortableBuildPaths();
  TestResolveSystemDirNeverMutatesBundle();
  if (g_fails == 0) {
    std::printf("macos_bundle_paths_test: ALL PASSED\n");
    return 0;
  }
  std::fprintf(stderr, "macos_bundle_paths_test: %d FAILED\n", g_fails);
  return 1;
}
