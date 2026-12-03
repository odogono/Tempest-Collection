// path_util.h - small shared UTF-8 path, ASCII lowercase, and binary file helpers for the launcher and tools.
#pragma once

#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace path_util {

inline std::filesystem::path CleanDir(const std::filesystem::path& p) {
  if (p.empty()) return p;
  if (p.filename().empty() && p.has_parent_path()) return p.parent_path();
  return p;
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
                                              const std::filesystem::path& udir, bool userdata_given) {
  std::error_code ec;
  if (!explicit_dir.empty()) {
    const std::filesystem::path abs = std::filesystem::absolute(explicit_dir, ec);
    const std::filesystem::path out = ec ? std::filesystem::path(explicit_dir) : abs;
    std::filesystem::create_directories(out, ec);
    return out;
  }
#ifdef _WIN32
  (void)userdata_given;
  const std::filesystem::path candidate = CleanDir(base) / "system";
  std::filesystem::create_directories(candidate, ec);
  if (!ec && std::filesystem::is_directory(candidate, ec)) return candidate;
#else
  if (!userdata_given) {
    const std::filesystem::path candidate = CleanDir(base) / "system";
    std::filesystem::create_directories(candidate, ec);
    if (!ec && ::access(candidate.c_str(), W_OK) == 0) return candidate;
  }
#endif
  const std::filesystem::path fallback = udir / "system";
  std::filesystem::create_directories(fallback, ec);
  return fallback;
}

inline std::vector<std::filesystem::path> GameSearchDirs(const std::filesystem::path& base,
                                                         const std::filesystem::path& cwd,
                                                         const char* roms_subdir) {
  const std::filesystem::path base_dir = CleanDir(base);
  const std::filesystem::path parent = base_dir.parent_path();
  return {
      base_dir,
      base_dir / "game",
      cwd,
      cwd / "game",
      cwd / "roms" / roms_subdir,
      parent,
      parent / "game",
      parent / "roms" / roms_subdir,
  };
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
