// atomic_file.h - durable atomic file replacement for saves and EEPROM persistence.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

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
#include <fcntl.h>
#include <unistd.h>
#endif

namespace atomic_file {

inline bool Write(const std::filesystem::path& path, const void* data, size_t size, std::string* err = nullptr) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path parent = path.parent_path();
  if (!parent.empty()) {
    fs::create_directories(parent, ec);
    if (ec) {
      if (err) *err = "cannot create directory: " + ec.message();
      return false;
    }
  }
  fs::path tmp = path;
  tmp += ".tmp";
  const auto* bytes = static_cast<const uint8_t*>(data);

#ifdef _WIN32
  {
    bool ok = false;
    {
      std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
      if (out) {
        if (size > 0) out.write(reinterpret_cast<const char*>(bytes), std::streamsize(size));
        out.flush();
        ok = bool(out);
      }
    }
    if (!ok) {
      fs::remove(tmp, ec);
      if (err) *err = "cannot write temporary file";
      return false;
    }
  }
  if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    fs::remove(tmp, ec);
    if (err) *err = "cannot replace target file";
    return false;
  }
#else
  {
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
      if (err) *err = "cannot create temporary file";
      return false;
    }
    bool ok = true;
    size_t off = 0;
    while (off < size) {
      ssize_t w = ::write(fd, bytes + off, size - off);
      if (w < 0) {
        if (errno == EINTR) continue;
        ok = false;
        break;
      }
      if (w == 0) {
        ok = false;
        break;
      }
      off += size_t(w);
    }
    if (ok && ::fsync(fd) != 0) ok = false;
    if (::close(fd) != 0) ok = false;
    if (!ok) {
      fs::remove(tmp, ec);
      if (err) *err = "cannot write or fsync temporary file";
      return false;
    }
  }
  fs::rename(tmp, path, ec);
  if (ec) {
    std::error_code rm_ec;
    fs::remove(tmp, rm_ec);
    if (err) *err = "cannot rename temporary file: " + ec.message();
    return false;
  }
  {
    const fs::path dir = parent.empty() ? fs::path(".") : parent;
    int dfd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY);
    if (dfd >= 0) {
      (void)::fsync(dfd);
      (void)::close(dfd);
    }
  }
#endif
  if (err) err->clear();
  return true;
}

inline bool WriteWithBackup(const std::filesystem::path& path, const void* data, size_t size,
                            std::string* err = nullptr) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (fs::exists(path, ec)) {
    fs::path bak = path;
    bak += ".bak";
    fs::copy_file(path, bak, fs::copy_options::overwrite_existing, ec);
  }
  return Write(path, data, size, err);
}

}  // namespace atomic_file
