// t2k_persist.h - Cartridge EEPROM and Jaguar Save State persistence for Tempest 2000.
#pragma once

#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "atomic_file.h"
#include "host.h"

namespace t2k_persist {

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

// Cartridge EEPROM (high scores, keys, options) lives in userdata/tempest2000.eeprom.
// Written when changed (checked every second) and at exit; the previous file is kept as .bak.
struct Eeprom {
  std::filesystem::path path;
  std::vector<uint8_t> last;
  std::string last_err;

  void Load(const std::filesystem::path& dir) {
    path = dir / "tempest2000.eeprom";
    last_err.clear();
    size_t n = 0;
    uint8_t* mem = host::SaveRam(&n);
    // No file yet: keep the core's all-zero buffer. Not 0xFF like a factory-blank chip: the game's eepromsave
    // only writes words that differ from its copy (zero when the chip was invalid), so from an all-ones chip
    // the first save leaves stale words, the next boot fails the checksum and resets the settings.
    std::ifstream f(path, std::ios::binary);
    if (mem && n && f) {
      std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
      if (d.size() == n) std::memcpy(mem, d.data(), n);
      else std::fprintf(stderr, "eeprom: %s is %zu bytes, expected %zu - not loaded\n", path.string().c_str(),
                        d.size(), n);
    }
    if (mem && n) last.assign(mem, mem + n);
  }

  bool SaveIfChanged(std::string* err = nullptr) {
    size_t n = 0;
    uint8_t* mem = host::SaveRam(&n);
    if (!mem || !n || (last.size() == n && std::memcmp(last.data(), mem, n) == 0)) return true;
    std::string msg;
    const atomic_file::WriteResult res = atomic_file::WriteWithBackupDetailed(path, mem, n, &msg);
    if (res != atomic_file::WriteResult::kOk) {
      if (msg != last_err) {
        std::fprintf(stderr, "eeprom: save %s failed: %s\n", path.string().c_str(), msg.c_str());
        last_err = msg;
      }
      if (err) *err = msg;
      return false;
    }
    last_err.clear();
    last.assign(mem, mem + n);
    if (err) err->clear();
    return true;
  }
};

inline std::filesystem::path StatePath(const std::filesystem::path& dir, int slot) {
  return dir / "states" / ("slot" + std::to_string(slot) + ".state");
}

inline std::string SlotInfo(const std::filesystem::path& dir, int slot_num) {
  std::error_code ec;
  auto p = StatePath(dir, slot_num);
  std::string slot = "slot " + std::to_string(slot_num);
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

inline bool SaveStateSlot(const std::filesystem::path& dir, int slot, std::string* err = nullptr) {
  auto st = host::SaveState();
  if (st.empty()) {
    if (err) *err = "core returned empty state";
    std::fprintf(stderr, "state: slot %d save failed: core returned empty state\n", slot);
    return false;
  }
  std::string msg;
  const atomic_file::WriteResult res = atomic_file::WriteDetailed(StatePath(dir, slot), st.data(), st.size(), &msg);
  if (res != atomic_file::WriteResult::kOk) {
    std::fprintf(stderr, "state: slot %d save failed: %s\n", slot, msg.c_str());
    if (err) *err = msg;
    return false;
  }
  if (err) err->clear();
  return true;
}

inline bool LoadStateSlot(const std::filesystem::path& dir, int slot) {
  std::ifstream f(StatePath(dir, slot), std::ios::binary);
  if (!f) return false;
  std::vector<uint8_t> st((std::istreambuf_iterator<char>(f)), {});
  return !st.empty() && host::LoadState(st);
}

}  // namespace t2k_persist
