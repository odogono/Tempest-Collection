// app_icon_test.cpp - unit tests for macOS icon PNG path resolution and native 1024x1024 PNG decoding.
#include "app_icon.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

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

struct TempDirGuard {
  fs::path root;
  ~TempDirGuard() {
    std::error_code ec;
    if (!root.empty()) fs::remove_all(root, ec);
  }
};

}  // namespace

int main(int argc, char** argv) {
  TempDirGuard tmp{fs::temp_directory_path() / "tempest_app_icon_test"};
  std::error_code ec;
  fs::remove_all(tmp.root, ec);
  fs::create_directories(tmp.root);

  // 1. Bundled Contents/Resources/AppIcon.png takes precedence over unbundled dev-tree icon.
  {
    const fs::path repo = tmp.root / "bundled_case";
    const fs::path bundle_res = repo / "TempestCollection.app" / "Contents" / "Resources";
    const fs::path bundle_macos = repo / "TempestCollection.app" / "Contents" / "MacOS";
    const fs::path bundled_png = bundle_res / "AppIcon.png";
    TouchFile(bundled_png);
    TouchFile(repo / "res" / "icon_macos_1024.png");

    path_util::AppPaths app;
    app.is_bundle = true;
    app.resources_dir = bundle_res;
    app.exe_dir = bundle_macos;

    Expect(app_icon::ResolveMacIconPngPath(app) == bundled_png,
           "bundled Contents/Resources/AppIcon.png is resolved first");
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

  // 5. Real SDL_LoadPNG decode of committed res/icon_macos_1024.png confirms native 1024x1024 asset.
  if (argc >= 2 && argv[1] && *argv[1]) {
    const fs::path src_png = path_util::Utf8Path(argv[1]) / "res" / "icon_macos_1024.png";
    Expect(fs::is_regular_file(src_png, ec), "committed res/icon_macos_1024.png exists");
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
