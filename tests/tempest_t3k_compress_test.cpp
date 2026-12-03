// tempest_t3k_compress_test.cpp - verifies LinkCount, runtime libsndfile loading, synthetic ISO -> Compressed Disc
// (.nuz) encoding, raw-sector preservation, and stb_vorbis sample-accurate decode.
#include "t3k_compress.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

namespace fs = std::filesystem;

namespace {

constexpr uint32_t kSector = 2048;
constexpr uint32_t kTableOff = 0x104340;
constexpr int kTracks = 19;

int g_failures = 0;

void Check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

void PutLe32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v & 0xFF);
  p[1] = uint8_t((v >> 8) & 0xFF);
  p[2] = uint8_t((v >> 16) & 0xFF);
  p[3] = uint8_t((v >> 24) & 0xFF);
}

void PutBe32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t((v >> 24) & 0xFF);
  p[1] = uint8_t((v >> 16) & 0xFF);
  p[2] = uint8_t((v >> 8) & 0xFF);
  p[3] = uint8_t(v & 0xFF);
}

uint32_t Le32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24); }
uint64_t Le64(const uint8_t* p) { return uint64_t(Le32(p)) | (uint64_t(Le32(p + 4)) << 32); }

void AddDirEntry(std::vector<uint8_t>& dir, size_t& pos, const std::string& name, uint32_t lba, uint32_t size,
                 bool is_dir) {
  const uint8_t nl = uint8_t(name.size());
  uint8_t len = uint8_t(33 + nl + ((nl % 2 == 0) ? 1 : 0));
  if ((pos % kSector) + len > kSector) pos = (pos / kSector + 1) * kSector;
  dir[pos + 0] = len;
  PutLe32(&dir[pos + 2], lba);
  PutBe32(&dir[pos + 6], lba);
  PutLe32(&dir[pos + 10], size);
  PutBe32(&dir[pos + 14], size);
  dir[pos + 25] = is_dir ? 2 : 0;
  dir[pos + 32] = nl;
  std::memcpy(&dir[pos + 33], name.data(), nl);
  pos += len;
}

struct SynthDisc {
  uint32_t total_sectors = 0;
  uint32_t dat_lba = 0;
  uint32_t dat_sectors = 0;
  uint32_t track_sectors = 0;
  std::vector<uint8_t> image;
};

SynthDisc BuildSyntheticT3kIso() {
  // Layout:
  //   0..15: system area (deterministic pattern)
  //   16:    ISO9660 Primary Volume Descriptor
  //   17:    root directory (contains NUON dir)
  //   18:    NUON directory (contains NUON.RUN and NUON.DAT)
  //   19..(19+run_sectors-1): NUON.RUN (contains 19-track big-endian block table at +0x104340)
  //   dat_lba..(dat_lba+19*track_sectors-1): NUON.DAT (19 big-endian 16-bit stereo 32 kHz PCM tracks)
  //   tail: 4 sectors of deterministic trailing data
  const uint32_t run_size = kTableOff + kTracks * 8 + 64;
  const uint32_t run_sectors = (run_size + kSector - 1) / kSector;
  const uint32_t run_lba = 19;
  const uint32_t dat_lba = run_lba + run_sectors;
  const uint32_t track_sectors = 4;   // 4 * 512 = 2048 stereo frames per track (~64 ms at 32 kHz)
  const uint32_t dat_sectors = kTracks * track_sectors;
  const uint32_t tail_sectors = 4;
  const uint32_t total_sectors = dat_lba + dat_sectors + tail_sectors;

  SynthDisc out;
  out.total_sectors = total_sectors;
  out.dat_lba = dat_lba;
  out.dat_sectors = dat_sectors;
  out.track_sectors = track_sectors;
  out.image.assign(size_t(total_sectors) * kSector, 0);

  // Fill system area and trailing sectors with recognizable bytes to verify raw-sector copy.
  for (size_t i = 0; i < 16 * kSector; ++i) out.image[i] = uint8_t((i * 31 + 7) & 0xFF);
  const size_t tail_off = size_t(dat_lba + dat_sectors) * kSector;
  for (size_t i = 0; i < tail_sectors * kSector; ++i) out.image[tail_off + i] = uint8_t((i * 17 + 0xA5) & 0xFF);

  // PVD at sector 16
  uint8_t* pvd = out.image.data() + 16 * kSector;
  pvd[0] = 1;
  std::memcpy(pvd + 1, "CD001", 5);
  pvd[6] = 1;
  PutLe32(pvd + 80, total_sectors);
  PutBe32(pvd + 84, total_sectors);
  // Root directory record at PVD + 156
  pvd[156 + 0] = 34;
  PutLe32(pvd + 156 + 2, 17);
  PutLe32(pvd + 156 + 10, kSector);
  pvd[156 + 25] = 2;

  // Root dir at sector 17
  std::vector<uint8_t> root_dir(kSector, 0);
  size_t pos = 0;
  AddDirEntry(root_dir, pos, std::string(1, '\0'), 17, kSector, true);
  AddDirEntry(root_dir, pos, std::string(1, '\1'), 17, kSector, true);
  AddDirEntry(root_dir, pos, "NUON", 18, kSector, true);
  std::memcpy(out.image.data() + 17 * kSector, root_dir.data(), kSector);

  // NUON dir at sector 18
  std::vector<uint8_t> nuon_dir(kSector, 0);
  pos = 0;
  AddDirEntry(nuon_dir, pos, std::string(1, '\0'), 18, kSector, true);
  AddDirEntry(nuon_dir, pos, std::string(1, '\1'), 17, kSector, true);
  AddDirEntry(nuon_dir, pos, "NUON.RUN;1", run_lba, run_size, false);
  AddDirEntry(nuon_dir, pos, "NUON.DAT;1", dat_lba, dat_sectors * kSector, false);
  std::memcpy(out.image.data() + 18 * kSector, nuon_dir.data(), kSector);

  // NUON.RUN music table at run_lba * kSector + kTableOff
  uint8_t* tbl = out.image.data() + size_t(run_lba) * kSector + kTableOff;
  for (uint32_t t = 0; t < kTracks; ++t) {
    PutBe32(tbl + t * 8, t * track_sectors);
    PutBe32(tbl + t * 8 + 4, (t + 1) * track_sectors);
  }

  // NUON.DAT: 19 big-endian stereo 16-bit sine tracks
  const uint32_t frames_per_track = track_sectors * (kSector / 4);
  for (uint32_t t = 0; t < kTracks; ++t) {
    uint8_t* dst = out.image.data() + size_t(dat_lba + t * track_sectors) * kSector;
    const double freq = 220.0 + 40.0 * t;
    for (uint32_t f = 0; f < frames_per_track; ++f) {
      const double phase = 2.0 * 3.14159265358979323846 * freq * f / 32000.0;
      const int16_t l = int16_t(std::sin(phase) * 12000.0);
      const int16_t r = int16_t(std::cos(phase) * 12000.0);
      dst[f * 4 + 0] = uint8_t((uint16_t(l) >> 8) & 0xFF);
      dst[f * 4 + 1] = uint8_t(uint16_t(l) & 0xFF);
      dst[f * 4 + 2] = uint8_t((uint16_t(r) >> 8) & 0xFF);
      dst[f * 4 + 3] = uint8_t(uint16_t(r) & 0xFF);
    }
  }
  return out;
}

struct TempDir {
  fs::path path;
  TempDir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() / ("tempest_t3k_compress_test_" + std::to_string(stamp));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

}  // namespace

int main() {
  TempDir tmp;

  // 1. LinkCount test
  {
    const fs::path a = tmp.path / "disc.iso";
    const fs::path b = tmp.path / "disc_link.iso";
    {
      std::ofstream f(a, std::ios::binary);
      f << "hello";
    }
    Check(t3kc::LinkCount(a) == 1, "LinkCount is 1 for single file");
    std::error_code ec;
    fs::create_hard_link(a, b, ec);
    if (!ec) {
      Check(t3kc::LinkCount(a) == 2, "LinkCount is 2 after hard link");
      fs::remove(b, ec);
      Check(t3kc::LinkCount(a) == 1, "LinkCount returns to 1 after removing hard link");
    }
  }

  // 2. Build synthetic ISO9660 Tempest 3000 disc
  const SynthDisc disc = BuildSyntheticT3kIso();
  const fs::path iso_path = tmp.path / "Tempest 3000.iso";
  const fs::path nuz_path = tmp.path / "Tempest 3000.nuz";
  {
    std::ofstream f(iso_path, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(disc.image.data()), std::streamsize(disc.image.size()));
  }

  // 3. Missing libsndfile fails cleanly with actionable error
  {
    SDL_setenv_unsafe("T3KC_SNDFILE", (tmp.path / "nonexistent_libsndfile.dylib").string().c_str(), 1);
    t3kc::Job job;
    t3kc::Start(&job, iso_path, nuz_path, tmp.path);
    while (job.phase != 3) SDL_Delay(10);
    job.worker.join();
    Check(!job.ok, "compression fails cleanly when libsndfile cannot be loaded");
    Check(!job.error.empty(), "missing libsndfile reports an error message");
    Check(!fs::exists(nuz_path), "no .nuz created on missing libsndfile");
    SDL_unsetenv_unsafe("T3KC_SNDFILE");
  }

  // 4. Probe host libsndfile; skip with 77 if absent on CI host
  const std::string found_lib = t3kc::FindSndfile(tmp.path);
  if (found_lib.empty()) {
    std::fprintf(stdout, "tempest_t3k_compress_test: skipping Vorbis encode test (libsndfile not installed)\n");
    return g_failures == 0 ? 77 : 1;
  }

  // 5. Full synthetic ISO -> Compressed Disc (.nuz) round-trip and stb_vorbis verification
  {
    t3kc::Job job;
    t3kc::Start(&job, iso_path, nuz_path, tmp.path);
    while (job.phase != 3) SDL_Delay(10);
    job.worker.join();
    if (!job.ok) std::fprintf(stderr, "compress error: %s\n", job.error.c_str());
    Check(job.ok, "synthetic ISO compresses to .nuz cleanly");
    Check(job.tracks_done == kTracks, "all 19 tracks encoded");
    Check(fs::exists(nuz_path), ".nuz output file exists");
    Check(!fs::exists(fs::path(nuz_path.string() + ".tmp")), "no leftover .nuz.tmp file");
  }

  // 6. Verify LLNUONZ1 container, bit-exact raw sectors, and stb_vorbis decode of every track
  {
    std::ifstream in(nuz_path, std::ios::binary);
    std::vector<uint8_t> nuz((std::istreambuf_iterator<char>(in)), {});
    Check(nuz.size() >= 32, ".nuz has header");
    Check(std::memcmp(nuz.data(), "LLNUONZ1", 8) == 0, ".nuz magic is LLNUONZ1");
    const uint32_t ver = Le32(nuz.data() + 8);
    const uint32_t total = Le32(nuz.data() + 12);
    const uint32_t seg_count = Le32(nuz.data() + 16);
    Check(ver == 1, ".nuz version is 1");
    Check(total == disc.total_sectors, ".nuz total sectors match ISO");
    Check(seg_count == kTracks + 2, ".nuz has 21 segments (raw before + 19 tracks + raw after)");

    const uint32_t expect_frames = disc.track_sectors * (kSector / 4);
    int vorbis_tracks = 0;
    for (uint32_t s = 0; s < seg_count; ++s) {
      const uint8_t* rec = nuz.data() + 32 + size_t(s) * 32;
      const uint32_t first = Le32(rec + 0);
      const uint32_t count = Le32(rec + 4);
      const uint32_t kind = Le32(rec + 8);
      const uint64_t off = Le64(rec + 16);
      const uint64_t size = Le64(rec + 24);
      Check(off + size <= nuz.size(), "segment bounds inside .nuz");
      if (kind == 0) {
        Check(size == uint64_t(count) * kSector, "raw segment size matches sector count");
        Check(std::memcmp(nuz.data() + off, disc.image.data() + size_t(first) * kSector, size_t(size)) == 0,
              "raw segment bytes match original ISO");
      } else if (kind == 1) {
        int err = 0;
        stb_vorbis* v = stb_vorbis_open_memory(nuz.data() + off, int(size), &err, nullptr);
        Check(v != nullptr, "stb_vorbis opens Vorbis segment");
        if (v) {
          const stb_vorbis_info vi = stb_vorbis_get_info(v);
          const unsigned int samples = stb_vorbis_stream_length_in_samples(v);
          Check(vi.sample_rate == 32000 && vi.channels == 2, "Vorbis stream is 32 kHz stereo");
          Check(samples == expect_frames, "Vorbis stream length matches PCM track exactly");
          stb_vorbis_close(v);
        }
        ++vorbis_tracks;
      }
    }
    Check(vorbis_tracks == kTracks, "all 19 Vorbis segments verified");
  }

  if (g_failures != 0) {
    std::fprintf(stderr, "tempest_t3k_compress_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::fprintf(stdout, "tempest_t3k_compress_test: passed (libsndfile=%s, 19 tracks verified)\n", found_lib.c_str());
  return 0;
}
