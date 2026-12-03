// t81_persist.h - MAME Save State persistence, ROM CRC verification, core/ROM discovery, and spinner math for t81.
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "atomic_file.h"

namespace t81_persist {

inline std::filesystem::path CleanDir(const std::filesystem::path& p) {
  if (p.empty()) return p;
  if (p.filename().empty() && p.has_parent_path()) return p.parent_path();
  return p;
}

inline const char* DefaultCoreFilename() {
#if defined(__APPLE__)
  return "tempest_libretro.dylib";
#elif defined(_WIN32)
  return "tempest_libretro.dll";
#else
  return "tempest_libretro.so";
#endif
}

inline bool FileMtime(const std::filesystem::path& p, std::time_t* out) {
#ifdef _WIN32
  std::error_code ec;
  auto ft = std::filesystem::last_write_time(p, ec);
  if (ec) return false;
  auto t = std::chrono::clock_cast<std::chrono::system_clock>(ft);
  *out = std::chrono::system_clock::to_time_t(t);
  return true;
#else
  struct stat st {};
  if (::stat(p.c_str(), &st) != 0) return false;
  *out = st.st_mtime;
  return true;
#endif
}

inline std::filesystem::path StatePath(const std::filesystem::path& dir, const std::string& set, int slot) {
  const std::string prefix = set == "tempest" ? "" : set + "_";
  return dir / "states" / ("t81_" + prefix + "slot" + std::to_string(slot) + ".state");
}

inline std::string SlotInfo(const std::filesystem::path& dir, const std::string& set, int slot_num) {
  std::error_code ec;
  const auto p = StatePath(dir, set, slot_num);
  const std::string slot = "slot " + std::to_string(slot_num);
  if (!std::filesystem::exists(p, ec)) return slot + ": empty";
  std::time_t tt = 0;
  if (!FileMtime(p, &tt)) return slot + ": saved";
  std::tm tm_buf{};
#ifdef _WIN32
  if (localtime_s(&tm_buf, &tt) != 0) return slot + ": saved";
#else
  if (!localtime_r(&tt, &tm_buf)) return slot + ": saved";
#endif
  char buf[64];
  if (std::strftime(buf, sizeof buf, "%d %b %H:%M", &tm_buf) == 0) return slot + ": saved";
  return slot + ": " + buf;
}

inline bool SaveStateBytes(const std::filesystem::path& path, const void* data, size_t size,
                           std::string* err = nullptr) {
  if (!data || size == 0) {
    if (err) *err = "core returned empty state";
    return false;
  }
  std::string msg;
  const atomic_file::WriteResult res = atomic_file::WriteDetailed(path, data, size, &msg);
  if (res != atomic_file::WriteResult::kOk) {
    if (err) *err = msg;
    return false;
  }
  if (err) err->clear();
  return true;
}

inline bool LoadStateBytes(const std::filesystem::path& path, std::vector<uint8_t>& out) {
  out.clear();
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign((std::istreambuf_iterator<char>(f)), {});
  return !out.empty();
}

inline std::string VersionPath(const std::string& tempest_zip, const std::string& set) {
  return (std::filesystem::path(tempest_zip).parent_path() / (set + ".zip")).string();
}

// The CRC32s in a zip's central directory (empty when it isn't one).
inline std::vector<uint32_t> ZipCrcs(const std::filesystem::path& zip) {
  std::vector<uint32_t> out;
  std::ifstream f(zip, std::ios::binary);
  if (!f) return out;
  std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
  auto u16 = [&](size_t i) { return uint32_t(d[i] | (d[i + 1] << 8)); };
  auto u32 = [&](size_t i) { return u16(i) | (u16(i + 2) << 16); };
  size_t eocd = std::string::npos;
  for (size_t i = d.size() >= 22 ? d.size() - 22 : 0; i + 22 <= d.size() && i != size_t(-1); --i)
    if (u32(i) == 0x06054b50) { eocd = i; break; }
  if (eocd == std::string::npos) return out;
  size_t p = u32(eocd + 16);
  for (uint32_t n = u16(eocd + 10); n > 0 && p + 46 <= d.size() && u32(p) == 0x02014b50; --n) {
    out.push_back(u32(p + 16));
    p += 46 + u16(p + 28) + u16(p + 30) + u16(p + 32);
  }
  return out;
}

// Are a version's ROMs present (by CRC, MAME's driver tempest.cpp)? In tempest.zip (merged set) or <set>.zip (split).
// MAME can't be asked directly: a set with missing files is a fatal error it doesn't recover from.
inline bool VersionPresent(const std::string& tempest_zip, const std::string& set, bool log_missing = true) {
  std::vector<uint32_t> need = {0x5903af03, 0x8b04f921, 0x2af82e87, 0xb31f6e24, 0x8119b847, 0x09f5a4d5, 0x823b61ae,
                                0x276eadd5};
  if (set == "tempest") {
    need.insert(need.end(), {0x1d0cc503, 0xc88e3524, 0xa4b2ce3f, 0x65a9a9f9, 0xde4e9e34, 0x9995256d});
  } else if (set == "temptube") {
    need.insert(need.end(), {0x65d61fe7, 0x11077375, 0xf3e2827a, 0xaeb0f7e9, 0xef2eb645, 0xcefb03f0, 0xa4de050f,
                             0x35619648, 0x73d38e47, 0x707bd5c3, 0x29f7e937, 0xc16ec351});
  } else {
    return false;
  }
  std::vector<uint32_t> have = ZipCrcs(tempest_zip);
  const std::vector<uint32_t> own = ZipCrcs(VersionPath(tempest_zip, set));
  have.insert(have.end(), own.begin(), own.end());
  for (uint32_t c : need) {
    if (std::find(have.begin(), have.end(), c) == have.end()) {
      if (log_missing) std::fprintf(stderr, "version %s: a ROM with CRC %08x is missing\n", set.c_str(), c);
      return false;
    }
  }
  return true;
}

inline std::string ResolveCorePath(const std::string& given, const std::filesystem::path& base,
                                   const std::string& env_override = {}) {
  if (!given.empty()) return given;
  if (!env_override.empty()) return env_override;
  const std::filesystem::path base_dir = CleanDir(base);
  const char* core_name = DefaultCoreFilename();
  std::error_code ec;
  const std::filesystem::path beside = base_dir / core_name;
  if (std::filesystem::exists(beside, ec)) return beside.string();
#ifdef __APPLE__
  // macOS .app bundles place dynamic libraries under Contents/Frameworks/.
  const std::filesystem::path frameworks = base_dir.parent_path() / "Frameworks" / core_name;
  if (std::filesystem::exists(frameworks, ec)) return frameworks.string();
#endif
  return beside.string();
}

inline std::string FindRomset(const std::string& given, const std::filesystem::path& base,
                              const std::filesystem::path& cwd, const std::string& env_override = {}) {
  if (!given.empty()) return given;
  std::error_code ec;
  if (!env_override.empty() && std::filesystem::exists(env_override, ec)) return env_override;
  const std::filesystem::path base_dir = CleanDir(base);
  const std::filesystem::path parent = base_dir.parent_path();
  const std::vector<std::filesystem::path> dirs = {
      base_dir,
      base_dir / "game",
      cwd,
      cwd / "game",
      cwd / "roms" / "tempest",
      parent,
      parent / "game",
      parent / "roms" / "tempest",
  };
  for (const auto& d : dirs) {
    if (d.empty()) continue;
    const auto p = d / "tempest.zip";
    if (std::filesystem::exists(p, ec)) return p.string();
  }
  return {};
}

inline std::filesystem::path ResolveSystemDir(const std::filesystem::path& base, const std::filesystem::path& udir,
                                              bool userdata_given) {
  std::error_code ec;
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

// Spinner accumulator combining gamepad stick / d-pad / arrow keys with real relative mouse / trackpad deltas.
struct Spinner {
  double stick_carry = 0.0;
  double mouse_carry = 0.0;

  void Reset() {
    stick_carry = 0.0;
    mouse_carry = 0.0;
  }

  int Step(float stick_x, bool left, bool right, double spinner_speed, float mouse_dx, double mouse_speed) {
    float x = std::fabs(stick_x) < 0.15f ? 0.f : stick_x;
    if (x != 0.f) x = (x > 0 ? 1.f : -1.f) * std::pow((std::fabs(x) - 0.15f) / 0.85f, 1.5f);
    if (left) x = -1.f;
    if (right) x = 1.f;
    int d_stick = 0;
    if (x == 0.f) {
      stick_carry = 0.0;
    } else {
      const double want = x * 4.8 * spinner_speed + stick_carry;
      d_stick = int(want);  // toward zero; remainder waits for next frame
      stick_carry = want - d_stick;
    }

    int d_mouse = 0;
    if (mouse_speed <= 0.0) {
      mouse_carry = 0.0;
    } else if (mouse_dx != 0.f) {
      if ((mouse_dx > 0.f && mouse_carry < 0.0) || (mouse_dx < 0.f && mouse_carry > 0.0)) mouse_carry = 0.0;
      const double want = double(mouse_dx) * mouse_speed + mouse_carry;
      d_mouse = int(want);
      mouse_carry = want - d_mouse;
    }
    return d_stick + d_mouse;
  }
};

}  // namespace t81_persist
