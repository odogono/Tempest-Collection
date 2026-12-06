#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "launcher_import.h"
#include "launcher_util.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void Check(bool cond, const char* expr, int line) {
  if (!cond) {
    std::fprintf(stderr, "FAIL (line %d): %s\n", line, expr);
    ++g_failures;
  }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

void WriteBytes(const fs::path& p, const std::string& data) {
  fs::create_directories(p.parent_path());
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::string ReadAll(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// Builds a minimal valid Vita param.sfo with a single TITLE_ID entry.
std::string MakeParamSfo(const std::string& title_id) {
  std::string s(64, '\0');
  s[0] = '\0';
  s[1] = 'P';
  s[2] = 'S';
  s[3] = 'F';
  auto put32 = [&](size_t off, uint32_t v) {
    s[off + 0] = char(v & 0xFF);
    s[off + 1] = char((v >> 8) & 0xFF);
    s[off + 2] = char((v >> 16) & 0xFF);
    s[off + 3] = char((v >> 24) & 0xFF);
  };
  put32(8, 36);    // key table offset
  put32(12, 48);   // data table offset
  put32(16, 1);    // entry count
  // Entry 0 at offset 20: key_off=0 (u16), fmt=0x0204 (u16), len, max_len, data_off=0
  put32(24, static_cast<uint32_t>(title_id.size() + 1));
  put32(28, static_cast<uint32_t>(title_id.size() + 1));
  put32(32, 0);
  std::memcpy(&s[36], "TITLE_ID", 8);
  std::memcpy(&s[48], title_id.data(), title_id.size());
  return s;
}

std::string MakeVitaPkg(const std::string& content_id) {
  std::string s(0x60, '\0');
  s[0] = '\x7F';
  s[1] = 'P';
  s[2] = 'K';
  s[3] = 'G';
  s[6] = 0;
  s[7] = 2;
  std::memcpy(&s[0x30], content_id.data(), std::min<size_t>(content_id.size(), 0x24));
  return s;
}

std::string MakeVitaLicence(const std::string& content_id) {
  std::string s(512, '\0');
  std::memcpy(&s[0x10], content_id.data(), std::min<size_t>(content_id.size(), 0x30));
  return s;
}

bool HasTempArtifacts(const fs::path& dir) {
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(dir, ec)) {
    const std::string name = path_util::PathUtf8(e.path().filename());
    if (name.rfind(".import-", 0) == 0) return true;
  }
  return false;
}

}  // namespace

int main() {
  const fs::path root =
      fs::temp_directory_path() / ("tempest_launcher_import_test_" + launcher_import::UniqueTempSuffix());
  const fs::path src = root / "src";
  const fs::path game_dir = root / "game";
  const fs::path fw_dir = root / "vita_firmware";
  fs::create_directories(src);

  // 1. Tempest 1981 classification
  {
    const fs::path t81 = src / "TEMPEST.ZIP";
    const fs::path tubes = src / "TempTube.zip";
    const fs::path other = src / "pacman.zip";
    WriteBytes(t81, "zip1");
    WriteBytes(tubes, "zip2");
    WriteBytes(other, "zip3");

    const auto c1 = launcher_import::ClassifyPath(t81);
    CHECK(c1.ok());
    CHECK(c1.target == launcher_import::TargetKind::GameDir);
    CHECK(c1.kind == launcher_import::ItemKind::T81Rom);
    CHECK(c1.dest_name == "tempest.zip");

    const auto c2 = launcher_import::ClassifyPath(tubes);
    CHECK(c2.ok());
    CHECK(c2.dest_name == "temptube.zip");

    // Importing temptube.zip alone hints that tempest.zip is also needed
    const fs::path isolated_game = root / "isolated_t81_game";
    const auto t81_plan = launcher_import::PlanBatch({tubes}, isolated_game, fw_dir);
    const auto t81_res = launcher_import::ExecuteBatch(t81_plan, isolated_game, fw_dir);
    CHECK(t81_res.imported == 1);
    CHECK(t81_res.summary.find("tempest.zip") != std::string::npos);

    const auto c3 = launcher_import::ClassifyPath(other);
    CHECK(!c3.ok());
  }

  // 2. Tempest 2000 classification + AppleDouble rejection
  {
    const fs::path jag = src / "Tempest 2000 (World).jag";
    const fs::path j64 = src / "tempest2k.j64";
    const fs::path bad = src / "doom.jag";
    const fs::path apple_double = src / "._Tempest2000.jag";
    WriteBytes(jag, "jagdata");
    WriteBytes(j64, "j64data");
    WriteBytes(bad, "baddata");
    WriteBytes(apple_double, "meta");

    const auto c1 = launcher_import::ClassifyPath(jag);
    CHECK(c1.ok());
    CHECK(c1.kind == launcher_import::ItemKind::T2kRom);
    CHECK(c1.dest_name == "Tempest 2000 (World).jag");

    CHECK(launcher_import::ClassifyPath(j64).ok());
    CHECK(!launcher_import::ClassifyPath(bad).ok());
    CHECK(!launcher_import::ClassifyPath(apple_double).ok());
  }

  // 3. Tempest 3000 classification + .mds sidecar batch handling
  {
    const fs::path iso = src / "Tempest 3000.iso";
    const fs::path nuz = src / "t3k.nuz";
    const fs::path mdf = src / "Tempest3000.mdf";
    const fs::path mds = src / "Tempest3000.mds";
    const fs::path other_iso = src / "movie.iso";
    WriteBytes(iso, "isodata");
    WriteBytes(nuz, "nuzdata");
    WriteBytes(mdf, "mdfdata");
    WriteBytes(mds, "mdsdata");
    WriteBytes(other_iso, "other");

    CHECK(launcher_import::ClassifyPath(iso).ok());
    CHECK(launcher_import::ClassifyPath(nuz).ok());
    CHECK(launcher_import::ClassifyPath(mdf).ok());
    CHECK(!launcher_import::ClassifyPath(other_iso).ok());
    CHECK(!launcher_import::ClassifyPath(mds).ok());

    // Batched with .mdf: .mds is quietly skipped without failing the batch
    const auto plan = launcher_import::PlanBatch({mdf, mds}, game_dir, fw_dir);
    CHECK(plan.copy_count == 1);
    CHECK(plan.items.size() == 2);
    CHECK(plan.items[0].ok());
    CHECK(plan.items[1].skipped_sidecar);
    CHECK(plan.items[1].error.empty());
  }

  // 4. TxK unpacked folder, normalization to TITLE_ID, Vitamin rejection, arbitrary folder rejection
  {
    const fs::path renamed_txk = src / "My TxK Folder";
    WriteBytes(renamed_txk / "eboot.bin", "eboot");
    WriteBytes(renamed_txk / "sce_sys" / "param.sfo", MakeParamSfo("PCSE00397"));

    const auto c1 = launcher_import::ClassifyPath(renamed_txk);
    CHECK(c1.ok());
    CHECK(c1.is_directory);
    CHECK(c1.kind == launcher_import::ItemKind::TxkUnpackedDir);
    CHECK(c1.dest_name == "PCSE00397");

    const fs::path vitamin = src / "PCSB00494_vit";
    WriteBytes(vitamin / "eboot.bin", "eboot");
    WriteBytes(vitamin / "sce_sys" / "param.sfo", MakeParamSfo("PCSB00494"));
    WriteBytes(vitamin / "sce_module" / "steroid.suprx", "vitamin");
    const auto c2 = launcher_import::ClassifyPath(vitamin);
    CHECK(!c2.ok());
    CHECK(c2.error.find("Vitamin") != std::string::npos);

    const fs::path random_dir = src / "Downloads";
    WriteBytes(random_dir / "notes.txt", "hello");
    CHECK(!launcher_import::ClassifyPath(random_dir).ok());

    // Staging folders (.import-*) must never be picked up by TxK game discovery (with or without trailing slash)
    const fs::path staged_txk = src / ".import-PCSE00397-123.tmp";
    WriteBytes(staged_txk / "eboot.bin", "eboot");
    WriteBytes(staged_txk / "sce_sys" / "param.sfo", MakeParamSfo("PCSE00397"));
    CHECK(!txk_persist::HasTxkTitleLayout(staged_txk));
    CHECK(!txk_persist::HasTxkTitleLayout(staged_txk / ""));
    CHECK(!txk_persist::IsTxkUnpackedDir(staged_txk));
    // Trailing slash on a valid TxK folder still classifies cleanly
    const auto c_slash = launcher_import::ClassifyPath(renamed_txk / "");
    CHECK(c_slash.ok());
    CHECK(c_slash.dest_name == "PCSE00397");
  }

  // 5. TxK PSN Package & licence validation
  {
    const fs::path txk_pkg = src / "txk_usa.pkg";
    const fs::path other_pkg = src / "other_game.pkg";
    const fs::path good_zrif = src / "key.zrif";
    const fs::path empty_zrif = src / "empty.zrif";
    const fs::path good_rif = src / "txk.rif";
    const fs::path bad_rif = src / "other.rif";
    const fs::path good_work = src / "work.bin";
    const fs::path generic_txt = src / "readme.txt";

    WriteBytes(txk_pkg, MakeVitaPkg("UP4461-PCSE00397_00-LLAMASOFTTXK0001"));
    WriteBytes(other_pkg, MakeVitaPkg("UP0001-PCSE99999_00-OTHERGAME0000001"));
    WriteBytes(good_zrif, "KO5ifR1dQ29tZXRo\n");
    WriteBytes(empty_zrif, "   \r\n");
    WriteBytes(good_rif, MakeVitaLicence("UP4461-PCSE00397_00-LLAMASOFTTXK0001"));
    WriteBytes(bad_rif, MakeVitaLicence("UP0001-PCSE99999_00-OTHERGAME0000001"));
    WriteBytes(good_work, MakeVitaLicence("EP4461-PCSB00494_00-LLAMASOFTTXK0001"));
    WriteBytes(generic_txt, "KO5ifR1dQ29tZXRo\n");

    CHECK(launcher_import::ClassifyPath(txk_pkg).ok());
    CHECK(!launcher_import::ClassifyPath(other_pkg).ok());
    CHECK(launcher_import::ClassifyPath(good_zrif).ok());
    CHECK(!launcher_import::ClassifyPath(empty_zrif).ok());
    const auto rif_item = launcher_import::ClassifyPath(good_rif);
    CHECK(rif_item.ok());
    CHECK(rif_item.dest_name == "UP4461-PCSE00397_00-LLAMASOFTTXK0001.rif");
    CHECK(!launcher_import::ClassifyPath(bad_rif).ok());
    // Crafted .rif content IDs with path traversal or separators are rejected
    const fs::path traversal_rif = src / "traversal.rif";
    const fs::path abs_rif = src / "abs.rif";
    WriteBytes(traversal_rif, MakeVitaLicence("../../evil/TXK"));
    WriteBytes(abs_rif, MakeVitaLicence("/tmp/TXK"));
    CHECK(!launcher_import::ClassifyPath(traversal_rif).ok());
    CHECK(!launcher_import::ClassifyPath(abs_rif).ok());
    CHECK(launcher_import::ClassifyPath(good_work).ok());
    CHECK(!launcher_import::ClassifyPath(generic_txt).ok());
  }

  // 6. Vita Firmware classification, normalization, and partial firmware hint
  {
    const fs::path font_pup = src / "psp2updat.pup";
    const fs::path sys_pup = src / "psvupdat.pup";
    WriteBytes(font_pup, "fontpup");
    WriteBytes(sys_pup, "syspup");

    const auto c_font = launcher_import::ClassifyPath(font_pup);
    CHECK(c_font.ok());
    CHECK(c_font.target == launcher_import::TargetKind::FirmwareDir);
    CHECK(c_font.dest_name == "PSP2UPDAT.PUP");

    const auto plan_font = launcher_import::PlanBatch({font_pup}, game_dir, fw_dir);
    const auto res_font = launcher_import::ExecuteBatch(plan_font, game_dir, fw_dir);
    CHECK(res_font.imported == 1);
    CHECK(fs::exists(fw_dir / "PSP2UPDAT.PUP"));
    CHECK(res_font.summary.find("PSVUPDAT.PUP") != std::string::npos);

    const auto plan_sys = launcher_import::PlanBatch({sys_pup}, game_dir, fw_dir);
    const auto res_sys = launcher_import::ExecuteBatch(plan_sys, game_dir, fw_dir);
    CHECK(res_sys.imported == 1);
    CHECK(fs::exists(fw_dir / "PSVUPDAT.PUP"));
    CHECK(!HasTempArtifacts(fw_dir));
  }

  // 7. Single-file staged import, atomic replace, self-drop guard, directory swap-replace
  {
    const fs::path t81 = src / "TEMPEST.ZIP";
    WriteBytes(t81, "v1-bytes");
    const auto plan1 = launcher_import::PlanBatch({t81}, game_dir, fw_dir);
    const auto res1 = launcher_import::ExecuteBatch(plan1, game_dir, fw_dir);
    CHECK(res1.imported == 1);
    CHECK(res1.replaced == 0);
    CHECK(ReadAll(game_dir / "tempest.zip") == "v1-bytes");
    CHECK(!HasTempArtifacts(game_dir));

    // Self-drop: dropping the file already inside game_dir is a no-op
    const auto self_plan = launcher_import::PlanBatch({game_dir / "tempest.zip"}, game_dir, fw_dir);
    CHECK(self_plan.copy_count == 0);
    const auto self_res = launcher_import::ExecuteBatch(self_plan, game_dir, fw_dir);
    CHECK(self_res.already_present == 1);
    CHECK(!self_res.any_changed());
    CHECK(ReadAll(game_dir / "tempest.zip") == "v1-bytes");

    // Atomic replace with updated bytes
    WriteBytes(t81, "v2-updated-bytes");
    const auto plan2 = launcher_import::PlanBatch({t81}, game_dir, fw_dir);
    const auto res2 = launcher_import::ExecuteBatch(plan2, game_dir, fw_dir);
    CHECK(res2.imported == 0);
    CHECK(res2.replaced == 1);
    CHECK(ReadAll(game_dir / "tempest.zip") == "v2-updated-bytes");
    CHECK(!HasTempArtifacts(game_dir));

    // Unpacked TxK directory import + replacement
    const fs::path txk_v1 = src / "txk_v1";
    WriteBytes(txk_v1 / "eboot.bin", "eboot-v1");
    WriteBytes(txk_v1 / "sce_sys" / "param.sfo", MakeParamSfo("PCSE00397"));
    WriteBytes(txk_v1 / "stale.dat", "old");
    const auto dplan1 = launcher_import::PlanBatch({txk_v1}, game_dir, fw_dir);
    const auto dres1 = launcher_import::ExecuteBatch(dplan1, game_dir, fw_dir);
    CHECK(dres1.imported == 1);
    CHECK(ReadAll(game_dir / "PCSE00397" / "eboot.bin") == "eboot-v1");
    CHECK(fs::exists(game_dir / "PCSE00397" / "stale.dat"));

    const fs::path txk_v2 = src / "txk_v2";
    WriteBytes(txk_v2 / "eboot.bin", "eboot-v2");
    WriteBytes(txk_v2 / "sce_sys" / "param.sfo", MakeParamSfo("PCSE00397"));
    const auto dplan2 = launcher_import::PlanBatch({txk_v2}, game_dir, fw_dir);
    const auto dres2 = launcher_import::ExecuteBatch(dplan2, game_dir, fw_dir);
    CHECK(dres2.replaced == 1);
    CHECK(ReadAll(game_dir / "PCSE00397" / "eboot.bin") == "eboot-v2");
    CHECK(!fs::exists(game_dir / "PCSE00397" / "stale.dat"));
    CHECK(!HasTempArtifacts(game_dir));
  }

  // 8. Pre-flight disk-full failure and cancellation
  {
    const fs::path iso = src / "Tempest 3000.iso";
    WriteBytes(iso, std::string(4096, 'X'));
    const auto plan = launcher_import::PlanBatch({iso}, game_dir, fw_dir);
    const auto low_space = [](const fs::path&, uint64_t* out) {
      *out = 64;
      return true;
    };
    const auto res_full =
        launcher_import::ExecuteBatch(plan, game_dir, fw_dir, nullptr, nullptr, nullptr, {}, low_space);
    CHECK(res_full.failed == 1);
    CHECK(!res_full.any_changed());
    CHECK(!fs::exists(game_dir / "Tempest 3000.iso"));
    CHECK(res_full.summary.find("disk space") != std::string::npos);

    std::atomic<bool> cancel{true};
    const auto res_cancel = launcher_import::ExecuteBatch(plan, game_dir, fw_dir, nullptr, nullptr, &cancel);
    CHECK(res_cancel.cancelled);
    CHECK(!fs::exists(game_dir / "Tempest 3000.iso"));
    CHECK(!HasTempArtifacts(game_dir));

    // Combined same-volume free-space check: each item fits alone (3000 < 5000), but sum (6000) exceeds 5000
    const fs::path comb_game = root / "comb_game";
    const fs::path comb_fw = root / "comb_fw";
    const fs::path big_t2k = src / "Tempest2000_comb.jag";
    const fs::path big_pup = src / "PSVUPDAT.PUP";
    WriteBytes(big_t2k, std::string(3000, 'A'));
    WriteBytes(big_pup, std::string(3000, 'B'));
    const auto comb_plan = launcher_import::PlanBatch({big_t2k, big_pup}, comb_game, comb_fw);
    const auto shared_5k = [](const fs::path&, uint64_t* out) {
      *out = 5000;
      return true;
    };
    const auto comb_res =
        launcher_import::ExecuteBatch(comb_plan, comb_game, comb_fw, nullptr, nullptr, nullptr, {}, shared_5k);
    CHECK(comb_res.failed == 1);
    CHECK(!comb_res.any_changed());
    CHECK(!fs::exists(comb_game / "Tempest2000_comb.jag"));
    CHECK(!fs::exists(comb_fw / "PSVUPDAT.PUP"));

    // SwapStagedDir failed-rollback error includes the .old recovery path
    {
      const fs::path tmp_d = game_dir / ".import-PCSE00397-test.tmp";
      const fs::path dst_d = game_dir / "PCSE00397";
      const fs::path old_d = game_dir / ".import-PCSE00397-test.old";
      int call_idx = 0;
      bool replaced = false;
      std::string err;
      const bool ok = launcher_import::SwapStagedDir(
          tmp_d, dst_d, old_d, true,
          [&](const fs::path&, const fs::path&, std::error_code& ec) {
            ++call_idx;
            if (call_idx == 1) ec.clear();                                       // dest -> old succeeds
            else ec = std::make_error_code(std::errc::permission_denied);        // tmp -> dest AND rollback fail
          },
          [](const fs::path&, std::error_code& ec) { ec.clear(); }, &replaced, &err);
      CHECK(!ok);
      CHECK(!replaced);
      CHECK(err.find(".import-PCSE00397-test.old") != std::string::npos);
    }
  }

  // 9. Guard helpers
  {
    CHECK(launcher_import::CanAcceptImport(false, false, false, false));
    CHECK(!launcher_import::CanAcceptImport(true, false, false, false));
    CHECK(!launcher_import::CanAcceptImport(false, true, false, false));
    CHECK(!launcher_import::CanAcceptImport(false, false, true, false));
    CHECK(!launcher_import::CanAcceptImport(false, false, false, true));

    CHECK(!launcher_import::ShouldShowProgressOverlay(1024, 0));
    CHECK(launcher_import::ShouldShowProgressOverlay(1024, 200000000ull));
    CHECK(launcher_import::ShouldShowProgressOverlay(20ull * 1024ull * 1024ull, 0));

    CHECK(launcher_util::ShouldRescanOnFocusGain(false, false, false, false));
    CHECK(!launcher_util::ShouldRescanOnFocusGain(false, false, false, true));
  }

  std::error_code ec;
  fs::remove_all(root, ec);

  if (g_failures > 0) {
    std::fprintf(stderr, "launcher_import_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::fprintf(stdout, "launcher_import_test: all checks passed\n");
  return 0;
}
