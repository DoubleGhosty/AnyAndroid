#pragma once

#include <algorithm>
#include <cstring>
#include <functional>
#include <span>
#include <string>
#include <utility>

#include "vfs/vfs.h"

namespace aa::vfs {

inline constexpr uint32_t kDirectoryBit = 0040000, kRegularBit = 0100000, kLinkBit = 0120000;

// A file of /proc or /sys: its text is made when it is opened, what is written goes to `store` at once.
class TextFile final : public OpenFile {
 public:
  using Store = std::function<void(std::string_view)>;
  TextFile(VStat st, std::string text, Store store = {}) : st_(st), text_(std::move(text)), store_(std::move(store)) {}
  VStat stat() override { return st_; }
  size_t read(uint64_t offset, std::span<uint8_t> out) override {
    if (st_.type == NodeType::kDirectory) throw VfsError{kEISDIR, "read"};
    if (offset >= text_.size()) return 0;
    const size_t n = std::min(out.size(), text_.size() - size_t(offset));
    std::memcpy(out.data(), text_.data() + offset, n);
    return n;
  }
  size_t write(uint64_t, std::span<const uint8_t> data) override {
    if (!store_) throw VfsError{kEBADF, "write"};
    store_(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
    return data.size();
  }
  void truncate(uint64_t) override {
    if (!store_) throw VfsError{kEINVAL, "truncate"};
  }

 private:
  VStat st_;
  std::string text_;
  Store store_;
};

}  // namespace aa::vfs
