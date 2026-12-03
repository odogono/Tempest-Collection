// atomic_file.h - durable atomic file replacement for saves and EEPROM persistence.
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

namespace atomic_file {

enum class WriteResult {
  kOk,
  kPreRenameError,       // failed before replacing the target file; target is untouched
  kPostRenameSyncError,  // target file was replaced, but parent directory sync failed
};

WriteResult WriteDetailed(const std::filesystem::path& path, const void* data, size_t size,
                          std::string* err = nullptr);

inline bool Write(const std::filesystem::path& path, const void* data, size_t size, std::string* err = nullptr) {
  return WriteDetailed(path, data, size, err) == WriteResult::kOk;
}

WriteResult WriteWithBackupDetailed(const std::filesystem::path& path, const void* data, size_t size,
                                    std::string* err = nullptr);

inline bool WriteWithBackup(const std::filesystem::path& path, const void* data, size_t size,
                            std::string* err = nullptr) {
  return WriteWithBackupDetailed(path, data, size, err) == WriteResult::kOk;
}

}  // namespace atomic_file
