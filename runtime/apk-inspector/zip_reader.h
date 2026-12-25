#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace aa::apk {

// Limits applied to untrusted archives. Defaults are generous for real APKs
// while keeping hostile inputs (zip bombs, huge directories) bounded.
struct ZipLimits {
  uint64_t max_archive_size = 1ull << 30;     // 1 GiB
  uint32_t max_entries = 65535;
  uint64_t max_entry_size = 512ull << 20;     // uncompressed, per entry
  uint32_t max_ratio = 1000;                  // compression ratio refused above...
  uint64_t ratio_threshold = 1ull << 20;      // ...for entries larger than 1 MiB
};

struct ZipEntry {
  std::string name;
  uint16_t method = 0;  // 0 = stored, 8 = deflate
  uint16_t flags = 0;
  uint32_t crc32 = 0;
  uint64_t compressed_size = 0;
  uint64_t uncompressed_size = 0;
  uint64_t local_header_offset = 0;
  uint64_t data_offset = 0;
  // Name that would escape an extraction directory ("..", absolute, drive
  // letter, backslash, NUL). Such entries are never extracted.
  bool unsafe_name = false;
};

// Read-only view of a ZIP archive, held in memory or read in place. Opening
// validates the central directory and every local header; reading an entry
// decompresses it, checks its CRC and enforces the size limits.
class ZipArchive {
 public:
  static std::unique_ptr<ZipArchive> open(std::vector<uint8_t> data, const ZipLimits& limits = {});
  // The same over bytes that `owner` keeps alive (a MappedFile).
  static std::unique_ptr<ZipArchive> open(std::shared_ptr<const void> owner, std::span<const uint8_t> data,
                                          const ZipLimits& limits = {});
  // An archive of `size` bytes left where it is (an APEX of a system image): only the headers and
  // the entries asked for are read. `read_at` fills the span with the bytes at an offset inside
  // the archive, or throws.
  using ReadAt = std::function<void(uint64_t offset, std::span<uint8_t> out)>;
  static std::unique_ptr<ZipArchive> open(uint64_t size, ReadAt read_at, const ZipLimits& limits = {});

  const std::vector<ZipEntry>& entries() const { return entries_; }
  const ZipEntry* find(std::string_view name) const;
  std::vector<uint8_t> read(const ZipEntry& entry) const;
  std::vector<uint8_t> read(std::string_view name) const;
  // The bytes of an entry stored without compression, where they are in the archive, its CRC
  // checked; an empty span with no data when the entry has to be read (compressed, or an archive
  // read in place). They live as long as the archive, or as the `owner` it was opened with.
  std::span<const uint8_t> stored(const ZipEntry& entry) const;
  const std::vector<std::string>& warnings() const { return warnings_; }
  // The archive's bytes; empty for an archive read in place.
  std::span<const uint8_t> raw() const { return data_; }
  uint64_t central_directory_offset() const { return cd_offset_; }

 private:
  ZipArchive() = default;
  void parse();
  // The bytes [offset, offset + length): a view of data_, or read into `scratch`.
  std::span<const uint8_t> bytes_at(uint64_t offset, uint64_t length, std::vector<uint8_t>& scratch) const;

  std::shared_ptr<const void> owner_;  // keeps data_ alive
  std::span<const uint8_t> data_;
  ReadAt read_at_;  // set: the archive is read in place, data_ is empty
  uint64_t size_ = 0;
  ZipLimits limits_;
  uint64_t cd_offset_ = 0;
  std::vector<ZipEntry> entries_;
  std::unordered_map<std::string, size_t> by_name_;
  std::vector<std::string> warnings_;
};

bool is_unsafe_entry_name(std::string_view name);

}  // namespace aa::apk
