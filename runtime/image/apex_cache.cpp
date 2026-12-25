#include "image/apex_cache.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "common/file_io.h"
#include "common/hash.h"
#include "common/log.h"
#include "common/text.h"

namespace fs = std::filesystem;

namespace aa::image {

namespace {

constexpr size_t kBlock = 1u << 20;
constexpr size_t kMaxModuleName = 128;
constexpr const char* kStamp = "image.txt";  // names the image; its date is the last use, to a day
constexpr std::chrono::hours kStampAge{24};
constexpr std::chrono::hours kTemporaryAge{24};
constexpr std::chrono::hours kUnusedAge{24 * 30};
// A package written less than that before it was checked is not noted: written again within the same
// tick of the clock, its date would not tell.
constexpr std::chrono::seconds kSettled{2};
constexpr size_t kImageIdLength = 32;

bool older_than(const fs::path& file, std::chrono::seconds age) {
  std::error_code ec;
  auto written = fs::last_write_time(file, ec);
  return !ec && fs::file_time_type::clock::now() - written > age;
}

// The note that `package`, as it is now, has the CRC-32 its name tells: "<size> <modification time>".
fs::path note_of(const fs::path& package) { return fs::path(package).concat(".ok"); }

std::string state_of(const fs::path& package) {
  std::error_code ec;
  const uint64_t size = fs::file_size(package, ec);
  if (ec) return {};
  const auto written = fs::last_write_time(package, ec);
  if (ec) return {};
  return std::to_string(size) + " " + std::to_string(written.time_since_epoch().count());
}

bool is_image_id(std::string_view name) {
  return name.size() == kImageIdLength &&
         std::all_of(name.begin(), name.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}  // namespace

uint32_t source_crc32(const Source& src, uint64_t offset, uint64_t length) {
  std::vector<uint8_t> block(size_t(std::min<uint64_t>(length, kBlock)));
  uint32_t crc = 0;
  while (length > 0) {
    auto part = std::span(block).first(size_t(std::min<uint64_t>(length, kBlock)));
    src.read(offset, part);
    crc = hash::crc32(part, crc);
    offset += part.size();
    length -= part.size();
  }
  return crc;
}

std::shared_ptr<const ApexCache> ApexCache::open(const fs::path& root, const fs::path& image_file) {
  std::error_code ec;
  if (root.empty()) return nullptr;
  const fs::path image = fs::weakly_canonical(image_file, ec);
  if (ec) return nullptr;
  const uint64_t size = fs::file_size(image, ec);
  if (ec) return nullptr;
  const auto written = fs::last_write_time(image, ec);
  if (ec) return nullptr;
  const std::string name = path_utf8(image);
  const std::string identity =
      name + "\n" + std::to_string(size) + "\n" + std::to_string(written.time_since_epoch().count());
  const auto digest = hash::sha256(std::span(reinterpret_cast<const uint8_t*>(identity.data()), identity.size()));
  const std::string id = hash::to_hex(digest).substr(0, kImageIdLength);
  const fs::path base = fs::path(root).make_preferred();
  std::shared_ptr<const ApexCache> cache(new ApexCache(base, base / id, name));
  const fs::path stamp = cache->dir_ / kStamp;
  if (older_than(stamp, kStampAge)) fs::last_write_time(stamp, fs::file_time_type::clock::now(), ec);
  return cache;
}

fs::path ApexCache::file_of(const Key& key) const {
  const bool plain = !key.module.empty() && key.module.size() <= kMaxModuleName &&
                     std::all_of(key.module.begin(), key.module.end(), [](char c) {
                       return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                              c == '_' || c == '-';
                     });
  if (!plain) return {};
  char crc[9];
  std::snprintf(crc, sizeof crc, "%08x", unsigned(key.crc32));
  return dir_ / (key.module + "@" + std::to_string(key.version) + "-" + crc + "-" + std::to_string(key.size) + ".apex");
}

std::shared_ptr<const Source> ApexCache::find(const Key& key) const {
  const fs::path file = file_of(key);
  std::error_code ec;
  if (file.empty() || !fs::is_regular_file(file, ec)) return nullptr;
  try {
    auto src = std::make_shared<FileSource>(file);  // no one writes to it from here on
    if (src->size() == key.size) {
      const std::string state = state_of(file);
      const fs::path note = note_of(file);
      if (!state.empty() && fs::exists(note, ec) && read_text_file(note) == state) return src;
      if (source_crc32(*src, 0, key.size) == key.crc32) {
        try {
          if (!state.empty() && older_than(file, kSettled)) write_text_file(note, state);
        } catch (const std::exception&) {  // checked again next time
        }
        return src;
      }
    }
    log::warn("image", "APEX décompressé abîmé, refait : " + path_utf8(file));
  } catch (const std::exception& e) {
    log::debug("image", std::string("APEX décompressé illisible : ") + e.what());
  }
  return nullptr;
}

std::shared_ptr<const Source> ApexCache::store(const Key& key, std::span<const uint8_t> package) const {
  const fs::path file = file_of(key);
  if (file.empty()) return nullptr;
  // Written under a name of its own, then renamed: the other processes starting at the same time
  // see a whole package or none.
  std::random_device random;
  const uint64_t nonce = (uint64_t(random()) << 32) | random();
  const fs::path temporary = fs::path(file).concat("." + std::to_string(nonce) + ".tmp");
  std::error_code ec;
  try {
    prepare();
    write_file(temporary, package);
    flush_file(temporary);  // on the disk before it is noted as checked: a power cut would leave zeros
    fs::rename(temporary, file, ec);
    // Refused while another process has the file open: it has just stored the same package.
    if (ec) log::debug("image", "APEX décompressé non renommé : " + path_utf8(file) + " (" + ec.message() + ")");
  } catch (const std::exception& e) {
    log::debug("image", std::string("APEX décompressé non gardé : ") + e.what());
  }
  fs::remove(temporary, ec);
  return find(key);
}

// The image's directory, with its stamp; what no run uses any more is removed on this occasion.
void ApexCache::prepare() const {
  const fs::path stamp = dir_ / kStamp;
  if (!fs::exists(stamp)) {
    write_text_file(stamp, image_ + "\n");
    remove_unused_images();
  }
  std::error_code ec;
  for (fs::directory_iterator it(dir_, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code ignored;
    if (it->path().extension() == ".tmp" && older_than(it->path(), kTemporaryAge)) fs::remove(it->path(), ignored);
  }
}

// The packages of images not used for a month (replaced or deleted images). Only what this class
// writes is removed: a directory holding anything else stays, with that file.
void ApexCache::remove_unused_images() const {
  std::vector<fs::path> unused;
  std::error_code ec;
  for (fs::directory_iterator it(root_, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->path() != dir_ && is_image_id(path_utf8(it->path().filename())) && older_than(it->path() / kStamp, kUnusedAge)) {
      unused.push_back(it->path());
    }
  }
  for (const fs::path& dir : unused) {
    std::vector<fs::path> files;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      const fs::path ext = it->path().extension();
      if (ext == ".apex" || ext == ".ok" || ext == ".tmp") files.push_back(it->path());
    }
    for (const fs::path& f : files) fs::remove(f, ec);
    fs::remove(dir / kStamp, ec);
    fs::remove(dir, ec);  // only if empty
  }
}

}  // namespace aa::image
