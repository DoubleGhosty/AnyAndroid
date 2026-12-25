#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

#include "image/source.h"

// Decompressed APEX packages kept on the host between runs (ADR-005), as apexd keeps the
// original_apex of each .capex in /data/apex/decompressed: every process of an application opens
// about thirty modules, and inflating them was a third of its start-up.
//
// Layout: <root>/<image id>/<module>@<version>-<crc32>-<size>.apex, where the image id is a digest
// of the image file's path, size and modification time. Packages of one image are therefore never
// served to another, even one that copies its module names, versions and CRCs. A cached package is
// checked against the size and the CRC-32 its .capex declares, exactly what inflating it checks: a
// file cut short or damaged is inflated again and replaced. Its size and modification time are then
// noted beside it (<package>.ok) by the next process to check it: the CRC-32 is computed again only
// once either has changed. Every process reading some 200 MB again was a tenth of a start-up.
//
// Losing the cache only costs time; every failure (read-only disk, disk full, file held by another
// process) falls back to the package in memory.
namespace aa::image {

class ApexCache {
 public:
  // The cache of the packages of `image_file` under the host directory `root`, created when the
  // first package is stored. Null when the image file cannot be identified.
  static std::shared_ptr<const ApexCache> open(const std::filesystem::path& root, const std::filesystem::path& image_file);

  // A decompressed package as its .capex describes it.
  struct Key {
    std::string module;  // manifest name
    int64_t version = 0;
    uint64_t size = 0;
    uint32_t crc32 = 0;
  };
  // The package if it is there and intact, else null.
  std::shared_ptr<const Source> find(const Key& key) const;
  // Writes the package, whole or not at all, and opens it; null when it could not be kept.
  std::shared_ptr<const Source> store(const Key& key, std::span<const uint8_t> package) const;

  const std::filesystem::path& directory() const { return dir_; }

 private:
  ApexCache(std::filesystem::path root, std::filesystem::path dir, std::string image)
      : root_(std::move(root)), dir_(std::move(dir)), image_(std::move(image)) {}
  std::filesystem::path file_of(const Key& key) const;  // empty for a name no host file can bear
  void prepare() const;
  void remove_unused_images() const;

  std::filesystem::path root_;
  std::filesystem::path dir_;
  std::string image_;  // the image file, written beside its packages for whoever looks at the cache
};

// CRC-32 of [offset, offset + length) of a source, read by blocks.
uint32_t source_crc32(const Source& src, uint64_t offset, uint64_t length);

}  // namespace aa::image
