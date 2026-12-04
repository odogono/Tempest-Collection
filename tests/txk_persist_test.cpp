// txk_persist_test.cpp - unit tests for vita_pkg.h, txk_persist.h path discovery, and Prompt Patching round-trip.
#include "txk_persist.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int g_fails = 0;

#define CHECK(cond)                                                                                     \
  do {                                                                                                  \
    if (!(cond)) {                                                                                      \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                              \
      ++g_fails;                                                                                        \
    }                                                                                                   \
  } while (0)

struct TempDir {
  fs::path path;
  explicit TempDir(const char* tag) {
    static std::mt19937_64 rng{std::random_device{}()};
#ifdef _WIN32
    const unsigned long pid = static_cast<unsigned long>(_getpid());
#else
    const unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
    path = fs::temp_directory_path() /
           (std::string("txk_persist_test_") + tag + "_" + std::to_string(pid) + "_" + std::to_string(rng()));
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path, ec);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

void WriteBytes(const fs::path& p, const std::string& data) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::ofstream f(p, std::ios::binary);
  f.write(data.data(), std::streamsize(data.size()));
}

void WriteFakeParamSfo(const fs::path& p, const std::string& title_id) {
  auto put16 = [](std::string& b, size_t off, uint16_t v) {
    b[off] = char(v & 0xFF);
    b[off + 1] = char((v >> 8) & 0xFF);
  };
  auto put32 = [](std::string& b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[off + i] = char((v >> (8 * i)) & 0xFF);
  };
  const std::string key = "TITLE_ID";
  const uint32_t key_tbl = 20 + 16;
  const uint32_t data_tbl = key_tbl + uint32_t(key.size() + 1);
  const uint32_t data_len = uint32_t(title_id.size() + 1);
  std::string buf(data_tbl + data_len, '\0');
  buf[0] = '\0';
  buf[1] = 'P';
  buf[2] = 'S';
  buf[3] = 'F';
  put32(buf, 8, key_tbl);
  put32(buf, 12, data_tbl);
  put32(buf, 16, 1);
  put16(buf, 20, 0);        // key offset
  put16(buf, 22, 0x0204);   // UTF-8 string
  put32(buf, 24, data_len);
  put32(buf, 28, data_len);
  put32(buf, 32, 0);        // data offset
  std::memcpy(buf.data() + key_tbl, key.data(), key.size());
  std::memcpy(buf.data() + data_tbl, title_id.data(), title_id.size());
  WriteBytes(p, buf);
}

void WriteFakePkg(const fs::path& p, const std::string& content_id) {
  std::string buf(0x60, '\0');
  buf[0] = 0x7F;
  buf[1] = 'P';
  buf[2] = 'K';
  buf[3] = 'G';
  buf[6] = 0;
  buf[7] = 2;
  std::memcpy(buf.data() + 0x30, content_id.data(), std::min<size_t>(content_id.size(), 0x24));
  WriteBytes(p, buf);
}

void WriteFakeRif(const fs::path& p, const std::string& content_id) {
  std::string buf(512, '\0');
  std::memcpy(buf.data() + 0x10, content_id.data(), std::min<size_t>(content_id.size(), 0x30));
  WriteBytes(p, buf);
}

void TestVitaPkgAndLicence() {
  TempDir tmp("pkg");
  const fs::path usa_pkg = tmp.path / "random_usa_pkg_name.pkg";
  const fs::path eu_pkg = tmp.path / "random_eu_pkg_name.pkg";
  const fs::path other_pkg = tmp.path / "other_game.pkg";
  const std::string usa_cid = "UP4461-PCSE00397_00-LLAMASOFTTXK0001";
  const std::string eu_cid = "EP4461-PCSB00494_00-LLAMASOFTTXK0001";
  const std::string other_cid = "UP0001-PCSE99999_00-OTHERGAME0000001";

  WriteFakePkg(usa_pkg, usa_cid);
  WriteFakePkg(eu_pkg, eu_cid);
  WriteFakePkg(other_pkg, other_cid);

  vitapkg::Info info;
  CHECK(vitapkg::ReadInfo(usa_pkg, &info));
  CHECK(info.content_id == usa_cid);
  CHECK(info.title_id == "PCSE00397");
  CHECK(vitapkg::IsTxK(info));

  CHECK(vitapkg::ReadInfo(eu_pkg, &info));
  CHECK(info.content_id == eu_cid);
  CHECK(info.title_id == "PCSB00494");
  CHECK(vitapkg::IsTxK(info));

  CHECK(vitapkg::ReadInfo(other_pkg, &info));
  CHECK(!vitapkg::IsTxK(info));

  // Lone .zrif under another filename (No-Intro style): detected without prepare, staged to <stem>.zrif with prepare.
  const fs::path eu_dir = tmp.path / "eu_only";
  const fs::path eu_pkg2 = eu_dir / "ABCDEF123456.pkg";
  WriteFakePkg(eu_pkg2, eu_cid);
  WriteBytes(eu_dir / "txk_eu_key.zrif", "KO5ifR1dQ+FAKE_ZRIF_KEY\n");

  const fs::path found_pkg = vitapkg::FindTxK({eu_dir}, &info);
  CHECK(found_pkg == eu_pkg2);
  CHECK(info.title_id == "PCSB00494");

  const fs::path vita_dir = tmp.path / "system" / "vita3k";
  const fs::path lic_no_prep = vitapkg::FindLicence(eu_pkg2, info, vita_dir, false);
  CHECK(lic_no_prep == eu_dir / "txk_eu_key.zrif");
  CHECK(!fs::exists(eu_dir / "ABCDEF123456.zrif"));

  const fs::path lic_prep = vitapkg::FindLicence(eu_pkg2, info, vita_dir, true);
  CHECK(lic_prep == eu_dir / "ABCDEF123456.zrif");
  CHECK(fs::exists(eu_dir / "ABCDEF123456.zrif"));

  // Installed .rif in system/vita3k/ux0/license/<title>/<cid>.rif takes precedence.
  const fs::path installed_rif = vita_dir / "ux0" / "license" / "PCSB00494" / (eu_cid + ".rif");
  WriteFakeRif(installed_rif, eu_cid);
  CHECK(vitapkg::FindLicence(eu_pkg2, info, vita_dir, false) == installed_rif);

  // work.bin matching content ID works when no .zrif / installed .rif exists.
  const fs::path wb_dir = tmp.path / "workbin_case";
  const fs::path wb_pkg = wb_dir / "txk.pkg";
  WriteFakePkg(wb_pkg, usa_cid);
  WriteFakeRif(wb_dir / "work.bin", usa_cid);
  CHECK(vitapkg::ReadInfo(wb_pkg, &info));
  CHECK(vitapkg::FindLicence(wb_pkg, info, tmp.path / "empty_vita", false) == wb_dir / "work.bin");

  // Missing licence returns empty path.
  const fs::path nolic_dir = tmp.path / "nolic_case";
  const fs::path nolic_pkg = nolic_dir / "txk.pkg";
  WriteFakePkg(nolic_pkg, usa_cid);
  CHECK(vitapkg::FindLicence(nolic_pkg, info, tmp.path / "empty_vita", false).empty());

  // AppleDouble (._*) files beside a No-Intro .pkg + other-named .zrif must not break lone-.zrif discovery.
  const std::string appledouble_hdr("\x00\x05\x16\x07\x00\x02\x00\x00Mac OS X        ", 24);
  {
    const fs::path ad_dir = tmp.path / "appledouble_zrif";
    const fs::path ad_pkg = ad_dir / "FEDCBA654321.pkg";
    const std::string real_key = "KO5ifR1dQ+REAL_ZRIF_KEY\n";
    WriteFakePkg(ad_pkg, usa_cid);
    WriteBytes(ad_dir / "txk_usa_key.zrif", real_key);
    WriteBytes(ad_dir / "._txk_usa_key.zrif", appledouble_hdr);

    vitapkg::Info ad_info;
    CHECK(vitapkg::ReadInfo(ad_pkg, &ad_info));
    CHECK(vitapkg::FindLicence(ad_pkg, ad_info, tmp.path / "empty_vita", false) == ad_dir / "txk_usa_key.zrif");
    CHECK(vitapkg::FindLicence(ad_pkg, ad_info, tmp.path / "empty_vita", true) == ad_dir / "FEDCBA654321.zrif");
    CHECK(vitapkg::ReadBytes(ad_dir / "FEDCBA654321.zrif") == real_key);
  }

  // AppleDouble ._<stem>.zrif beside an already-named <stem>.zrif must not overwrite <stem>.zrif when prepare=true.
  {
    const fs::path ad_dir = tmp.path / "appledouble_stem_zrif";
    const fs::path ad_pkg = ad_dir / "txk.pkg";
    const std::string real_key = "KO5ifR1dQ+EXACT_STEM_KEY\n";
    WriteFakePkg(ad_pkg, usa_cid);
    WriteBytes(ad_dir / "txk.zrif", real_key);
    WriteBytes(ad_dir / "._txk.zrif", appledouble_hdr);

    vitapkg::Info ad_info;
    CHECK(vitapkg::ReadInfo(ad_pkg, &ad_info));
    CHECK(vitapkg::FindLicence(ad_pkg, ad_info, tmp.path / "empty_vita", true) == ad_dir / "txk.zrif");
    CHECK(vitapkg::ReadBytes(ad_dir / "txk.zrif") == real_key);
  }

  // 512-byte AppleDouble ._*.bin files must be ignored both alone and beside a real 512-byte .bin licence.
  {
    const fs::path ad_dir = tmp.path / "appledouble_bin";
    const fs::path ad_pkg = ad_dir / "txk.pkg";
    const std::string ad_bin(512, 'A');
    const std::string real_bin(512, 'B');
    WriteFakePkg(ad_pkg, usa_cid);
    WriteBytes(ad_dir / "._licence.bin", ad_bin);

    vitapkg::Info ad_info;
    CHECK(vitapkg::ReadInfo(ad_pkg, &ad_info));
    CHECK(vitapkg::FindLicence(ad_pkg, ad_info, tmp.path / "empty_vita", false).empty());

    WriteBytes(ad_dir / "licence.bin", real_bin);
    CHECK(vitapkg::FindLicence(ad_pkg, ad_info, tmp.path / "empty_vita", false) == ad_dir / "licence.bin");
  }

  // FindTxK skips ._*.pkg AppleDouble entries even if they carry valid PKG header bytes.
  {
    const fs::path ad_dir = tmp.path / "appledouble_pkg";
    WriteFakePkg(ad_dir / "._00_shadow.pkg", usa_cid);
    CHECK(vitapkg::FindTxK({ad_dir}).empty());

    const fs::path real_pkg = ad_dir / "txk_real.pkg";
    WriteFakePkg(real_pkg, usa_cid);
    CHECK(vitapkg::FindTxK({ad_dir}) == real_pkg);
  }
}

void TestPathResolution() {
  TempDir tmp("paths");
  const fs::path app_macos = tmp.path / "TempestCollection.app" / "Contents" / "MacOS";
  const fs::path app_fw = tmp.path / "TempestCollection.app" / "Contents" / "Frameworks";
  fs::create_directories(app_macos);
  fs::create_directories(app_fw);

  const fs::path base_with_slash = app_macos / "";
  CHECK(txk_persist::CleanDir(base_with_slash) == app_macos);

  // Explicit --core and TXK_CORE take priority over auto-discovery.
  CHECK(txk_persist::ResolveCorePath("/custom/core.dylib", base_with_slash, "/env/core.dylib") == "/custom/core.dylib");
  CHECK(txk_persist::ResolveCorePath("", base_with_slash, "/env/core.dylib") == "/env/core.dylib");

#ifdef __APPLE__
  // Frameworks fallback inside a macOS .app bundle when core is not beside the executable.
  const fs::path fw_core = app_fw / txk_persist::DefaultCoreFilename();
  WriteBytes(fw_core, "stub");
  CHECK(txk_persist::ResolveCorePath("", base_with_slash, "") == fw_core.string());
#endif

  // Core beside executable takes precedence over Frameworks.
  const fs::path beside_core = app_macos / txk_persist::DefaultCoreFilename();
  WriteBytes(beside_core, "stub");
  CHECK(txk_persist::ResolveCorePath("", base_with_slash, "") == beside_core.string());

  // ResolveSystemDir: explicit > <udir>/system when userdata_given or inside .app bundle > <base>/system in dev build/.
  const fs::path udir = tmp.path / "ud";
  const fs::path explicit_sys = tmp.path / "explicit_sys";
  const fs::path dev_build = tmp.path / "dev_build";
  fs::create_directories(dev_build);
  CHECK(txk_persist::ResolveSystemDir(explicit_sys.string(), base_with_slash, udir, true) == fs::absolute(explicit_sys));
#ifndef _WIN32
  CHECK(txk_persist::ResolveSystemDir("", base_with_slash, udir, true) == udir / "system");
  CHECK(txk_persist::ResolveSystemDir("", base_with_slash, udir, false) == udir / "system");
  CHECK(!fs::exists(app_macos / "system"));
  CHECK(txk_persist::ResolveSystemDir("", dev_build / "", udir, false) == dev_build / "system");
#endif

  // FindGame discovers EU unpacked title in roms/txk/, ignores unrelated PCS* folders in cwd, and reads param.sfo TITLE_ID.
  const fs::path repo = tmp.path / "repo";
  const fs::path build_dir = repo / "build";
  const fs::path unrelated_cwd = tmp.path / "work_cwd";
  const fs::path fake_other = unrelated_cwd / "PCSE99999";
  WriteBytes(fake_other / "eboot.bin", "ELF");
  WriteFakeParamSfo(fake_other / "sce_sys" / "param.sfo", "PCSE99999");

  const fs::path eu_unpacked = repo / "roms" / "txk" / "PCSB00494";
  WriteBytes(eu_unpacked / "eboot.bin", "ELF");
  WriteFakeParamSfo(eu_unpacked / "sce_sys" / "param.sfo", "PCSB00494");
  CHECK(txk_persist::ReadParamSfoTitleId(eu_unpacked / "sce_sys" / "param.sfo") == "PCSB00494");
  CHECK(!txk_persist::IsTxkUnpackedDir(fake_other));
  CHECK(txk_persist::FindGame("", build_dir / "", unrelated_cwd, "") == eu_unpacked.string());

  // Vitamin dump (sce_module/steroid.suprx) is skipped and flagged separately.
  const fs::path vitamin_dir = unrelated_cwd / "PCSE00397";
  WriteBytes(vitamin_dir / "eboot.bin", "ELF");
  WriteFakeParamSfo(vitamin_dir / "sce_sys" / "param.sfo", "PCSE00397");
  WriteBytes(vitamin_dir / "sce_module" / "steroid.suprx", "VITAMIN");
  CHECK(!txk_persist::IsTxkUnpackedDir(vitamin_dir));
  CHECK(txk_persist::IsTxkVitaminDump(vitamin_dir));
  CHECK(!txk_persist::IsTxkVitaminDump(eu_unpacked));
  CHECK(txk_persist::FindGame("", build_dir / "", unrelated_cwd, "") == eu_unpacked.string());

  const fs::path fw_src = repo / "roms" / "vita_firmware";
  WriteBytes(fw_src / "PSVUPDAT.PUP", "PUP_SYS");
  WriteBytes(fw_src / "PSP2UPDAT.PUP", "PUP_FONT");
  const fs::path vita_dir = udir / "system" / "vita3k";
  CHECK(txk_persist::PlaceFirmware(vita_dir, "", build_dir / "", repo, ""));
  CHECK(fs::exists(vita_dir / "firmware.pup"));
  CHECK(fs::exists(vita_dir / "font.pup"));

  // Bundled macOS .app path resolution: system/ sibling in Application Support, portable game/ & vita_firmware/ priority.
  const fs::path bundle_root = tmp.path / "portable" / "TempestCollection.app";
  const fs::path bundle_exe = bundle_root / "Contents" / "MacOS" / "txk";
  const fs::path bundle_res = bundle_root / "Contents" / "Resources";
  const fs::path fake_home = tmp.path / "fake_home";
  const fs::path app_support = fake_home / "Library" / "Application Support" / "TempestCollection";
  fs::create_directories(bundle_exe.parent_path());
  fs::create_directories(bundle_res);
  const path_util::AppPaths bapp = path_util::ResolveAppPaths(bundle_exe, bundle_res / "", "/", fake_home.string());
  CHECK(bapp.is_bundle);
#ifndef _WIN32
  CHECK(txk_persist::ResolveSystemDir("", bapp, bapp.userdata_dir, false) == app_support / "system");
  CHECK(txk_persist::ResolveSystemDir("", bapp, udir, true) == udir / "system");
  CHECK(!fs::exists(bundle_res / "system"));
#endif

  // Application Support game + vita_firmware discovery, overridden by portable beside-.app folders when present.
  const fs::path as_game = app_support / "game" / "PCSE00397";
  WriteBytes(as_game / "eboot.bin", "ELF");
  WriteFakeParamSfo(as_game / "sce_sys" / "param.sfo", "PCSE00397");
  CHECK(txk_persist::FindGame("", bapp, "/", "") == as_game.string());

  const fs::path portable_game = tmp.path / "portable" / "game" / "PCSB00494";
  WriteBytes(portable_game / "eboot.bin", "ELF");
  WriteFakeParamSfo(portable_game / "sce_sys" / "param.sfo", "PCSB00494");
  CHECK(txk_persist::FindGame("", bapp, "/", "") == portable_game.string());

  const fs::path empty_vita = tmp.path / "empty_vita_sys";
  CHECK(!txk_persist::HasVitaFirmware(empty_vita, bapp, ""));
  WriteBytes(app_support / "vita_firmware" / "PSVUPDAT.PUP", "PUP_AS");
  CHECK(txk_persist::FindFirmwareDir("", bapp, "") == app_support / "vita_firmware");
  CHECK(txk_persist::HasVitaFirmware(empty_vita, bapp, ""));

  WriteBytes(tmp.path / "portable" / "vita_firmware" / "PSVUPDAT.PUP", "PUP_PORTABLE");
  CHECK(txk_persist::FindFirmwareDir("", bapp, "") == tmp.path / "portable" / "vita_firmware");

  // Pre-installed system/vita3k/vs0 satisfies HasVitaFirmware even without vita_firmware/.
  const fs::path installed_vita = tmp.path / "installed_vita";
  fs::create_directories(installed_vita / "vs0");
  const path_util::AppPaths empty_bapp =
      path_util::ResolveAppPaths(bundle_exe, bundle_res / "", "/", (tmp.path / "other_home").string());
  fs::remove_all(tmp.path / "portable" / "vita_firmware");
  CHECK(txk_persist::HasVitaFirmware(installed_vita, empty_bapp, ""));
}

// Simulated guest memory at 0x81000000 for Prompt Patching unit test.
std::vector<uint8_t> g_sim_mem;
constexpr uint32_t kSimBase = 0x81000000u;

size_t SimRead(uint32_t addr, void* out, size_t len) {
  if (addr < kSimBase || addr - kSimBase >= g_sim_mem.size()) return 0;
  const size_t avail = g_sim_mem.size() - (addr - kSimBase);
  const size_t n = std::min(len, avail);
  std::memcpy(out, g_sim_mem.data() + (addr - kSimBase), n);
  return n;
}

size_t SimWrite(uint32_t addr, const void* in, size_t len) {
  if (addr < kSimBase || addr - kSimBase >= g_sim_mem.size()) return 0;
  const size_t avail = g_sim_mem.size() - (addr - kSimBase);
  const size_t n = std::min(len, avail);
  std::memcpy(g_sim_mem.data() + (addr - kSimBase), in, n);
  return n;
}

uint32_t SimNextRange(uint32_t from, uint32_t* len) {
  if (from <= kSimBase && !g_sim_mem.empty()) {
    *len = uint32_t(g_sim_mem.size());
    return kSimBase;
  }
  *len = 0;
  return 0;
}

void TestPromptPatching() {
  using txk_persist::PromptBtn;
  auto xbox_default = [](PromptBtn btn, bool) -> std::string {
    switch (btn) {
      case PromptBtn::kCross: return "A";
      case PromptBtn::kCircle: return "B";
      case PromptBtn::kSquare: return "X";
      case PromptBtn::kTriangle: return "Y";
      case PromptBtn::kSelect: return "LB";
      case PromptBtn::kL: return "LT";
      case PromptBtn::kR: return "RT";
      default: return "";
    }
  };
  auto ps_default = [](PromptBtn btn, bool title_font) -> std::string {
    switch (btn) {
      case PromptBtn::kCross: return title_font ? "&" : "\x84";
      case PromptBtn::kCircle: return title_font ? "CIRCLE" : "\x85";
      case PromptBtn::kSquare: return title_font ? "SQUARE" : "\x83";
      case PromptBtn::kTriangle: return title_font ? "TRIANGLE" : "\x82";
      case PromptBtn::kSelect: return "L1";
      case PromptBtn::kL: return "L2";
      case PromptBtn::kR: return "R2";
      default: return "";
    }
  };
  auto xbox_remapped = [](PromptBtn btn, bool) -> std::string {
    switch (btn) {
      case PromptBtn::kCross: return "X";
      case PromptBtn::kCircle: return "B";
      case PromptBtn::kSquare: return "A";
      case PromptBtn::kTriangle: return "Y";
      case PromptBtn::kSelect: return "RB";
      case PromptBtn::kL: return "LT";
      case PromptBtn::kR: return "RT";
      default: return "";
    }
  };

  // NameGlyphs: symbols, d-pad preservation, and ~9xxx colour-code dropping when LT/RT expand length.
  {
    const std::string in = std::string("Press ") + char(0x84) + " or " + char(0x85) + " or " + char(0x83) + " or " +
                           char(0x82) + " dpad " + char(0x80) + char(0x81) + " button";
    const std::string out = txk_persist::NameGlyphs(in, in.size(), xbox_default);
    CHECK(out == std::string("Press A or B or X or Y dpad ") + char(0x80) + char(0x81) + " button");
  }
  {
    const std::string in = std::string("~9999Hold ") + char(0x88) + " and " + char(0x89) + " button";
    const std::string out = txk_persist::NameGlyphs(in, in.size(), xbox_default);
    CHECK(out == "Hold LT and RT button");
    CHECK(out.size() <= in.size());
  }
  {
    // No colour code to drop when expanded -> cannot fit -> empty string.
    const std::string in = std::string("Hold ") + char(0x88) + " button";
    CHECK(txk_persist::NameGlyphs(in, in.size(), xbox_default).empty());
  }

  // Full guest memory scan, rewrite (Xbox, PlayStation, remapped), and restore round-trip.
  g_sim_mem.clear();
  auto append_str = [](const std::string& s) -> size_t {
    if (g_sim_mem.empty()) g_sim_mem.push_back(0);
    const size_t off = g_sim_mem.size();
    g_sim_mem.insert(g_sim_mem.end(), s.begin(), s.end());
    g_sim_mem.push_back(0);
    return off;
  };

  const size_t off_opt = append_str("_?PRESS ~7779SELECT_? FOR OPTIONS");
  const size_t off_mode = append_str("~9999PRESS SELECT TO CHANGE MODE");
  const size_t off_pause = append_str("~9909PRESS _1START ~9909TO RESUME OR _3SELECT ~9909TO QUIT");
  const size_t off_level = append_str("_1DIRECTIONAL BUTTONS SELECT LEVEL   ~7779&  _1BUTTON STARTS");
  const size_t off_glyph = append_str(std::string("~9999Press ") + char(0x84) + " or " + char(0x88) + " button");
  const size_t off_ignored = append_str(std::string("Raw symbol ") + char(0x84) + " without key word");
  const std::vector<uint8_t> original_mem = g_sim_mem;

  txk_persist::PromptPatchState st;
  const int patched = txk_persist::ApplyPromptPatches(st, SimRead, SimWrite, SimNextRange, xbox_default, "Xbox");
  CHECK(patched == 5);
  CHECK(st.AllDone());

  auto read_cstr = [](size_t off) { return std::string(reinterpret_cast<const char*>(g_sim_mem.data() + off)); };
  CHECK(read_cstr(off_opt) == "_?PRESS ~7779LB_? FOR OPTIONS");
  CHECK(read_cstr(off_mode) == "~9999PRESS LB TO CHANGE MODE");
  CHECK(read_cstr(off_pause) == "~9909PRESS _1START ~9909TO RESUME OR _3LB ~9909TO QUIT");
  CHECK(read_cstr(off_level) == "_1DIRECTIONAL BUTTONS SELECT LEVEL   ~7779A  _1BUTTON STARTS");
  CHECK(read_cstr(off_glyph) == "Press A or LT button");
  // Non-"button" string remains untouched.
  CHECK(read_cstr(off_ignored) == std::string("Raw symbol ") + char(0x84) + " without key word");

  // Restore originals byte-for-byte, then re-patch in PlayStation mode (SELECT -> L1, L -> L2, Cross '&' / 0x84 kept).
  const int restored = txk_persist::RestorePromptOriginals(st, SimWrite, "PlayStation");
  CHECK(restored == 5);
  CHECK(g_sim_mem == original_mem);

  st.Reset(1);
  CHECK(!st.AllDone());
  const int ps_patched = txk_persist::ApplyPromptPatches(st, SimRead, SimWrite, SimNextRange, ps_default, "PlayStation");
  CHECK(ps_patched == 4);   // 3 SELECT->L1 + 1 glyph (0x88->L2); '&' already matches so untouched
  CHECK(read_cstr(off_opt) == "_?PRESS ~7779L1_? FOR OPTIONS");
  CHECK(read_cstr(off_level) == "_1DIRECTIONAL BUTTONS SELECT LEVEL   ~7779&  _1BUTTON STARTS");
  CHECK(read_cstr(off_glyph) == std::string("Press ") + char(0x84) + " or L2 button");

  // Restore and re-patch with remapped Xbox bindings (SELECT -> RB, Cross -> X).
  CHECK(txk_persist::RestorePromptOriginals(st, SimWrite, "Xbox") == 4);
  CHECK(g_sim_mem == original_mem);
  st.Reset(2);
  CHECK(txk_persist::ApplyPromptPatches(st, SimRead, SimWrite, SimNextRange, xbox_remapped, "Xbox") == 5);
  CHECK(read_cstr(off_opt) == "_?PRESS ~7779RB_? FOR OPTIONS");
  CHECK(read_cstr(off_level) == "_1DIRECTIONAL BUTTONS SELECT LEVEL   ~7779X  _1BUTTON STARTS");
  CHECK(read_cstr(off_glyph) == "Press X or LT button");
}

}  // namespace

int main() {
  TestVitaPkgAndLicence();
  TestPathResolution();
  TestPromptPatching();
  if (g_fails == 0) {
    std::printf("txk_persist_test: ALL PASSED\n");
    return 0;
  }
  std::fprintf(stderr, "txk_persist_test: %d FAILED\n", g_fails);
  return 1;
}
