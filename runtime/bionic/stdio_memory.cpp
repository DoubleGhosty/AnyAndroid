// The streams that are not a file's (funopen, fmemopen, open_memstream, open_wmemstream) and
// stdio.h's temporary files, after bionic's stdio.cpp, fmemopen.cpp and tmpfile.cpp and OpenBSD's
// open_memstream.c and open_wmemstream.c (android-17.0.0_r1).

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include "bionic/internal.h"
#include "bionic/stream.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

constexpr int kSeekSet = 0, kSeekCur = 1, kSeekEnd = 2;
constexpr size_t kBufSiz = 1024;

// --- funopen --------------------------------------------------------------------------------------

using ReadFn = int(AA_SYSV*)(void*, char*, int);
using WriteFn = int(AA_SYSV*)(void*, const char*, int);
using SeekFn = int64_t(AA_SYSV*)(void*, int64_t, int);
using CloseFn = int(AA_SYSV*)(void*);

class Functions final : public Device {
 public:
  Functions(void* cookie, ReadFn reader, WriteFn writer, SeekFn seeker, CloseFn closer)
      : cookie_(cookie), read_(reader), write_(writer), seek_(seeker), close_(closer) {}
  int read(char* p, int n) override { return read_ ? read_(cookie_, p, n) : Device::read(p, n); }
  int write(const char* p, int n) override { return write_ ? write_(cookie_, p, n) : Device::write(p, n); }
  int64_t seek(int64_t offset, int whence) override {
    return seek_ ? seek_(cookie_, offset, whence) : Device::seek(offset, whence);
  }
  int close() override { return close_ ? close_(cookie_) : 0; }

 private:
  void* cookie_;
  ReadFn read_;
  WriteFn write_;
  SeekFn seek_;
  CloseFn close_;
};
Stream* AA_SYSV bi_funopen(void* cookie, ReadFn read, WriteFn write, SeekFn seek, CloseFn close) {
  if (!read && !write) return set_errno(kEINVAL), nullptr;
  return new_stream(-1, read && write ? Stream::kBoth : read ? Stream::kRead : Stream::kWrite,
                    std::make_unique<Functions>(cookie, read, write, seek, close));
}

// --- fmemopen -------------------------------------------------------------------------------------

// The caller's array, or one of the stream: a NUL follows what is written when there is room.
class Memory final : public Device {
 public:
  Memory(char* text, char* owned, size_t capacity, char mode)
      : text_(text), owned_(owned), capacity_(capacity), append_(mode == 'a') {
    if (mode == 'r') size_ = capacity;
    if (mode == 'a') at_ = size_ = strnlen(text, capacity);
    if (mode == 'w' && capacity) text[0] = 0;
  }
  ~Memory() override { std::free(owned_); }
  int read(char* p, int n) override {
    const size_t k = at_ < size_ ? std::min(size_t(n), size_ - at_) : 0;
    std::memcpy(p, text_ + at_, k);
    at_ += k;
    return int(k);
  }
  int write(const char* p, int n) override {
    size_t k = size_t(n);
    const size_t nul = p[k - 1] ? 1 : 0;
    if (append_) at_ = size_;
    const size_t room = capacity_ - at_;
    if (k + nul > room) {
      if (room <= nul) return fail(kENOSPC);
      k = room - nul;
    }
    std::memcpy(text_ + at_, p, k);
    at_ += k;
    if (at_ >= size_) {
      if (p[k - 1]) text_[at_] = 0;
      size_ = at_;
    }
    return int(k);
  }
  int64_t seek(int64_t offset, int whence) override {
    const size_t from = whence == kSeekCur ? at_ : whence == kSeekEnd ? size_ : 0;
    const int64_t to = int64_t(from) + offset;
    if (to < 0 || size_t(to) > (whence == kSeekEnd ? size_ : capacity_)) return fail(kEINVAL);
    return int64_t(at_ = size_t(to));
  }

 private:
  char *text_, *owned_;
  size_t capacity_, size_ = 0, at_ = 0;
  bool append_;
};
Stream* AA_SYSV bi_fmemopen(void* buf, size_t capacity, const char* mode) {
  int flags;
  Stream::Access access;
  if (!parse_mode(mode, &flags, &access)) return nullptr;
  char* owned = nullptr;
  if (!buf) {
    owned = static_cast<char*>(allocate(std::max<size_t>(capacity, 1)));
    if (!owned) return nullptr;
    std::memset(owned, 0, capacity);
  }
  return new_stream(-1, access, std::make_unique<Memory>(owned ? owned : static_cast<char*>(buf), owned, capacity, mode[0]));
}

// --- open_memstream, open_wmemstream --------------------------------------------------------------

// What is written, in an array of malloc that is the caller's from the start and that grows;
// *buffer and *size follow each flush.
template <typename Char>
class Growing final : public Device {
 public:
  Growing(Char** buffer, size_t* size) : buffer_(buffer), size_(size) {
    capacity_ = kBufSiz * sizeof(Char);  // open_wmemstream too counts bytes here
    text_ = static_cast<Char*>(std::calloc(capacity_, sizeof(Char)));
    if (text_) *buffer = text_, *size = 0;
  }
  bool ready() const { return text_ != nullptr; }
  int write(const char* p, int n) override {
    const size_t end = at_ + size_t(n);
    if (end >= capacity_) {
      const size_t wanted = std::max(capacity_ * 8 / 5, end + 1);
      auto* grown = static_cast<Char*>(reallocate(text_, wanted * sizeof(Char)));
      if (!grown) return -1;
      std::memset(grown + capacity_, 0, (wanted - capacity_) * sizeof(Char));
      *buffer_ = text_ = grown;
      capacity_ = wanted;
    }
    size_t written = size_t(n);
    if constexpr (sizeof(Char) == 1) {
      std::memcpy(text_ + at_, p, written);
    } else {  // UTF-8, a character possibly cut between two calls
      written = 0;
      for (int i = 0; i < n; ++i) {
        char32_t c = 0;
        const size_t r = decode_utf8(&c, p + i, 1, &state_);
        if (r == size_t(-1)) return -1;
        if (r != size_t(-2)) text_[at_ + written++] = c;
      }
    }
    at_ += written;
    if (at_ > length_) length_ = at_, text_[length_] = 0;
    *size_ = at_;
    return n;
  }
  int64_t seek(int64_t offset, int whence) override {
    const int64_t from = whence == kSeekCur ? int64_t(at_) : whence == kSeekEnd ? int64_t(length_) : 0;
    int64_t to;
    if (__builtin_add_overflow(from, offset, &to) || to < 0) return fail(kEOVERFLOW);
    state_ = {};
    at_ = size_t(to);
    *size_ = std::min(at_, length_);
    return to;
  }

 private:
  Char** buffer_;
  size_t* size_;
  Char* text_;
  size_t capacity_, at_ = 0, length_ = 0;
  MbState state_{};
};
template <typename Char>
Stream* AA_SYSV bi_open_growing(Char** buffer, size_t* size) {
  if (!buffer || !size) return set_errno(kEINVAL), nullptr;
  auto device = std::make_unique<Growing<Char>>(buffer, size);
  if (!device->ready()) return set_errno(kENOMEM), nullptr;
  Stream* f = new_stream(-1, Stream::kWrite, std::move(device));
  f->orient(sizeof(Char) == 1 ? -1 : 1);
  return f;
}

// --- Temporary files (tmpfile.cpp) ----------------------------------------------------------------

std::string temporary_directory(const char* otherwise) {
  return environment_value("TMPDIR").value_or(otherwise ? otherwise : "/data/local/tmp");
}
Stream* AA_SYSV bi_tmpfile() {
  std::string path = temporary_directory(nullptr) + "/tmp.XXXXXXXXXX";
  const int fd = make_temporary(path.data(), 0, Temporary::kFile, 0);
  if (fd == -1) return nullptr;
  fd_unlink(path.c_str());  // the file goes with its last descriptor
  Stream* f = open_descriptor(fd, "w+");
  if (!f) {
    const int error = error_number();
    fd_close(fd);
    set_errno(error);
  }
  return f;
}
char* AA_SYSV bi_mktemp(char* path) { return make_temporary(path, 0, Temporary::kName, 0) == -1 ? nullptr : path; }
char* AA_SYSV bi_tempnam(const char* directory, const char* prefix) {
  const std::string path = temporary_directory(directory) + "/" + (prefix ? prefix : "tempnam.") + "XXXXXXXXXX";
  auto* p = static_cast<char*>(allocate(path.size() + 1));
  if (!p) return nullptr;
  std::memcpy(p, path.c_str(), path.size() + 1);
  if (bi_mktemp(p)) return p;
  std::free(p);
  return nullptr;
}
char* AA_SYSV bi_tmpnam(char* s) {
  constexpr size_t kTmpNam = 4096;  // L_tmpnam
  static char own[kTmpNam];
  if (!s) s = own;
  const std::string path = temporary_directory(nullptr) + "/tmpnam.XXXXXXXXXX";
  const size_t n = std::min(path.size(), kTmpNam - 1);
  std::memcpy(s, path.data(), n);
  s[n] = 0;
  return bi_mktemp(s);
}
char* AA_SYSV bi_ctermid(char* s) {
  static char tty[] = "/dev/tty";
  return s ? std::strcpy(s, tty) : tty;
}

}  // namespace

void add_memory_streams(Table& t) {
  t["funopen"] = t["funopen64"] = addr(&bi_funopen);
  t["fmemopen"] = addr(&bi_fmemopen);
  t["open_memstream"] = addr(&bi_open_growing<char>);
  t["open_wmemstream"] = addr(&bi_open_growing<char32_t>);
  t["tmpfile"] = t["tmpfile64"] = addr(&bi_tmpfile);
  t["mktemp"] = addr(&bi_mktemp);
  t["tempnam"] = addr(&bi_tempnam);
  t["tmpnam"] = addr(&bi_tmpnam);
  t["ctermid"] = addr(&bi_ctermid);
}

}  // namespace aa::bionic
