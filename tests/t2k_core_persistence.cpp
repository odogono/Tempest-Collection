// t2k_core_persistence.cpp - ROM-free Virtual Jaguar core, Jaguar Save State, and Cartridge EEPROM verification.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "atomic_file.h"
#include "host.h"
#include "t2k_persist.h"

namespace fs = std::filesystem;

namespace {

void Require(bool cond, const char* what) {
  if (!cond) {
    std::fprintf(stderr, "t2k_core_persistence: FAILED: %s\n", what);
    std::exit(1);
  }
}

void PutBE32(std::vector<uint8_t>& buf, size_t off, uint32_t v) {
  buf[off + 0] = uint8_t(v >> 24);
  buf[off + 1] = uint8_t(v >> 16);
  buf[off + 2] = uint8_t(v >> 8);
  buf[off + 3] = uint8_t(v);
}

void PutBE16(std::vector<uint8_t>& buf, size_t off, uint16_t v) {
  buf[off + 0] = uint8_t(v >> 8);
  buf[off + 1] = uint8_t(v);
}

// Build a minimal valid 1 MiB Jaguar cartridge image (.j64) with a 32-bit ROM header and a 68K NOP/BRA loop.
std::vector<uint8_t> BuildSyntheticCartridge() {
  std::vector<uint8_t> rom(1024u * 1024u, 0x00u);
  PutBE32(rom, 0x0400, 0x04040404u);  // 32-bit cartridge bus width
  PutBE32(rom, 0x0404, 0x00802000u);  // entry point ($802000)
  PutBE16(rom, 0x2000, 0x4E71u);      // NOP
  PutBE16(rom, 0x2002, 0x60FEu);      // BRA.S -2
  return rom;
}

std::vector<uint8_t> ReadFileBytes(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), {});
}

bool HasTempFiles(const fs::path& dir) {
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(dir, ec)) {
    const std::string name = entry.path().filename().string();
    if (name.find(".tmp") != std::string::npos) return true;
  }
  return false;
}

struct TempDir {
  fs::path path;
  TempDir() {
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() / ("t2k_core_persistence_" + std::to_string(stamp));
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path, ec);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

}  // namespace

int main() {
  TempDir tmp;
  const fs::path rom_path = tmp.path / "synthetic_test.j64";
  const fs::path udir = tmp.path / "userdata";
  std::error_code ec;
  fs::create_directories(udir, ec);

  const auto rom = BuildSyntheticCartridge();
  std::string err;
  Require(atomic_file::Write(rom_path, rom.data(), rom.size(), &err), "write synthetic cart");
  Require(!HasTempFiles(tmp.path), "no leftover temp files after atomic_file::Write");

  // Unique temp file isolation: a pre-existing fixed ".tmp" file must never be opened or removed.
  {
    const fs::path probe = tmp.path / "probe.bin";
    const fs::path fixed_tmp = probe.string() + ".tmp";
    const char sentinel[] = "sentinel";
    {
      std::ofstream s(fixed_tmp, std::ios::binary);
      s.write(sentinel, sizeof(sentinel) - 1);
    }
    const char payload[] = "fresh-data";
    Require(atomic_file::Write(probe, payload, sizeof(payload) - 1, &err), "write probe with fixed .tmp present");
    Require(ReadFileBytes(fixed_tmp) == std::vector<uint8_t>(sentinel, sentinel + sizeof(sentinel) - 1),
            "atomic_file::Write uses unique temp path and does not touch fixed .tmp");
    fs::remove(fixed_tmp, ec);
    fs::remove(probe, ec);
  }

#ifndef _WIN32
  // Parent directory sync failure must be reported and distinguished from pre-rename failure.
  if (::geteuid() != 0) {
    const fs::path nosync_dir = tmp.path / "nosync";
    fs::create_directories(nosync_dir, ec);
    Require(::chmod(nosync_dir.c_str(), 0300) == 0, "chmod 0300 nosync dir");
    const fs::path target = nosync_dir / "sync_test.bin";
    const char payload[] = "renamed-but-unsynced";
    std::string sync_err;
    const atomic_file::WriteResult res =
        atomic_file::WriteDetailed(target, payload, sizeof(payload) - 1, &sync_err);
    Require(::chmod(nosync_dir.c_str(), 0700) == 0, "restore chmod 0700 nosync dir");
    Require(res == atomic_file::WriteResult::kPostRenameSyncError,
            "parent dir open/fsync failure reports kPostRenameSyncError");
    Require(!sync_err.empty(), "parent dir sync error message populated");
    Require(ReadFileBytes(target) == std::vector<uint8_t>(payload, payload + sizeof(payload) - 1),
            "target file was replaced before sync error");
    fs::remove_all(nosync_dir, ec);
  }
#endif

  Require(host::Load(rom_path.string(), udir.string(), &err), "host::Load synthetic cart");
  Require(host::Fps() > 50.0 && host::Fps() < 70.0, "host::Fps in NTSC/PAL range");
  Require(host::SampleRate() > 40000.0, "host::SampleRate valid");

  // Run headless frames and verify video + audio output.
  host::Audio().clear();
  for (int i = 0; i < 6; ++i) host::RunFrame();
  const host::Frame& fr = host::LastFrame();
  Require(fr.width > 0 && fr.height > 0, "video frame produced");
  Require(fr.pixels.size() == size_t(fr.width) * fr.height, "video pixel buffer size matches dimensions");
  Require(!host::Audio().empty(), "audio samples produced");

  // Cartridge EEPROM persistence + atomic backup behavior.
  size_t eeprom_size = 0;
  uint8_t* eeprom_mem = host::SaveRam(&eeprom_size);
  Require(eeprom_mem != nullptr && eeprom_size >= 128, "Cartridge EEPROM SaveRam available");

  t2k_persist::Eeprom eeprom;
  eeprom.Load(udir);
  Require(eeprom.SaveIfChanged(&err), "initial no-op SaveIfChanged");
  Require(!fs::exists(udir / "tempest2000.eeprom", ec), "unchanged EEPROM not written");

  std::vector<uint8_t> pattern_a(eeprom_size);
  std::vector<uint8_t> pattern_b(eeprom_size);
  std::vector<uint8_t> pattern_c(eeprom_size);
  std::vector<uint8_t> pattern_d(eeprom_size);
  for (size_t i = 0; i < eeprom_size; ++i) {
    pattern_a[i] = uint8_t((i * 7u + 0xA5u) & 0xFFu);
    pattern_b[i] = uint8_t((i * 13u + 0x5Au) & 0xFFu);
    pattern_c[i] = uint8_t((i * 19u + 0x3Cu) & 0xFFu);
    pattern_d[i] = uint8_t((i * 23u + 0xC3u) & 0xFFu);
  }

  std::memcpy(eeprom_mem, pattern_a.data(), eeprom_size);
  Require(eeprom.SaveIfChanged(&err), "save EEPROM pattern A");
  Require(ReadFileBytes(udir / "tempest2000.eeprom") == pattern_a, "EEPROM file matches pattern A");
  Require(!HasTempFiles(udir), "no leftover EEPROM temp files");

  std::memcpy(eeprom_mem, pattern_b.data(), eeprom_size);
  Require(eeprom.SaveIfChanged(&err), "save EEPROM pattern B");
  Require(ReadFileBytes(udir / "tempest2000.eeprom") == pattern_b, "EEPROM file matches pattern B");
  Require(ReadFileBytes((udir / "tempest2000.eeprom").string() + ".bak") == pattern_a, "EEPROM .bak holds pattern A");

  // Jaguar Save State slot persistence & Cartridge EEPROM decoupling on load.
  Require(t2k_persist::SlotInfo(udir, 1) == "slot 1: empty", "empty slot info");
  Require(t2k_persist::SaveStateSlot(udir, 1, &err), "save Jaguar Save State slot 1");
  const fs::path slot1 = t2k_persist::StatePath(udir, 1);
  Require(fs::exists(slot1, ec) && fs::file_size(slot1, ec) > 0, "slot1.state created");
  Require(!HasTempFiles(slot1.parent_path()), "no leftover state temp files");
  const std::string info = t2k_persist::SlotInfo(udir, 1);
  Require(info.rfind("slot 1: ", 0) == 0 && info != "slot 1: empty", "saved slot info formatted");

  // Advance EEPROM to pattern C after saving slot 1, then load slot 1: EEPROM must stay at pattern C.
  std::memcpy(eeprom_mem, pattern_c.data(), eeprom_size);
  Require(eeprom.SaveIfChanged(&err), "save EEPROM pattern C");
  for (int i = 0; i < 3; ++i) host::RunFrame();
  Require(t2k_persist::LoadStateSlot(udir, 1), "load Jaguar Save State slot 1");
  Require(std::memcmp(eeprom_mem, pattern_c.data(), eeprom_size) == 0,
          "loading older Jaguar Save State preserves newer Cartridge EEPROM");

  // If .bak cannot be written (e.g. blocked by a directory), SaveIfChanged must fail and keep previous EEPROM intact.
  const fs::path bak_path = (udir / "tempest2000.eeprom").string() + ".bak";
  fs::remove(bak_path, ec);
  fs::create_directory(bak_path, ec);
  std::memcpy(eeprom_mem, pattern_d.data(), eeprom_size);
  std::string bak_fail_err;
  Require(!eeprom.SaveIfChanged(&bak_fail_err), "EEPROM save fails when .bak is blocked");
  Require(!bak_fail_err.empty(), "blocked backup reports error");
  Require(ReadFileBytes(udir / "tempest2000.eeprom") == pattern_c,
          "previous EEPROM preserved when backup fails");
  fs::remove(bak_path, ec);
  Require(eeprom.SaveIfChanged(&err), "EEPROM save retries and succeeds once .bak is unblocked");
  Require(ReadFileBytes(udir / "tempest2000.eeprom") == pattern_d, "EEPROM updated to pattern D");
  Require(ReadFileBytes(bak_path) == pattern_c, "EEPROM .bak holds pattern C");

  // Reload EEPROM from disk into a zeroed buffer and verify round-trip.
  std::memset(eeprom_mem, 0, eeprom_size);
  t2k_persist::Eeprom reloaded;
  reloaded.Load(udir);
  Require(std::memcmp(eeprom_mem, pattern_d.data(), eeprom_size) == 0, "reloaded EEPROM matches pattern D");

  host::Unload();
  std::fprintf(stderr, "t2k_core_persistence: passed (%ux%u, %.2f fps, %zu-byte EEPROM, %zu-byte state)\n",
               fr.width, fr.height, host::Fps(), eeprom_size, size_t(fs::file_size(slot1, ec)));
  return 0;
}
