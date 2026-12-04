// path_util.h - small shared UTF-8 path, ASCII lowercase, and binary file helpers for the launcher and tools.
#pragma once

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#ifndef _WIN32
#include <unistd.h>
#endif

namespace path_util {

inline std::filesystem::path CleanDir(const std::filesystem::path& p) {
  if (p.empty()) return p;
  if (p.filename().empty() && p.has_parent_path()) return p.parent_path();
  return p;
}

inline std::filesystem::path Utf8Path(const std::string& s) {
  return std::filesystem::path(reinterpret_cast<const char8_t*>(s.c_str()));
}

inline std::string PathUtf8(const std::filesystem::path& p) {
  const std::u8string u = p.u8string();
  return std::string(u.begin(), u.end());
}

inline std::string Lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Parent folder of SDL_GetBasePath() (which ends with a trailing separator on both Windows and macOS).
inline std::filesystem::path BaseParent(const std::filesystem::path& base) {
  return base.filename().empty() ? base.parent_path().parent_path() : base.parent_path();
}

// Path of the running executable (empty on platforms where not queried).
inline std::filesystem::path CurrentExecutablePath() {
#ifdef __APPLE__
  uint32_t sz = 0;
  _NSGetExecutablePath(nullptr, &sz);
  if (sz > 1) {
    std::string buf(sz, '\0');
    if (_NSGetExecutablePath(buf.data(), &sz) == 0) {
      std::filesystem::path p = Utf8Path(std::string(buf.c_str()));
      std::error_code ec;
      const std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
      return ec ? p : canon;
    }
  }
#elif defined(__linux__)
  std::error_code ec;
  const std::filesystem::path p = std::filesystem::read_symlink("/proc/self/exe", ec);
  if (!ec) return p;
#endif
  return {};
}

// If `dir` is *.app/Contents/MacOS or *.app/Contents/Resources (trailing slash tolerated), return the *.app root.
inline std::filesystem::path MacAppBundleRootFromDir(const std::filesystem::path& dir) {
  const std::filesystem::path d = CleanDir(dir);
  const std::string leaf = d.filename().string();
  if (leaf != "MacOS" && leaf != "Resources") return {};
  const std::filesystem::path contents = d.parent_path();
  if (contents.filename().string() != "Contents") return {};
  const std::filesystem::path bundle = contents.parent_path();
  if (Lower(bundle.extension().string()) != ".app") return {};
  return bundle;
}

// If `exe_path` is *.app/Contents/MacOS/<binary>, return the *.app bundle root; otherwise empty.
inline std::filesystem::path MacAppBundleRoot(const std::filesystem::path& exe_path) {
  if (exe_path.empty()) return {};
  const std::filesystem::path parent = exe_path.parent_path();
  if (parent.filename().string() != "MacOS") return {};
  return MacAppBundleRootFromDir(parent);
}

// Default macOS Application Support folder for Tempest Collection (~/Library/Application Support/TempestCollection).
inline std::filesystem::path MacAppSupportDir(const std::string& home_override = {}) {
  std::string home = home_override;
  if (home.empty()) {
    if (const char* env = std::getenv("HOME"); env && *env) home = env;
  }
  if (home.empty()) return {};
  return Utf8Path(home) / "Library" / "Application Support" / "TempestCollection";
}

// Resolved runtime directories for both macOS .app bundles and portable build/ layouts (ADR 0004).
struct AppPaths {
  bool is_bundle = false;
  std::filesystem::path bundle_root;           // *.app when bundled, empty otherwise
  std::filesystem::path exe_path;              // full executable path when known
  std::filesystem::path exe_dir;               // Contents/MacOS/ when bundled, else build/
  std::filesystem::path resources_dir;         // Contents/Resources/ when bundled, else build/
  std::filesystem::path userdata_dir;          // Application Support/.../userdata when bundled, else <base>/userdata
  std::filesystem::path system_dir;            // Application Support/.../system when bundled, else <base>/system
  std::filesystem::path default_game_dir;      // Application Support/.../game when bundled, else <base>/game
  std::filesystem::path default_firmware_dir;  // Application Support/.../vita_firmware when bundled, else <base>/vita_firmware
  std::vector<std::filesystem::path> game_dirs;      // ordered folders searched for game files
  std::vector<std::filesystem::path> firmware_dirs;  // ordered folders searched for Vita Firmware (PSVUPDAT.PUP)
};

inline void PushUniqueDir(std::vector<std::filesystem::path>& out, const std::filesystem::path& p) {
  if (p.empty()) return;
  const std::filesystem::path clean = CleanDir(p);
  for (const auto& existing : out)
    if (existing == clean) return;
  out.push_back(clean);
}

inline bool IsUsableCwd(const std::filesystem::path& cwd) {
  return !cwd.empty() && CleanDir(cwd) != std::filesystem::path("/");
}

// Build ordered game search directories:
// - Bundled (.app): portable <parent-of-.app>/game, ~/Library/Application Support/TempestCollection/game, then optional
//   non-root cwd (+ cwd subdirs) for CLI launches from a working folder.
// - Non-bundled (build/ or Windows): exact legacy precedence — base, base/game, cwd (+ cwd subdirs), parent,
//   parent/game (+ parent subdirs) — so a CLI launch from a separate game folder keeps working-directory priority.
inline std::vector<std::filesystem::path> BuildGameSearchDirs(
    const AppPaths& app, const std::filesystem::path& cwd,
    const std::vector<std::filesystem::path>& cwd_subdirs = {},
    const std::vector<std::filesystem::path>& parent_subdirs = {}, bool include_cwd_root = true) {
  std::vector<std::filesystem::path> out;
  if (app.is_bundle) {
    for (const auto& d : app.game_dirs) PushUniqueDir(out, d);
    if (IsUsableCwd(cwd)) {
      const std::filesystem::path c = CleanDir(cwd);
      if (include_cwd_root) PushUniqueDir(out, c);
      for (const auto& sub : cwd_subdirs) PushUniqueDir(out, c / sub);
    }
    return out;
  }
  const std::filesystem::path base_dir = CleanDir(app.resources_dir);
  const std::filesystem::path parent = base_dir.parent_path();
  PushUniqueDir(out, base_dir);
  PushUniqueDir(out, base_dir / "game");
  if (!cwd.empty()) {
    const std::filesystem::path c = CleanDir(cwd);
    if (include_cwd_root) PushUniqueDir(out, c);
    for (const auto& sub : cwd_subdirs) PushUniqueDir(out, c / sub);
  }
  PushUniqueDir(out, parent);
  PushUniqueDir(out, parent / "game");
  for (const auto& sub : parent_subdirs) PushUniqueDir(out, parent / sub);
  return out;
}

inline AppPaths ResolveAppPaths(const std::filesystem::path& exe_path, const std::filesystem::path& base_path,
                                const std::filesystem::path& cwd = {}, const std::string& home_override = {}) {
  AppPaths r;
  r.exe_path = exe_path;
  const std::filesystem::path base_dir = CleanDir(base_path);
  r.exe_dir = !exe_path.empty() ? CleanDir(exe_path.parent_path()) : base_dir;
  r.resources_dir = !base_dir.empty() ? base_dir : r.exe_dir;

  r.bundle_root = MacAppBundleRoot(exe_path);
  if (r.bundle_root.empty()) r.bundle_root = MacAppBundleRootFromDir(r.resources_dir);
  r.is_bundle = !r.bundle_root.empty();

  if (r.is_bundle) {
    if (r.exe_dir.empty() || r.exe_dir == r.resources_dir) r.exe_dir = r.bundle_root / "Contents" / "MacOS";
    const std::filesystem::path app_support = MacAppSupportDir(home_override);
    const std::filesystem::path beside_bundle = r.bundle_root.parent_path();
    const std::filesystem::path data_root = !app_support.empty() ? app_support : beside_bundle;
    r.userdata_dir = data_root / "userdata";
    r.system_dir = data_root / "system";
    r.default_game_dir = data_root / "game";
    r.default_firmware_dir = data_root / "vita_firmware";
    // Portable <dir-containing-.app>/game first, then ~/Library/Application Support/TempestCollection/game.
    PushUniqueDir(r.game_dirs, beside_bundle / "game");
    PushUniqueDir(r.game_dirs, r.default_game_dir);
    if (IsUsableCwd(cwd)) PushUniqueDir(r.game_dirs, CleanDir(cwd) / "game");
    // Portable <dir-containing-.app>/vita_firmware first, then ~/Library/Application Support/.../vita_firmware.
    PushUniqueDir(r.firmware_dirs, beside_bundle / "vita_firmware");
    PushUniqueDir(r.firmware_dirs, r.default_firmware_dir);
    if (IsUsableCwd(cwd)) {
      const std::filesystem::path c = CleanDir(cwd);
      PushUniqueDir(r.firmware_dirs, c / "vita_firmware");
      PushUniqueDir(r.firmware_dirs, c / "roms" / "vita_firmware");
    }
  } else {
    const std::filesystem::path parent = r.resources_dir.parent_path();
    r.userdata_dir = r.resources_dir / "userdata";
    r.system_dir = r.resources_dir / "system";
    r.default_game_dir = r.resources_dir / "game";
    r.default_firmware_dir = r.resources_dir / "vita_firmware";
    PushUniqueDir(r.game_dirs, r.resources_dir);
    PushUniqueDir(r.game_dirs, r.resources_dir / "game");
    PushUniqueDir(r.game_dirs, parent);
    PushUniqueDir(r.game_dirs, parent / "game");
    PushUniqueDir(r.firmware_dirs, r.resources_dir / "vita_firmware");
    if (!cwd.empty()) {
      const std::filesystem::path c = CleanDir(cwd);
      PushUniqueDir(r.firmware_dirs, c / "vita_firmware");
      PushUniqueDir(r.firmware_dirs, c / "roms" / "vita_firmware");
    }
    PushUniqueDir(r.firmware_dirs, parent / "vita_firmware");
    PushUniqueDir(r.firmware_dirs, parent / "roms" / "vita_firmware");
  }
  return r;
}

inline AppPaths ResolveCurrentAppPaths(const char* sdl_base_path, const std::string& home_override = {}) {
  std::error_code ec;
  const std::filesystem::path cwd = std::filesystem::current_path(ec);
  const std::filesystem::path base = (sdl_base_path && *sdl_base_path) ? Utf8Path(sdl_base_path) : cwd;
  return ResolveAppPaths(CurrentExecutablePath(), base, ec ? std::filesystem::path{} : cwd, home_override);
}

// Active target game folder for user file placement / file-manager reveal:
// for bundled macOS .app runs, prefer an already-existing portable <parent-of-.app>/game directory;
// otherwise return app.default_game_dir (Application Support/.../game when bundled, <base>/game otherwise).
inline std::filesystem::path ActiveGameDir(const AppPaths& app) {
  if (app.is_bundle && !app.bundle_root.empty()) {
    const std::filesystem::path portable = CleanDir(app.bundle_root.parent_path()) / "game";
    std::error_code ec;
    if (std::filesystem::is_directory(portable, ec) && !ec) return portable;
  }
  return app.default_game_dir;
}

// Active target Vita Firmware folder for user file placement / file-manager reveal:
// for bundled macOS .app runs, prefer an already-existing portable <parent-of-.app>/vita_firmware directory;
// otherwise return app.default_firmware_dir.
inline std::filesystem::path ActiveFirmwareDir(const AppPaths& app) {
  if (app.is_bundle && !app.bundle_root.empty()) {
    const std::filesystem::path portable = CleanDir(app.bundle_root.parent_path()) / "vita_firmware";
    std::error_code ec;
    if (std::filesystem::is_directory(portable, ec) && !ec) return portable;
  }
  return app.default_firmware_dir;
}

inline std::string SharedLibraryName(const std::string& stem) {
#if defined(__APPLE__)
  return stem + ".dylib";
#elif defined(_WIN32)
  return stem + ".dll";
#else
  return stem + ".so";
#endif
}

// Ordered runtime shared-library probe paths: optional env override, beside the executable, then macOS
// Contents/Frameworks/ inside an .app bundle.
inline std::vector<std::filesystem::path> RuntimeLibraryCandidates(const std::filesystem::path& base,
                                                                   const std::string& filename,
                                                                   const std::string& env_override = {}) {
  std::vector<std::filesystem::path> out;
  if (!env_override.empty()) out.emplace_back(env_override);
  const std::filesystem::path base_dir = CleanDir(base);
  if (!base_dir.empty()) {
    out.push_back(base_dir / filename);
#ifdef __APPLE__
    out.push_back(base_dir.parent_path() / "Frameworks" / filename);
#endif
  }
  return out;
}

inline std::string ResolveRuntimeLibrary(const std::string& given, const std::filesystem::path& base,
                                         const std::string& filename, const std::string& env_override = {}) {
  if (!given.empty()) return given;
  if (!env_override.empty()) return env_override;
  const std::vector<std::filesystem::path> candidates = RuntimeLibraryCandidates(base, filename);
  std::error_code ec;
  for (const auto& p : candidates)
    if (std::filesystem::exists(p, ec)) return p.string();
  return candidates.empty() ? filename : candidates.front().string();
}

inline std::filesystem::path ResolveSystemDir(const std::string& explicit_dir, const std::filesystem::path& base,
                                              const std::filesystem::path& udir, bool userdata_given,
                                              const std::filesystem::path& bundled_system_dir = {}) {
  std::error_code ec;
  if (!explicit_dir.empty()) {
    const std::filesystem::path abs = std::filesystem::absolute(explicit_dir, ec);
    const std::filesystem::path out = ec ? std::filesystem::path(explicit_dir) : abs;
    std::filesystem::create_directories(out, ec);
    return out;
  }
#ifdef _WIN32
  (void)userdata_given;
  (void)bundled_system_dir;
  const std::filesystem::path candidate = CleanDir(base) / "system";
  std::filesystem::create_directories(candidate, ec);
  if (!ec && std::filesystem::is_directory(candidate, ec)) return candidate;
#else
  if (!userdata_given) {
    // Never create system/ inside a macOS .app bundle (Contents/Resources or Contents/MacOS).
    if (MacAppBundleRootFromDir(base).empty()) {
      const std::filesystem::path candidate = CleanDir(base) / "system";
      std::filesystem::create_directories(candidate, ec);
      if (!ec && ::access(candidate.c_str(), W_OK) == 0) return candidate;
    } else {
      std::filesystem::path out = bundled_system_dir;
      if (out.empty()) {
        const std::filesystem::path clean_udir = CleanDir(udir);
        out = (clean_udir.filename() == "userdata" && clean_udir.has_parent_path())
                  ? clean_udir.parent_path() / "system"
                  : clean_udir / "system";
      }
      std::filesystem::create_directories(out, ec);
      if (!ec && ::access(out.c_str(), W_OK) == 0) return out;
    }
  }
#endif
  const std::filesystem::path fallback = udir / "system";
  ec.clear();
  std::filesystem::create_directories(fallback, ec);
#ifndef _WIN32
  if (ec || ::access(fallback.c_str(), W_OK) != 0)
    std::fprintf(stderr, "warning: system directory is not writable: %s\n", fallback.string().c_str());
#endif
  return fallback;
}

inline std::vector<std::filesystem::path> GameSearchDirs(const std::filesystem::path& base,
                                                         const std::filesystem::path& cwd,
                                                         const char* roms_subdir,
                                                         const std::filesystem::path& exe_path = {},
                                                         const std::string& home_override = {}) {
  const AppPaths app = ResolveAppPaths(exe_path, base, cwd, home_override);
  const std::filesystem::path roms_rel = std::filesystem::path("roms") / roms_subdir;
  return BuildGameSearchDirs(app, cwd, {"game", roms_rel}, {roms_rel}, true);
}

inline std::string ReadFile(const std::filesystem::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return "";
  std::string s;
  char buf[8192];
  while (f) {
    f.read(buf, sizeof buf);
    if (f.gcount() > 0) s.append(buf, size_t(f.gcount()));
  }
  return s;
}

}  // namespace path_util
