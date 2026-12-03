// path_util.h - small shared UTF-8 path, ASCII lowercase, and binary file helpers for the launcher and tools.
#pragma once

#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>

namespace path_util {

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
