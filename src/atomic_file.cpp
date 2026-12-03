// atomic_file.cpp - platform implementations of durable atomic file replacement.
#include "atomic_file.h"

#include <atomic>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace atomic_file {
namespace {

namespace fs = std::filesystem;

std::atomic<uint64_t> g_tmp_seq{0};

uint64_t CurrentPid() {
#ifdef _WIN32
  return static_cast<uint64_t>(GetCurrentProcessId());
#else
  return static_cast<uint64_t>(::getpid());
#endif
}

fs::path NextTempPath(const fs::path& target) {
  const uint64_t seq = g_tmp_seq.fetch_add(1, std::memory_order_relaxed);
  fs::path tmp = target;
  tmp += ".tmp." + std::to_string(CurrentPid()) + "." + std::to_string(seq);
  return tmp;
}

}  // namespace

WriteResult WriteDetailed(const fs::path& path, const void* data, size_t size, std::string* err) {
  std::error_code ec;
  const fs::path parent = path.parent_path();
  if (!parent.empty()) {
    fs::create_directories(parent, ec);
    if (ec) {
      if (err) *err = "cannot create directory: " + ec.message();
      return WriteResult::kPreRenameError;
    }
  }
  const auto* bytes = static_cast<const uint8_t*>(data);

#ifdef _WIN32
  fs::path tmp;
  HANDLE h = INVALID_HANDLE_VALUE;
  for (int attempt = 0; attempt < 128; ++attempt) {
    tmp = NextTempPath(path);
    h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) break;
    if (GetLastError() != ERROR_FILE_EXISTS) {
      if (err) *err = "cannot create temporary file";
      return WriteResult::kPreRenameError;
    }
  }
  if (h == INVALID_HANDLE_VALUE) {
    if (err) *err = "cannot allocate unique temporary file";
    return WriteResult::kPreRenameError;
  }

  bool ok = true;
  size_t off = 0;
  while (off < size) {
    const DWORD chunk = static_cast<DWORD>(size - off > 0x40000000u ? 0x40000000u : (size - off));
    DWORD written = 0;
    if (!WriteFile(h, bytes + off, chunk, &written, nullptr) || written == 0) {
      ok = false;
      break;
    }
    off += static_cast<size_t>(written);
  }
  if (ok && !FlushFileBuffers(h)) ok = false;
  if (!CloseHandle(h)) ok = false;
  if (!ok) {
    DeleteFileW(tmp.c_str());
    if (err) *err = "cannot write or flush temporary file";
    return WriteResult::kPreRenameError;
  }

  if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(tmp.c_str());
    if (err) *err = "cannot replace target file";
    return WriteResult::kPreRenameError;
  }
  if (err) err->clear();
  return WriteResult::kOk;
#else
  fs::path tmp;
  int fd = -1;
  for (int attempt = 0; attempt < 128; ++attempt) {
    tmp = NextTempPath(path);
    fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd >= 0) break;
    if (errno != EEXIST) {
      if (err) *err = std::string("cannot create temporary file: ") + std::strerror(errno);
      return WriteResult::kPreRenameError;
    }
  }
  if (fd < 0) {
    if (err) *err = "cannot allocate unique temporary file";
    return WriteResult::kPreRenameError;
  }

  bool ok = true;
  int saved_errno = 0;
  size_t off = 0;
  while (off < size) {
    ssize_t w = ::write(fd, bytes + off, size - off);
    if (w < 0) {
      if (errno == EINTR) continue;
      saved_errno = errno;
      ok = false;
      break;
    }
    if (w == 0) {
      saved_errno = EIO;
      ok = false;
      break;
    }
    off += static_cast<size_t>(w);
  }
  if (ok && ::fsync(fd) != 0) {
    saved_errno = errno;
    ok = false;
  }
  if (::close(fd) != 0 && ok) {
    saved_errno = errno;
    ok = false;
  }
  if (!ok) {
    (void)::unlink(tmp.c_str());
    if (err) *err = std::string("cannot write or fsync temporary file: ") + std::strerror(saved_errno);
    return WriteResult::kPreRenameError;
  }

  fs::rename(tmp, path, ec);
  if (ec) {
    (void)::unlink(tmp.c_str());
    if (err) *err = "cannot rename temporary file: " + ec.message();
    return WriteResult::kPreRenameError;
  }

  const fs::path dir = parent.empty() ? fs::path(".") : parent;
  int dfd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  if (dfd < 0) {
    if (err) *err = std::string("replaced target file, but cannot open parent directory for sync: ") +
                    std::strerror(errno);
    return WriteResult::kPostRenameSyncError;
  }
  int sync_errno = 0;
  bool sync_ok = (::fsync(dfd) == 0);
  if (!sync_ok) sync_errno = errno;
  if (::close(dfd) != 0 && sync_ok) {
    sync_ok = false;
    sync_errno = errno;
  }
  if (!sync_ok) {
    if (err) *err = std::string("replaced target file, but failed to sync parent directory: ") +
                    std::strerror(sync_errno);
    return WriteResult::kPostRenameSyncError;
  }

  if (err) err->clear();
  return WriteResult::kOk;
#endif
}

WriteResult WriteWithBackupDetailed(const fs::path& path, const void* data, size_t size, std::string* err) {
  std::error_code ec;
  const bool exists = fs::exists(path, ec);
  if (ec) {
    if (err) *err = "cannot inspect target file: " + ec.message();
    return WriteResult::kPreRenameError;
  }
  if (exists) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
      if (err) *err = "cannot read existing file for backup";
      return WriteResult::kPreRenameError;
    }
    std::vector<uint8_t> existing((std::istreambuf_iterator<char>(in)), {});
    if (in.bad()) {
      if (err) *err = "failed reading existing file for backup";
      return WriteResult::kPreRenameError;
    }
    fs::path bak = path;
    bak += ".bak";
    std::string bak_err;
    const WriteResult bak_res = WriteDetailed(bak, existing.data(), existing.size(), &bak_err);
    if (bak_res != WriteResult::kOk) {
      if (err) *err = "cannot write backup file: " + bak_err;
      return WriteResult::kPreRenameError;
    }
  }
  return WriteDetailed(path, data, size, err);
}

}  // namespace atomic_file
