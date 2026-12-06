// txk_persist.h - Core/game/firmware discovery, system dir resolution, and Prompt Patching helpers for txk.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "path_util.h"
#include "vita_pkg.h"

namespace txk_persist {

inline std::filesystem::path CleanDir(const std::filesystem::path& p) { return path_util::CleanDir(p); }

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
  return path_util::ResolveRuntimeLibrary(given, base, DefaultCoreFilename(), env_override);
}

inline std::filesystem::path ResolveSystemDir(const std::string& explicit_dir, const std::filesystem::path& base,
                                              const std::filesystem::path& udir, bool userdata_given) {
  return path_util::ResolveSystemDir(explicit_dir, base, udir, userdata_given);
}

inline std::filesystem::path ResolveSystemDir(const std::string& explicit_dir, const path_util::AppPaths& app,
                                              const std::filesystem::path& udir, bool userdata_given) {
  return path_util::ResolveSystemDir(explicit_dir, app.resources_dir, udir, userdata_given, app.system_dir);
}

inline std::vector<std::filesystem::path> GameSearchDirs(const path_util::AppPaths& app,
                                                         const std::filesystem::path& cwd) {
  const std::filesystem::path roms_rel = std::filesystem::path("roms") / "txk";
  return path_util::BuildGameSearchDirs(app, cwd, {"game", roms_rel}, {roms_rel}, true);
}

inline std::vector<std::filesystem::path> GameSearchDirs(const std::filesystem::path& base,
                                                         const std::filesystem::path& cwd) {
  return path_util::GameSearchDirs(base, cwd, "txk");
}

inline bool IsTxkTitleId(const std::string& id) { return id == "PCSB00494" || id == "PCSE00397"; }

// Read TITLE_ID from a PS Vita param.sfo ("\0PSF" table); returns empty if not a valid PSF or key absent.
inline std::string ReadParamSfoTitleId(const std::filesystem::path& sfo) {
  const std::string d = path_util::ReadFile(sfo);
  if (d.size() < 20 || d.compare(0, 4, "\x00PSF", 4) != 0) return {};
  auto u16 = [&](size_t off) -> uint32_t {
    return uint32_t(static_cast<uint8_t>(d[off])) | (uint32_t(static_cast<uint8_t>(d[off + 1])) << 8);
  };
  auto u32 = [&](size_t off) -> uint32_t { return u16(off) | (u16(off + 2) << 16); };
  const uint32_t key_tbl = u32(8), data_tbl = u32(12), count = u32(16);
  if (key_tbl > d.size() || data_tbl > d.size() || count > 4096) return {};
  for (uint32_t i = 0; i < count; ++i) {
    const size_t ent = 20 + size_t(i) * 16;
    if (ent + 16 > d.size()) break;
    const size_t k_off = size_t(key_tbl) + u16(ent);
    if (k_off >= d.size()) continue;
    const size_t k_len = strnlen(d.data() + k_off, d.size() - k_off);
    if (k_len == 8 && std::memcmp(d.data() + k_off, "TITLE_ID", 8) == 0) {
      const uint32_t v_len = u32(ent + 4);
      const size_t v_off = size_t(data_tbl) + u32(ent + 12);
      if (v_off >= d.size()) return {};
      const size_t max_n = std::min<size_t>(v_len, d.size() - v_off);
      return std::string(d.data() + v_off, strnlen(d.data() + v_off, max_n));
    }
  }
  return {};
}

inline bool HasTxkTitleLayout(const std::filesystem::path& dir) {
  const std::filesystem::path clean = CleanDir(dir);
  const std::string leaf = clean.filename().string();
  if (leaf.rfind(".import-", 0) == 0) return false;
  std::error_code ec;
  const std::filesystem::path sfo = clean / "sce_sys" / "param.sfo";
  if (!std::filesystem::exists(clean / "eboot.bin", ec) || !std::filesystem::exists(sfo, ec)) return false;
  const std::string sfo_id = ReadParamSfoTitleId(sfo);
  if (!sfo_id.empty()) return IsTxkTitleId(sfo_id);
  return IsTxkTitleId(leaf);
}

inline bool IsTxkVitaminDump(const std::filesystem::path& dir) {
  std::error_code ec;
  return HasTxkTitleLayout(dir) && std::filesystem::exists(dir / "sce_module" / "steroid.suprx", ec);
}

inline bool IsTxkUnpackedDir(const std::filesystem::path& dir) {
  std::error_code ec;
  // Ignore Vitamin dumps (Vita3K refuses sce_module/steroid.suprx).
  return HasTxkTitleLayout(dir) && !std::filesystem::exists(dir / "sce_module" / "steroid.suprx", ec);
}

// Find TxK: an unpacked TxK title folder (PCSE00397 / PCSB00494), else a TxK PSN Package (.pkg).
inline std::string FindGame(const std::string& given, const path_util::AppPaths& app,
                            const std::filesystem::path& cwd, const std::string& env_override = {}) {
  if (!given.empty()) return given;
  std::error_code ec;
  if (!env_override.empty() && std::filesystem::exists(path_util::Utf8Path(env_override), ec)) return env_override;
  const std::vector<std::filesystem::path> dirs = GameSearchDirs(app, cwd);
  for (const std::filesystem::path& d : dirs) {
    if (d.empty()) continue;
    for (auto& e : std::filesystem::directory_iterator(d, ec)) {
      if (e.is_directory(ec) && IsTxkUnpackedDir(e.path())) return path_util::PathUtf8(e.path());
    }
  }
  const std::filesystem::path pkg = vitapkg::FindTxK(dirs);
  return pkg.empty() ? std::string() : path_util::PathUtf8(pkg);
}

inline std::string FindGame(const std::string& given, const std::filesystem::path& base,
                            const std::filesystem::path& cwd, const std::string& env_override = {}) {
  return FindGame(given, path_util::ResolveAppPaths({}, base, cwd), cwd, env_override);
}

inline std::filesystem::path FindFirmwareDir(const std::string& explicit_dir, const path_util::AppPaths& app,
                                             const std::string& env_override = {}) {
  std::vector<std::filesystem::path> search;
  if (!explicit_dir.empty()) search.push_back(explicit_dir);
  if (!env_override.empty()) search.push_back(env_override);
  for (const auto& d : app.firmware_dirs) search.push_back(d);
  std::error_code ec;
  for (const std::filesystem::path& d : search)
    if (!d.empty() && std::filesystem::exists(d / "PSVUPDAT.PUP", ec)) return d;
  return {};
}

inline std::filesystem::path FindFirmwareDir(const std::string& explicit_dir, const std::filesystem::path& base,
                                             const std::filesystem::path& cwd, const std::string& env_override = {}) {
  return FindFirmwareDir(explicit_dir, path_util::ResolveAppPaths({}, base, cwd), env_override);
}

inline bool HasVitaFirmware(const std::filesystem::path& vita_dir, const path_util::AppPaths& app,
                            const std::string& env_override = {}) {
  std::error_code ec;
  return std::filesystem::exists(vita_dir / "vs0", ec) || !FindFirmwareDir("", app, env_override).empty();
}

// Link (or copy) Vita Firmware .pup files into system/vita3k/ under the names Vita3K reads (firmware.pup / font.pup).
inline bool PlaceFirmware(const std::filesystem::path& vita_dir, const std::string& explicit_dir,
                          const path_util::AppPaths& app, const std::string& env_override = {}) {
  const std::filesystem::path src = FindFirmwareDir(explicit_dir, app, env_override);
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

inline bool PlaceFirmware(const std::filesystem::path& vita_dir, const std::string& explicit_dir,
                          const std::filesystem::path& base, const std::filesystem::path& cwd,
                          const std::string& env_override = {}) {
  return PlaceFirmware(vita_dir, explicit_dir, path_util::ResolveAppPaths({}, base, cwd), env_override);
}

enum class PromptBtn { kNone, kCross, kCircle, kSquare, kTriangle, kSelect, kL, kR };
using PromptNameFn = std::function<std::string(PromptBtn, bool title_font)>;

// Prompt Patching: rewrite Vita button symbols using `name_fn`, fitting into `room` bytes; empty if it can't fit.
inline std::string NameGlyphs(const std::string& s, size_t room, const PromptNameFn& name_fn) {
  std::string out;
  for (char ch : s) {
    PromptBtn btn = PromptBtn::kNone;
    switch (static_cast<uint8_t>(ch)) {
      case 0x82: btn = PromptBtn::kTriangle; break;
      case 0x83: btn = PromptBtn::kSquare; break;
      case 0x84: btn = PromptBtn::kCross; break;
      case 0x85: btn = PromptBtn::kCircle; break;
      case 0x88: btn = PromptBtn::kL; break;
      case 0x89: btn = PromptBtn::kR; break;
    }
    const std::string name = btn != PromptBtn::kNone ? name_fn(btn, false) : "";
    out += name.empty() ? std::string(1, ch) : name;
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
  struct ExactPatch {
    const char* head;
    const char* word;
    const char* tail;
    PromptBtn btn;
    bool done = false;
  };
  std::vector<ExactPatch> patches = {
      {"_?PRESS ~7779", "SELECT", "_? FOR OPTIONS", PromptBtn::kSelect},
      {"~9999PRESS ", "SELECT", " TO CHANGE MODE", PromptBtn::kSelect},
      {"~9909PRESS _1START ~9909TO RESUME OR _3", "SELECT", " ~9909TO QUIT", PromptBtn::kSelect},
      // Level select, in the title font: '&' is its Cross symbol (elsewhere '&' is an ampersand, so only here).
      {"_1DIRECTIONAL BUTTONS SELECT LEVEL   ~7779", "&", "  _1BUTTON STARTS", PromptBtn::kCross},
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

// Scan guest memory ranges [0x81000000, 0x84000000) and apply binding-aware Prompt Patching.
inline int ApplyPromptPatches(PromptPatchState& st, ReadFn rd, WriteFn wr, RangeFn next, const PromptNameFn& name_fn,
                              const char* mode_label = "Xbox") {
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
      const std::string from = std::string(p.head) + p.word + p.tail;
      const std::string want = std::string(1, '\0') + from + '\0';   // whole string: terminator before and after
      auto it = std::search(buf.begin(), buf.end(), want.begin(), want.end(), eq);
      if (it == buf.end()) continue;
      found_here = true;
      p.done = true;
      const uint32_t addr = at + uint32_t(it - buf.begin()) + 1;
      const std::string name = name_fn(p.btn, true);
      std::string out = std::string(p.head) + name + p.tail;
      if (name.empty() || name == p.word) continue;   // (says it already)
      if (out.size() > from.size()) {
        std::fprintf(stderr, "prompts: no room for %s at %08X\n", name.c_str(), addr);
        continue;
      }
      out.resize(from.size(), '\0');
      st.originals.push_back({addr, from});
      const bool ok = wr(addr, out.data(), out.size()) == out.size();
      if (ok) ++total_written;
      std::fprintf(stderr, "prompts: %s at %08X: %.48s\n", ok ? "rewritten" : "write failed", addr, out.c_str());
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
      std::string out = NameGlyphs(text, text.size(), name_fn);
      if (out.empty()) { std::fprintf(stderr, "prompts: no room in a text at %08zX\n", at + s); continue; }
      if (out == text) continue;
      out.resize(text.size(), '\0');
      st.originals.push_back({at + uint32_t(s), text});
      if (wr(at + uint32_t(s), out.data(), out.size()) == out.size()) {
        ++glyph_texts;
        ++total_written;
      }
    }
    std::fprintf(stderr, "prompts: button symbols named in %d texts (%s)\n", glyph_texts, mode_label);
  }
  return total_written;
}

inline int RestorePromptOriginals(PromptPatchState& st, WriteFn wr, const char* next_mode_label = "PlayStation") {
  int n = 0;
  for (const auto& [addr, bytes] : st.originals)
    if (wr && wr(addr, bytes.data(), bytes.size()) == bytes.size()) ++n;
  std::fprintf(stderr, "prompts: %d of %zu texts put back (%s prompts next)\n", n, st.originals.size(),
               next_mode_label);
  st.originals.clear();
  return n;
}

}  // namespace txk_persist
