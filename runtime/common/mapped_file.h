#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace aa {

// A file mapped read-only: its pages come from the host's file cache, shared by every process that
// maps the same file, and are read when they are first touched. No other program can write to the
// file meanwhile (it is opened without sharing writes). For local files only: a read that fails
// (a network drive gone) ends the process, as SIGBUS does on Android.
class MappedFile {
 public:
  // Throws std::runtime_error with a readable message, as read_file.
  static std::shared_ptr<const MappedFile> open(const std::filesystem::path& path, uint64_t max_size);
  ~MappedFile();
  MappedFile(const MappedFile&) = delete;
  MappedFile& operator=(const MappedFile&) = delete;
  std::span<const uint8_t> bytes() const { return bytes_; }

 private:
  MappedFile() = default;
  std::span<const uint8_t> bytes_;
  void* view_ = nullptr;           // what to unmap
  std::vector<uint8_t> content_;  // elsewhere than on Windows: the file, read
};

}  // namespace aa
