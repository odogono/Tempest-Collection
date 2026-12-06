// launcher_import.h - Game and Vita Firmware drag-and-drop / file-dialog classification and safe staged copying.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include "path_util.h"
#include "txk_persist.h"
#include "vita_pkg.h"

namespace launcher_import {

namespace fs = std::filesystem;

enum class TargetKind { None, GameDir, FirmwareDir };

enum class ItemKind { None, T81Rom, T2kRom, T3kDisc, TxkUnpackedDir, TxkPkg, TxkLicence, VitaFirmware };

struct ClassifiedItem {
  fs::path source;
  TargetKind target = TargetKind::None;
  ItemKind kind = ItemKind::None;
  bool is_directory = false;
  bool is_mds_sidecar = false;
  bool skipped_sidecar = false;
  bool already_in_place = false;
  std::string dest_name;
  std::string label;
  std::string error;
  uint64_t byte_size = 0;

  bool ok() const { return target != TargetKind::None && error.empty() && !skipped_sidecar; }
};

struct BatchPlan {
  std::vector<ClassifiedItem> items;
  uint64_t game_bytes = 0;
  uint64_t firmware_bytes = 0;
  uint64_t total_bytes = 0;
  int copy_count = 0;
};

struct ImportResult {
  int imported = 0;
  int replaced = 0;
  int already_present = 0;
  int skipped_sidecars = 0;
  int failed = 0;
  bool cancelled = false;
  bool imported_font_pup = false;
  bool imported_system_pup = false;
  bool imported_temptube = false;
  bool imported_tempest = false;
  std::vector<std::string> imported_names;
  std::vector<std::string> already_names;
  std::vector<std::string> errors;
  std::string summary;

  bool any_changed() const { return imported > 0 || replaced > 0; }
};

inline bool IsSafeContentId(const std::string& cid) {
  if (cid.empty()) return false;
  for (unsigned char c : cid) {
    if (!std::isalnum(c) && c != '_' && c != '-') return false;
  }
  return true;
}

// Reads the validated TxK content ID at +0x10 from a Vita binary licence (.rif, work.bin, or 512-byte .bin), or empty.
inline std::string ReadTxkLicenceContentId(const fs::path& p) {
  const std::string b = vitapkg::ReadBytes(p, 0x60);
  if (b.size() < 0x40) return {};
  const std::string cid(b.data() + 0x10, strnlen(b.data() + 0x10, 0x30));
  if (!IsSafeContentId(cid)) return {};
  vitapkg::Info info;
  info.content_id = cid;
  info.title_id = cid.size() >= 16 ? cid.substr(7, 9) : "";
  return vitapkg::IsTxK(info) ? cid : std::string{};
}

inline bool IsTxkLicenceFile(const fs::path& p) { return !ReadTxkLicenceContentId(p).empty(); }

inline uint64_t DirectoryByteSize(const fs::path& dir) {
  uint64_t total = 0;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
       !ec && it != end; it.increment(ec)) {
    std::error_code fec;
    if (it->is_regular_file(fec) && !fec) {
      const uint64_t sz = it->file_size(fec);
      if (!fec) total += sz;
    }
  }
  return total;
}

// Classifies a single dropped or picked file/folder according to the launcher's game and Vita Firmware rules.
inline ClassifiedItem ClassifyPath(const fs::path& raw_p) {
  const fs::path p = path_util::CleanDir(raw_p);
  ClassifiedItem item;
  item.source = p;
  if (p.empty()) {
    item.error = "empty path";
    return item;
  }
  std::error_code ec;
  if (!fs::exists(p, ec) || ec) {
    item.error = "file not found: " + path_util::PathUtf8(p.filename());
    return item;
  }
  if (vitapkg::IsAppleDouble(p)) {
    item.error = "ignored macOS metadata file: " + path_util::PathUtf8(p.filename());
    return item;
  }

  if (fs::is_directory(p, ec) && !ec) {
    if (txk_persist::IsTxkVitaminDump(p)) {
      item.error = "Vitamin dump not supported - use NoNpDrm/FAGDec or PSN Package + zRIF";
      return item;
    }
    if (txk_persist::IsTxkUnpackedDir(p)) {
      const std::string sfo_id = txk_persist::ReadParamSfoTitleId(p / "sce_sys" / "param.sfo");
      item.target = TargetKind::GameDir;
      item.kind = ItemKind::TxkUnpackedDir;
      item.is_directory = true;
      item.dest_name = !sfo_id.empty() ? sfo_id : path_util::PathUtf8(p.filename());
      item.label = "TxK";
      item.byte_size = DirectoryByteSize(p);
      return item;
    }
    item.error = "unrecognized folder (drop game/firmware files or an unpacked TxK folder)";
    return item;
  }

  if (!fs::is_regular_file(p, ec) || ec) {
    item.error = "unsupported item: " + path_util::PathUtf8(p.filename());
    return item;
  }

  const std::string orig_name = path_util::PathUtf8(p.filename());
  const std::string lower_name = path_util::Lower(orig_name);
  const std::string ext = path_util::Lower(path_util::PathUtf8(p.extension()));
  const uint64_t fsize = fs::file_size(p, ec);
  if (ec) {
    item.error = "could not read size of " + orig_name;
    return item;
  }

  // Vita Firmware (.PUP)
  if (lower_name == "psvupdat.pup" || lower_name == "psp2updat.pup") {
    item.target = TargetKind::FirmwareDir;
    item.kind = ItemKind::VitaFirmware;
    item.dest_name = (lower_name == "psvupdat.pup") ? "PSVUPDAT.PUP" : "PSP2UPDAT.PUP";
    item.label = "Vita Firmware";
    item.byte_size = fsize;
    return item;
  }

  // Tempest (1981) MAME romsets
  if (lower_name == "tempest.zip" || lower_name == "temptube.zip") {
    item.target = TargetKind::GameDir;
    item.kind = ItemKind::T81Rom;
    item.dest_name = lower_name;
    item.label = "Tempest (1981)";
    item.byte_size = fsize;
    return item;
  }

  // Tempest 2000 Jaguar cartridge images
  if (ext == ".jag" || ext == ".j64" || ext == ".rom") {
    if (lower_name.find("tempest") != std::string::npos) {
      item.target = TargetKind::GameDir;
      item.kind = ItemKind::T2kRom;
      item.dest_name = orig_name;
      item.label = "Tempest 2000";
      item.byte_size = fsize;
      return item;
    }
    item.error = "Tempest 2000 ROM filename must include \"tempest\": " + orig_name;
    return item;
  }

  // Tempest 3000 disc images and Compressed Disc (.nuz)
  if (ext == ".iso" || ext == ".mdf" || ext == ".img" || ext == ".nuz") {
    if (lower_name.find("tempest") != std::string::npos || lower_name.find("t3k") != std::string::npos) {
      item.target = TargetKind::GameDir;
      item.kind = ItemKind::T3kDisc;
      item.dest_name = orig_name;
      item.label = "Tempest 3000";
      item.byte_size = fsize;
      return item;
    }
    item.error = "Tempest 3000 disc filename must include \"tempest\" or \"t3k\": " + orig_name;
    return item;
  }
  if (ext == ".mds") {
    item.is_mds_sidecar = true;
    item.error = "Tempest 3000 does not need .mds sidecar files: " + orig_name;
    return item;
  }

  // TxK PSN Package (.pkg)
  if (ext == ".pkg") {
    vitapkg::Info info;
    if (vitapkg::ReadInfo(p, &info) && vitapkg::IsTxK(info)) {
      item.target = TargetKind::GameDir;
      item.kind = ItemKind::TxkPkg;
      item.dest_name = orig_name;
      item.label = "TxK PSN Package";
      item.byte_size = fsize;
      return item;
    }
    item.error = "not a TxK PSN Package (.pkg): " + orig_name;
    return item;
  }

  // TxK licences (.zrif, .rif, work.bin, 512-byte .bin)
  if (ext == ".zrif") {
    if (vitapkg::NonEmptyText(p)) {
      item.target = TargetKind::GameDir;
      item.kind = ItemKind::TxkLicence;
      item.dest_name = orig_name;
      item.label = "TxK licence";
      item.byte_size = fsize;
      return item;
    }
    item.error = "zRIF licence file is empty: " + orig_name;
    return item;
  }
  if (ext == ".rif" || lower_name == "work.bin" || (ext == ".bin" && fsize == 512)) {
    const std::string cid = ReadTxkLicenceContentId(p);
    if (!cid.empty()) {
      item.target = TargetKind::GameDir;
      item.kind = ItemKind::TxkLicence;
      // vitapkg::FindLicence matches <pkg-stem>.rif or <content_id>.rif; normalize .rif to <content_id>.rif.
      item.dest_name = (ext == ".rif") ? (cid + ".rif") : orig_name;
      item.label = "TxK licence";
      item.byte_size = fsize;
      return item;
    }
    item.error = "not a TxK licence file: " + orig_name;
    return item;
  }

  item.error = "unrecognized file: " + orig_name;
  return item;
}

inline fs::path DestinationFor(const ClassifiedItem& item, const fs::path& game_dir, const fs::path& firmware_dir) {
  if (item.target == TargetKind::GameDir) return game_dir / path_util::Utf8Path(item.dest_name);
  if (item.target == TargetKind::FirmwareDir) return firmware_dir / path_util::Utf8Path(item.dest_name);
  return {};
}

// Plans a batch of dropped/picked paths: classifies each, suppresses .mds sidecars paired with a valid .mdf,
// detects self-drops (already in destination), and tallies required bytes per destination folder.
inline BatchPlan PlanBatch(const std::vector<fs::path>& paths, const fs::path& game_dir, const fs::path& firmware_dir) {
  BatchPlan plan;
  plan.items.reserve(paths.size());
  bool has_mdf = false;
  for (const fs::path& p : paths) {
    ClassifiedItem item = ClassifyPath(p);
    if (item.ok() && item.kind == ItemKind::T3kDisc &&
        path_util::Lower(path_util::PathUtf8(p.extension())) == ".mdf") {
      has_mdf = true;
    }
    plan.items.push_back(std::move(item));
  }
  for (ClassifiedItem& item : plan.items) {
    if (item.is_mds_sidecar && has_mdf) {
      item.skipped_sidecar = true;
      item.error.clear();
      continue;
    }
    if (!item.ok()) continue;
    const fs::path dest = DestinationFor(item, game_dir, firmware_dir);
    std::error_code ec;
    if (!dest.empty() && fs::exists(dest, ec) && !ec && fs::equivalent(item.source, dest, ec) && !ec) {
      item.already_in_place = true;
      continue;
    }
    ++plan.copy_count;
    plan.total_bytes += item.byte_size;
    if (item.target == TargetKind::GameDir) plan.game_bytes += item.byte_size;
    else if (item.target == TargetKind::FirmwareDir) plan.firmware_bytes += item.byte_size;
  }
  return plan;
}

inline std::string UniqueTempSuffix() {
  static std::atomic<uint64_t> seq{0};
  const uint64_t n = ++seq;
  const uint64_t t = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
  return std::to_string(t) + "-" + std::to_string(n);
}

inline bool AtomicReplaceFile(const fs::path& tmp, const fs::path& dest, std::string* err) {
#ifdef _WIN32
  if (MoveFileExW(tmp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING) != 0) return true;
  if (err) *err = "Windows rename failed (error " + std::to_string(GetLastError()) + ")";
  return false;
#else
  std::error_code ec;
  fs::rename(tmp, dest, ec);
  if (!ec) return true;
  if (err) *err = ec.message();
  return false;
#endif
}

inline bool CopyFileChunked(const fs::path& src, const fs::path& dst, std::atomic<uint64_t>* bytes_done,
                            const std::atomic<bool>* cancel, std::string* err) {
  std::ifstream in(src, std::ios::binary);
  if (!in) {
    if (err) *err = "could not open source file";
    return false;
  }
  std::ofstream out(dst, std::ios::binary | std::ios::trunc);
  if (!out) {
    if (err) *err = "could not create destination file";
    return false;
  }
  constexpr size_t kChunk = 1 << 20;   // 1 MB
  std::vector<char> buf(kChunk);
  while (in) {
    if (cancel && cancel->load(std::memory_order_relaxed)) {
      out.close();
      std::error_code ec;
      fs::remove(dst, ec);
      if (err) *err = "cancelled";
      return false;
    }
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const std::streamsize got = in.gcount();
    if (got > 0) {
      out.write(buf.data(), got);
      if (!out) {
        out.close();
        std::error_code ec;
        fs::remove(dst, ec);
        if (err) *err = "write failed (disk full or permission denied)";
        return false;
      }
      if (bytes_done) bytes_done->fetch_add(static_cast<uint64_t>(got), std::memory_order_relaxed);
    }
  }
  if (!in.eof() && in.fail()) {
    out.close();
    std::error_code ec;
    fs::remove(dst, ec);
    if (err) *err = "read failed";
    return false;
  }
  out.flush();
  if (!out) {
    out.close();
    std::error_code ec;
    fs::remove(dst, ec);
    if (err) *err = "flush failed (disk full or I/O error)";
    return false;
  }
  out.close();
  return true;
}

inline bool StageAndReplaceFile(const fs::path& src, const fs::path& dest, std::atomic<uint64_t>* bytes_done,
                                const std::atomic<bool>* cancel, bool* replaced, std::string* err) {
  if (replaced) *replaced = false;
  std::error_code ec;
  fs::create_directories(dest.parent_path(), ec);
  if (ec) {
    if (err) *err = "could not create destination folder: " + ec.message();
    return false;
  }
  const fs::path tmp = dest.parent_path() /
                       path_util::Utf8Path(".import-" + path_util::PathUtf8(dest.filename()) + "-" +
                                           UniqueTempSuffix() + ".tmp");
  if (!CopyFileChunked(src, tmp, bytes_done, cancel, err)) {
    std::error_code rm_ec;
    fs::remove(tmp, rm_ec);
    return false;
  }
  const bool existed = fs::exists(dest, ec) && !ec;
  if (!AtomicReplaceFile(tmp, dest, err)) {
    std::error_code rm_ec;
    fs::remove(tmp, rm_ec);
    return false;
  }
  if (replaced) *replaced = existed;
  return true;
}

template <class RenameFn, class RemoveAllFn>
inline bool SwapStagedDir(const fs::path& tmp_dir, const fs::path& dest, const fs::path& old_dir, bool existed,
                          RenameFn&& rename_fn, RemoveAllFn&& remove_all_fn, bool* replaced, std::string* err) {
  if (replaced) *replaced = false;
  std::error_code ec;
  if (existed) {
    rename_fn(dest, old_dir, ec);
    if (ec) {
      std::error_code rm_ec;
      remove_all_fn(tmp_dir, rm_ec);
      if (err) *err = "could not replace existing folder: " + ec.message();
      return false;
    }
    rename_fn(tmp_dir, dest, ec);
    if (ec) {
      std::error_code rb_ec;
      rename_fn(old_dir, dest, rb_ec);
      std::error_code rm_ec;
      remove_all_fn(tmp_dir, rm_ec);
      if (rb_ec) {
        if (err) {
          *err = "could not move staged folder into place (" + ec.message() + "); previous folder kept at " +
                 path_util::PathUtf8(old_dir);
        }
      } else if (err) {
        *err = "could not move staged folder into place: " + ec.message();
      }
      return false;
    }
    std::error_code rm_ec;
    remove_all_fn(old_dir, rm_ec);
    if (replaced) *replaced = true;
    return true;
  }

  rename_fn(tmp_dir, dest, ec);
  if (ec) {
    std::error_code rm_ec;
    remove_all_fn(tmp_dir, rm_ec);
    if (err) *err = "could not move staged folder into place: " + ec.message();
    return false;
  }
  return true;
}

inline bool StageAndReplaceDir(const fs::path& src, const fs::path& dest, std::atomic<uint64_t>* bytes_done,
                               const std::atomic<bool>* cancel, bool* replaced, std::string* err) {
  if (replaced) *replaced = false;
  std::error_code ec;
  fs::create_directories(dest.parent_path(), ec);
  if (ec) {
    if (err) *err = "could not create destination folder: " + ec.message();
    return false;
  }
  const std::string suffix = UniqueTempSuffix();
  const fs::path tmp_dir = dest.parent_path() /
                           path_util::Utf8Path(".import-" + path_util::PathUtf8(dest.filename()) + "-" + suffix + ".tmp");
  const fs::path old_dir = dest.parent_path() /
                           path_util::Utf8Path(".import-" + path_util::PathUtf8(dest.filename()) + "-" + suffix + ".old");

  auto cleanup_tmp = [&] {
    std::error_code rm_ec;
    fs::remove_all(tmp_dir, rm_ec);
  };

  fs::create_directories(tmp_dir, ec);
  if (ec) {
    if (err) *err = "could not create staging folder: " + ec.message();
    return false;
  }

  for (fs::recursive_directory_iterator it(src, ec), end; !ec && it != end; it.increment(ec)) {
    if (cancel && cancel->load(std::memory_order_relaxed)) {
      cleanup_tmp();
      if (err) *err = "cancelled";
      return false;
    }
    std::error_code rel_ec;
    const fs::path rel = fs::relative(it->path(), src, rel_ec);
    if (rel_ec || rel.empty()) {
      cleanup_tmp();
      if (err) *err = "could not compute relative path";
      return false;
    }
    const fs::path out_path = tmp_dir / rel;
    std::error_code type_ec;
    if (it->is_directory(type_ec) && !type_ec) {
      fs::create_directories(out_path, type_ec);
      if (type_ec) {
        cleanup_tmp();
        if (err) *err = "could not create subfolder: " + type_ec.message();
        return false;
      }
    } else if (it->is_regular_file(type_ec) && !type_ec) {
      fs::create_directories(out_path.parent_path(), type_ec);
      if (!CopyFileChunked(it->path(), out_path, bytes_done, cancel, err)) {
        cleanup_tmp();
        return false;
      }
    }
  }
  if (ec) {
    cleanup_tmp();
    if (err) *err = "error reading source folder: " + ec.message();
    return false;
  }

  const bool existed = fs::exists(dest, ec) && !ec;
  return SwapStagedDir(
      tmp_dir, dest, old_dir, existed,
      [](const fs::path& from, const fs::path& to, std::error_code& rec) { fs::rename(from, to, rec); },
      [](const fs::path& p, std::error_code& rec) { fs::remove_all(p, rec); }, replaced, err);
}

inline std::string FormatMb(uint64_t bytes) {
  char buf[32];
  const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
  if (mb >= 10.0) std::snprintf(buf, sizeof buf, "%.0f MB", mb);
  else std::snprintf(buf, sizeof buf, "%.1f MB", mb);
  return buf;
}

inline std::string FormatSummary(const ImportResult& r, const fs::path& game_dir, const fs::path& firmware_dir) {
  const int total_ok = r.imported + r.replaced;
  if (r.cancelled) {
    if (total_ok > 0) return "Import cancelled (" + std::to_string(total_ok) + " imported before cancel)";
    return "Import cancelled";
  }
  std::string out;
  if (total_ok == 1) {
    const std::string verb = r.replaced == 1 ? "Replaced " : "Imported ";
    out = verb + (r.imported_names.empty() ? "1 file" : r.imported_names.front());
  } else if (total_ok > 1) {
    out = "Imported " + std::to_string(total_ok) + " items";
  } else if (r.already_present > 0 && r.errors.empty()) {
    out = "Already in folder: " + (r.already_names.empty() ? std::to_string(r.already_present) + " item(s)"
                                                           : r.already_names.front());
  }

  if (r.imported_temptube && !r.imported_tempest) {
    std::error_code ec;
    if (!fs::exists(game_dir / "tempest.zip", ec)) {
      if (!out.empty()) out += " (also add tempest.zip for Tempest 1981)";
    }
  }
  if (r.imported_font_pup && !r.imported_system_pup) {
    std::error_code ec;
    if (!fs::exists(firmware_dir / "PSVUPDAT.PUP", ec)) {
      if (!out.empty()) out += " (also add PSVUPDAT.PUP for Vita Firmware)";
    }
  }

  if (!r.errors.empty()) {
    const std::string err_part =
        r.errors.size() == 1 ? r.errors.front()
                             : (r.errors.front() + " (+" + std::to_string(r.errors.size() - 1) + " more)");
    if (out.empty()) out = err_part;
    else out += " - " + err_part;
  }
  if (out.empty()) out = "Nothing to import";
  return out;
}

inline bool SameVolume(const fs::path& a, const fs::path& b) {
  std::error_code ec;
  fs::create_directories(a, ec);
  ec.clear();
  fs::create_directories(b, ec);
#ifdef _WIN32
  wchar_t va[MAX_PATH] = {}, vb[MAX_PATH] = {};
  if (GetVolumePathNameW(a.c_str(), va, MAX_PATH) && GetVolumePathNameW(b.c_str(), vb, MAX_PATH)) {
    return _wcsicmp(va, vb) == 0;
  }
  return a.root_name() == b.root_name();
#else
  struct stat sa = {}, sb = {};
  if (::stat(a.c_str(), &sa) == 0 && ::stat(b.c_str(), &sb) == 0) {
    return sa.st_dev == sb.st_dev;
  }
  return false;
#endif
}

using AvailableBytesFn = std::function<bool(const fs::path&, uint64_t*)>;

inline bool DefaultAvailableBytes(const fs::path& dir, uint64_t* out) {
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) return false;
  const fs::space_info si = fs::space(dir, ec);
  if (ec) return false;
  *out = static_cast<uint64_t>(si.available);
  return true;
}

// Executes a planned batch synchronously (called directly in tests or from a background worker thread in the launcher).
inline ImportResult ExecuteBatch(const BatchPlan& plan, const fs::path& game_dir, const fs::path& firmware_dir,
                                 std::atomic<uint64_t>* bytes_done = nullptr, std::atomic<int>* items_done = nullptr,
                                 const std::atomic<bool>* cancel = nullptr,
                                 std::function<void(const std::string&)> on_item = {},
                                 AvailableBytesFn avail_fn = DefaultAvailableBytes) {
  ImportResult res;
  for (const ClassifiedItem& item : plan.items) {
    if (item.skipped_sidecar) {
      ++res.skipped_sidecars;
      continue;
    }
    if (!item.error.empty()) {
      ++res.failed;
      res.errors.push_back(item.error);
      continue;
    }
    if (item.already_in_place) {
      ++res.already_present;
      res.already_names.push_back(item.dest_name);
    }
  }

  // Pre-flight free-space check (combined when game_dir and firmware_dir share a volume).
  auto check_space = [&](const fs::path& dir, uint64_t needed, const char* label) -> bool {
    if (needed == 0) return true;
    uint64_t avail = 0;
    if (avail_fn && avail_fn(dir, &avail) && avail < needed) {
      ++res.failed;
      res.errors.push_back(std::string("not enough disk space in ") + label + " (need " + FormatMb(needed) + ", " +
                           FormatMb(avail) + " free)");
      return false;
    }
    return true;
  };
  bool game_space_ok = true;
  bool fw_space_ok = true;
  if (plan.game_bytes > 0 && plan.firmware_bytes > 0 && SameVolume(game_dir, firmware_dir)) {
    const bool ok = check_space(game_dir, plan.game_bytes + plan.firmware_bytes, "destination volume");
    game_space_ok = ok;
    fw_space_ok = ok;
  } else {
    game_space_ok = check_space(game_dir, plan.game_bytes, "game folder");
    fw_space_ok = check_space(firmware_dir, plan.firmware_bytes, "Vita firmware folder");
  }

  for (const ClassifiedItem& item : plan.items) {
    if (!item.ok() || item.already_in_place) continue;
    if (cancel && cancel->load(std::memory_order_relaxed)) {
      res.cancelled = true;
      break;
    }
    if (item.target == TargetKind::GameDir && !game_space_ok) continue;
    if (item.target == TargetKind::FirmwareDir && !fw_space_ok) continue;

    if (on_item) on_item(item.dest_name);
    const fs::path dest = DestinationFor(item, game_dir, firmware_dir);
    bool replaced = false;
    std::string err;
    const bool ok = item.is_directory
                        ? StageAndReplaceDir(item.source, dest, bytes_done, cancel, &replaced, &err)
                        : StageAndReplaceFile(item.source, dest, bytes_done, cancel, &replaced, &err);
    if (items_done) items_done->fetch_add(1, std::memory_order_relaxed);
    if (ok) {
      if (replaced) ++res.replaced;
      else ++res.imported;
      res.imported_names.push_back(item.dest_name);
      if (item.kind == ItemKind::T81Rom) {
        if (item.dest_name == "tempest.zip") res.imported_tempest = true;
        else if (item.dest_name == "temptube.zip") res.imported_temptube = true;
      } else if (item.kind == ItemKind::VitaFirmware) {
        if (item.dest_name == "PSVUPDAT.PUP") res.imported_system_pup = true;
        else if (item.dest_name == "PSP2UPDAT.PUP") res.imported_font_pup = true;
      }
    } else if (cancel && cancel->load(std::memory_order_relaxed)) {
      res.cancelled = true;
      break;
    } else {
      ++res.failed;
      res.errors.push_back(item.dest_name + ": " + err);
    }
  }

  res.summary = FormatSummary(res, game_dir, firmware_dir);
  return res;
}

// Background import job managed by the launcher's main loop (same pattern as t3kc::Job).
struct Job {
  std::atomic<uint64_t> bytes_done{0};
  std::atomic<uint64_t> bytes_total{0};
  std::atomic<int> items_done{0};
  std::atomic<int> items_total{0};
  std::atomic<bool> finished{false};
  std::atomic<bool> cancel{false};
  uint64_t started_ns = 0;
  std::mutex m;
  std::string current_name;
  ImportResult result;
  std::thread worker;

  ~Job() {
    if (worker.joinable()) {
      cancel.store(true, std::memory_order_relaxed);
      worker.join();
    }
  }
};

inline void StartJob(Job* job, BatchPlan plan, fs::path game_dir, fs::path firmware_dir, uint64_t started_ns) {
  job->bytes_done = 0;
  job->bytes_total = plan.total_bytes;
  job->items_done = 0;
  job->items_total = plan.copy_count;
  job->finished = false;
  job->cancel = false;
  job->started_ns = started_ns;
  job->worker = std::thread([job, plan = std::move(plan), game_dir = std::move(game_dir),
                             firmware_dir = std::move(firmware_dir)]() mutable {
    ImportResult r = ExecuteBatch(
        plan, game_dir, firmware_dir, &job->bytes_done, &job->items_done, &job->cancel,
        [job](const std::string& name) {
          std::lock_guard<std::mutex> lk(job->m);
          job->current_name = name;
        });
    {
      std::lock_guard<std::mutex> lk(job->m);
      job->result = std::move(r);
    }
    job->finished.store(true, std::memory_order_release);
  });
}

// Returns true when an incoming drag-and-drop or dialog import can start right now.
inline bool CanAcceptImport(bool child_active, bool t3k_prompt_or_job_active, bool launch_warp_active,
                            bool import_active) {
  return !child_active && !t3k_prompt_or_job_active && !launch_warp_active && !import_active;
}

// Returns true when the progress overlay should be visible for an active import job
// (immediately for >= 10 MB copies, or after 150 ms so tiny files like .zrif don't flicker a modal).
inline bool ShouldShowProgressOverlay(uint64_t bytes_total, uint64_t elapsed_ns) {
  constexpr uint64_t kLargeBytes = 10ull * 1024ull * 1024ull;
  constexpr uint64_t kDelayNs = 150000000ull;   // 150 ms
  return bytes_total >= kLargeBytes || elapsed_ns >= kDelayNs;
}

}  // namespace launcher_import
