// txk_persist.h - Core/game/firmware discovery, system dir resolution, and Prompt Patching helpers for txk.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "vita_pkg.h"

namespace txk_persist {

inline std::filesystem::path CleanDir(const std::filesystem::path& p) {
  if (p.empty()) return p;
  if (p.filename().empty() && p.has_parent_path()) return p.parent_path();
  return p;
}

inline const char* DefaultCoreFilename() {
#if defined(__APPLE__)
  return "vita3k_libretro.dylib";
#elif defined(_WIN32)
  return "vita3k_libretro.dll";
#else
  return "vita3k_libretro.so";
#endif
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

inline std::filesystem::path ResolveSystemDir(const std::string& explicit_dir, const std::filesystem::path& base,
                                              const std::filesystem::path& udir, bool userdata_given) {
  std::error_code ec;
  if (!explicit_dir.empty()) {
    const std::filesystem::path p = std::filesystem::absolute(explicit_dir, ec);
    const std::filesystem::path out = ec ? std::filesystem::path(explicit_dir) : p;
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
                                                         const std::filesystem::path& cwd) {
  const std::filesystem::path base_dir = CleanDir(base);
  const std::filesystem::path parent = base_dir.parent_path();
  return {
      base_dir,
      base_dir / "game",
      cwd,
      cwd / "game",
      cwd / "roms" / "txk",
      parent,
      parent / "game",
      parent / "roms" / "txk",
  };
}

// Find TxK: an unpacked title folder (PCS* holding eboot.bin and sce_sys/param.sfo), else a PSN Package (.pkg).
inline std::string FindGame(const std::string& given, const std::filesystem::path& base,
                            const std::filesystem::path& cwd, const std::string& env_override = {}) {
  if (!given.empty()) return given;
  std::error_code ec;
  if (!env_override.empty() && std::filesystem::exists(env_override, ec)) return env_override;
  const std::vector<std::filesystem::path> dirs = GameSearchDirs(base, cwd);
  for (const std::filesystem::path& d : dirs) {
    if (d.empty()) continue;
    for (auto& e : std::filesystem::directory_iterator(d, ec)) {
      if (e.is_directory(ec) && std::filesystem::exists(e.path() / "eboot.bin", ec) &&
          std::filesystem::exists(e.path() / "sce_sys" / "param.sfo", ec) &&
          e.path().filename().string().rfind("PCS", 0) == 0)
        return e.path().string();
    }
  }
  const std::filesystem::path pkg = vitapkg::FindTxK(dirs);
  return pkg.empty() ? std::string() : pkg.string();
}

inline std::filesystem::path FindFirmwareDir(const std::string& explicit_dir, const std::filesystem::path& base,
                                             const std::filesystem::path& cwd, const std::string& env_override = {}) {
  const std::filesystem::path base_dir = CleanDir(base);
  const std::filesystem::path parent = base_dir.parent_path();
  std::vector<std::filesystem::path> search;
  if (!explicit_dir.empty()) search.push_back(explicit_dir);
  if (!env_override.empty()) search.push_back(env_override);
  search.push_back(base_dir / "vita_firmware");
  if (!cwd.empty()) {
    search.push_back(cwd / "vita_firmware");
    search.push_back(cwd / "roms" / "vita_firmware");
  }
  if (!parent.empty()) {
    search.push_back(parent / "vita_firmware");
    search.push_back(parent / "roms" / "vita_firmware");
  }
  std::error_code ec;
  for (const std::filesystem::path& d : search)
    if (!d.empty() && std::filesystem::exists(d / "PSVUPDAT.PUP", ec)) return d;
  return {};
}

// Link (or copy) Vita Firmware .pup files into system/vita3k/ under the names Vita3K reads (firmware.pup / font.pup).
inline bool PlaceFirmware(const std::filesystem::path& vita_dir, const std::string& explicit_dir,
                          const std::filesystem::path& base, const std::filesystem::path& cwd,
                          const std::string& env_override = {}) {
  const std::filesystem::path src = FindFirmwareDir(explicit_dir, base, cwd, env_override);
  if (src.empty()) return false;
  std::error_code ec;
  std::filesystem::create_directories(vita_dir, ec);
  bool linked_any = false;
  const std::pair<const char*, const char*> parts[] = {{"PSVUPDAT.PUP", "firmware.pup"}, {"PSP2UPDAT.PUP", "font.pup"}};
  for (auto [from, to] : parts) {
    ec.clear();
    if (!std::filesystem::exists(src / from, ec) || std::filesystem::exists(vita_dir / to, ec)) continue;
    std::filesystem::create_hard_link(src / from, vita_dir / to, ec);
    if (ec) {
      ec.clear();
      std::filesystem::copy_file(src / from, vita_dir / to, ec);
    }
    if (!ec) linked_any = true;
    std::fprintf(stderr, "firmware: %s -> %s%s\n", from, (vita_dir / to).string().c_str(), ec ? " (failed)" : "");
  }
  return linked_any || std::filesystem::exists(vita_dir / "firmware.pup", ec);
}

// Prompt Patching: rewrite Vita button symbols into Xbox names, fitting into `room` bytes; empty if it can't fit.
inline std::string XboxGlyphs(const std::string& s, size_t room) {
  std::string out;
  for (char ch : s) {
    switch (static_cast<uint8_t>(ch)) {
      case 0x82: out += 'Y'; break;
      case 0x83: out += 'X'; break;
      case 0x84: out += 'A'; break;
      case 0x85: out += 'B'; break;
      case 0x88: out += "LT"; break;
      case 0x89: out += "RT"; break;
      default: out += ch;
    }
  }
  while (out.size() > room) {   // drop the last colour code (~9xxx)
    size_t at = std::string::npos;
    for (size_t i = out.size(); i-- > 0;)
      if (out[i] == '~' && i + 5 <= out.size() && out[i + 1] == '9') { at = i; break; }
    if (at == std::string::npos) return "";
    out.erase(at, 5);
  }
  return out;
}

using ReadFn = size_t (*)(uint32_t, void*, size_t);
using WriteFn = size_t (*)(uint32_t, const void*, size_t);
using RangeFn = uint32_t (*)(uint32_t, uint32_t*);

struct PromptPatchState {
  struct ExactPatch { std::string from, to; bool done = false; };
  std::vector<ExactPatch> patches = {
      {"_?PRESS ~7779SELECT_? FOR OPTIONS", "_?PRESS ~7779LB_? FOR OPTIONS"},
      {"~9999PRESS SELECT TO CHANGE MODE", "~9999PRESS LB TO CHANGE MODE"},
      {"~9909PRESS _1START ~9909TO RESUME OR _3SELECT ~9909TO QUIT",
       "~9909PRESS _1START ~9909TO RESUME OR _3LB ~9909TO QUIT"},
      // Level select, in the title font: '&' is its Cross symbol (elsewhere '&' is an ampersand, so only here).
      {"_1DIRECTIONAL BUTTONS SELECT LEVEL   ~7779&  _1BUTTON STARTS",
       "_1DIRECTIONAL BUTTONS SELECT LEVEL   ~7779A  _1BUTTON STARTS"},
  };
  bool glyphs_done = false;
  int tries = 0;
  int epoch = 0;
  std::vector<std::pair<uint32_t, std::string>> originals;   // (guest address, bytes before our write)

  void Reset(int new_epoch) {
    epoch = new_epoch;
    tries = 0;
    glyphs_done = false;
    for (auto& p : patches) p.done = false;
    originals.clear();
  }

  bool AllDone() const {
    bool all = glyphs_done;
    for (const auto& p : patches) all &= p.done;
    return all;
  }
};

// Scan guest memory ranges [0x81000000, 0x84000000) and apply Prompt Patching (returns count of newly patched texts).
inline int ApplyPromptPatches(PromptPatchState& st, ReadFn rd, WriteFn wr, RangeFn next) {
  if (!rd || !wr || !next) {
    st.tries = 30;
    std::fprintf(stderr, "prompts: the core can't write guest memory\n");
    return 0;
  }
  ++st.tries;
  auto eq = [](uint8_t a, char b) { return a == static_cast<uint8_t>(b); };   // bytes (the symbols are >= 0x80)
  std::vector<uint8_t> buf;
  uint32_t len = 0;
  int total_written = 0;
  int glyph_texts = 0;
  for (uint32_t at = next(0x81000000u, &len); at && at < 0x84000000u; at = next(at + len, &len)) {
    if (len > (64u << 20)) continue;
    buf.resize(len);
    rd(at, buf.data(), len);
    bool found_here = false;
    for (auto& p : st.patches) {
      if (p.done) continue;
      const std::string want = std::string(1, '\0') + p.from + '\0';   // whole string: terminator before and after
      auto it = std::search(buf.begin(), buf.end(), want.begin(), want.end(), eq);
      if (it == buf.end()) continue;
      const uint32_t addr = at + uint32_t(it - buf.begin()) + 1;
      std::string out = p.to;
      out.resize(p.from.size(), '\0');
      st.originals.push_back({addr, p.from});
      p.done = wr(addr, out.data(), out.size()) == out.size();
      if (p.done) ++total_written;
      found_here = true;
      std::fprintf(stderr, "prompts: %s at %08X: %.40s\n", p.done ? "rewritten" : "write failed", addr, p.to.c_str());
    }
    // The symbols: in the range that holds the game's texts (where the SELECT prompts are), once.
    if (st.glyphs_done || !found_here) continue;
    st.glyphs_done = true;
    for (size_t i = 0; i < buf.size(); ++i) {
      const uint8_t c = buf[i];
      if (!(c == 0x82 || c == 0x83 || c == 0x84 || c == 0x85 || c == 0x88 || c == 0x89)) continue;
      size_t s = i, e = i;
      while (s > 0 && buf[s - 1]) --s;
      while (e < buf.size() && buf[e]) ++e;
      const std::string text(reinterpret_cast<const char*>(buf.data() + s), e - s);
      i = e;   // next text
      bool is_text = text.find("utton") != std::string::npos;   // "button" / "Button": a prompt, not other data
      for (char ch : text) {
        const uint8_t u = static_cast<uint8_t>(ch);
        if (!(u == '\n' || (u >= 0x20 && u < 0x7F) || (u >= 0x80 && u <= 0x89))) is_text = false;
      }
      if (!is_text) continue;
      std::string out = XboxGlyphs(text, text.size());
      if (out.empty()) { std::fprintf(stderr, "prompts: no room in a text at %08zX\n", at + s); continue; }
      out.resize(text.size(), '\0');
      st.originals.push_back({at + uint32_t(s), text});
      if (wr(at + uint32_t(s), out.data(), out.size()) == out.size()) {
        ++glyph_texts;
        ++total_written;
      }
    }
    std::fprintf(stderr, "prompts: button symbols named in %d texts\n", glyph_texts);
  }
  return total_written;
}

inline int RestorePromptOriginals(PromptPatchState& st, WriteFn wr) {
  int n = 0;
  for (const auto& [addr, bytes] : st.originals)
    if (wr && wr(addr, bytes.data(), bytes.size()) == bytes.size()) ++n;
  std::fprintf(stderr, "prompts: %d of %zu texts put back (PlayStation prompts)\n", n, st.originals.size());
  st.originals.clear();
  return n;
}

}  // namespace txk_persist
