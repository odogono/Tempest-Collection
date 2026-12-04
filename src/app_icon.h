// app_icon.h - shared window and macOS Dock icon helper for the launcher and all four game executables.
//
// On macOS, spawned game binaries in Contents/MacOS/ (t2k, t3k, t81, txk) have no separate .app Info.plist,
// so macOS displays a generic blank executable icon in the Dock and Cmd+Tab switcher unless each process sets
// an icon via SDL_SetWindowIcon (which calls [NSApp setApplicationIconImage:] in SDL3's Cocoa backend).
// We load the bundled 512x512 Contents/Resources/AppIcon.png via SDL3's built-in SDL_LoadPNG() for crisp
// Retina Dock proportions, falling back to res/icon_macos_1024.png for unbundled dev builds and finally to
// the compiled-in 64x64 k_icon_rgba bitmap (also used directly on non-macOS platforms).
#pragma once

#include <SDL3/SDL.h>
#include <filesystem>

#include "path_util.h"
#include "../res/icon_rgba.h"

namespace app_icon {

// Returns the best available native macOS icon PNG path (bundled Contents/Resources/AppIcon.png first,
// then res/icon_macos_1024.png relative to an unbundled build/ executable), or an empty path if none exists.
inline std::filesystem::path ResolveMacIconPngPath(const path_util::AppPaths& app) {
  std::error_code ec;
  if (!app.resources_dir.empty()) {
    const std::filesystem::path bundled = path_util::CleanDir(app.resources_dir) / "AppIcon.png";
    if (std::filesystem::is_regular_file(bundled, ec)) return bundled;
  }
  if (!app.exe_dir.empty()) {
    const std::filesystem::path exe_dir = path_util::CleanDir(app.exe_dir);
    if (exe_dir.has_parent_path()) {
      const std::filesystem::path parent1 = exe_dir.parent_path();
      const std::filesystem::path dev1 = parent1 / "res" / "icon_macos_1024.png";
      if (std::filesystem::is_regular_file(dev1, ec)) return dev1;
      if (parent1.has_parent_path()) {
        const std::filesystem::path dev2 = parent1.parent_path() / "res" / "icon_macos_1024.png";
        if (std::filesystem::is_regular_file(dev2, ec)) return dev2;
      }
    }
  }
  return {};
}

// Sets the window / macOS Dock icon on `win`. Safe to call with nullptr (returns false).
inline bool SetAppWindowIcon(SDL_Window* win, const path_util::AppPaths& app) {
  if (!win) return false;
#ifdef __APPLE__
  const std::filesystem::path png_path = ResolveMacIconPngPath(app);
  if (!png_path.empty()) {
    if (SDL_Surface* icon = SDL_LoadPNG(path_util::PathUtf8(png_path).c_str())) {
      const bool ok = SDL_SetWindowIcon(win, icon);
      SDL_DestroySurface(icon);
      if (ok) return true;
    }
  }
#else
  (void)app;
#endif
  if (SDL_Surface* icon = SDL_CreateSurfaceFrom(
          64, 64, SDL_PIXELFORMAT_ABGR8888, const_cast<unsigned char*>(k_icon_rgba), 64 * 4)) {
    const bool ok = SDL_SetWindowIcon(win, icon);
    SDL_DestroySurface(icon);
    return ok;
  }
  return false;
}

}  // namespace app_icon
