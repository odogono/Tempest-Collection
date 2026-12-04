// app_icon_test.cpp - unit tests for macOS icon PNG path resolution and native 1024x1024 PNG decoding.
#include "app_icon.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void Expect(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

void TouchFile(const fs::path& p) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary);
  out << "placeholder";
}

struct TempDir {
  fs::path root;
  TempDir() {
    static std::mt19937_64 rng{std::random_device{}()};
#ifdef _WIN32
    const unsigned long pid = static_cast<unsigned long>(_getpid());
#else
    const unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
    root = fs::temp_directory_path() /
           ("tempest_app_icon_test_" + std::to_string(pid) + "_" + std::to_string(rng()));
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
  }
  ~TempDir() {
    std::error_code ec;
    if (!root.empty()) fs::remove_all(root, ec);
  }
};

}  // namespace

int main() {
  TempDir tmp;
  std::error_code ec;

  // 1. Bundled Contents/Resources/AppIcon.png takes precedence over both dev-tree probe locations.
  {
    const fs::path repo = tmp.root / "bundled_case";
    const fs::path bundle_res = repo / "TempestCollection.app" / "Contents" / "Resources";
    const fs::path bundle_macos = repo / "TempestCollection.app" / "Contents" / "MacOS";
    const fs::path bundled_png = bundle_res / "AppIcon.png";
    TouchFile(bundled_png);
    TouchFile(bundle_macos.parent_path() / "res" / "icon_macos_1024.png");
    TouchFile(bundle_macos.parent_path().parent_path() / "res" / "icon_macos_1024.png");

    path_util::AppPaths app;
    app.is_bundle = true;
    app.resources_dir = bundle_res;
    app.exe_dir = bundle_macos;

    Expect(app_icon::ResolveMacIconPngPath(app) == bundled_png,
           "bundled Contents/Resources/AppIcon.png takes precedence over probed dev-tree PNGs");
  }

  // 2. Unbundled single-config dev build (build/<exe>) resolves ../res/icon_macos_1024.png.
  {
    const fs::path repo = tmp.root / "dev_single";
    const fs::path dev_png = repo / "res" / "icon_macos_1024.png";
    TouchFile(dev_png);

    path_util::AppPaths app;
    app.is_bundle = false;
    app.resources_dir = repo / "build";
    app.exe_dir = repo / "build";

    Expect(app_icon::ResolveMacIconPngPath(app) == dev_png,
           "unbundled single-config build resolves ../res/icon_macos_1024.png");
  }

  // 3. Unbundled multi-config dev build (build/Release/<exe>) resolves ../../res/icon_macos_1024.png.
  {
    const fs::path repo = tmp.root / "dev_multi";
    const fs::path dev_png = repo / "res" / "icon_macos_1024.png";
    TouchFile(dev_png);

    path_util::AppPaths app;
    app.is_bundle = false;
    app.resources_dir = repo / "build" / "Release";
    app.exe_dir = repo / "build" / "Release";

    Expect(app_icon::ResolveMacIconPngPath(app) == dev_png,
           "unbundled multi-config build resolves ../../res/icon_macos_1024.png");
  }

  // 4. Missing files return empty path (triggering k_icon_rgba fallback), and nullptr window is safe.
  {
    path_util::AppPaths app;
    app.resources_dir = tmp.root / "missing" / "Resources";
    app.exe_dir = tmp.root / "missing" / "MacOS";

    Expect(app_icon::ResolveMacIconPngPath(app).empty(),
           "missing icon files return empty path");
    Expect(!app_icon::SetAppWindowIcon(nullptr, app),
           "SetAppWindowIcon(nullptr, ...) returns false safely");
  }

  // 5. Real SDL_LoadPNG decode of committed res/icon_macos_1024.png (CTest sets WORKING_DIRECTORY to source root).
  {
    const fs::path src_png = fs::current_path(ec) / "res" / "icon_macos_1024.png";
    Expect(!ec && fs::is_regular_file(src_png, ec), "committed res/icon_macos_1024.png exists");
    SDL_Surface* surf = SDL_LoadPNG(path_util::PathUtf8(src_png).c_str());
    Expect(surf != nullptr, "SDL_LoadPNG decodes res/icon_macos_1024.png");
    if (surf) {
      Expect(surf->w == 1024 && surf->h == 1024, "res/icon_macos_1024.png decodes to 1024x1024");
      SDL_DestroySurface(surf);
    }
  }

  if (g_failures > 0) {
    std::fprintf(stderr, "app_icon_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("app_icon_test: ok\n");
  return 0;
}
