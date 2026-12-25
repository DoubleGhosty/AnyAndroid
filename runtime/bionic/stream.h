#pragma once

// The shims' FILE (stdio.cpp, stdio_print.cpp, stdio_memory.cpp, scan.cpp), with the behaviour of
// bionic's libc/stdio/stdio.cpp (android-17.0.0_r1): one buffer, of input or of output, over a
// descriptor of files.cpp or over functions (funopen, the streams in memory). FILE is opaque to an
// LP64 .so (stdio.h declares struct __sFILE only), so its fields are the shims' own.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

#include "bionic/internal.h"

namespace aa::bionic {

constexpr uint32_t kWeof = 0xffffffffu;

// What a stream without a descriptor reads and writes. As funopen's functions: a count, 0 at the
// end, -1 with errno set.
class Device {
 public:
  virtual ~Device() = default;
  virtual int read(char*, int) { return fail(kEBADF); }
  virtual int write(const char*, int) { return fail(kEBADF); }
  virtual int64_t seek(int64_t, int) { return fail(kESPIPE); }
  virtual int close() { return 0; }
};

class Stream {
 public:
  enum Access : uint8_t { kNone = 0, kRead = 1, kWrite = 2, kBoth = 3 };

  Stream(int fd, Access access, std::unique_ptr<Device> device = nullptr);
  ~Stream();
  Stream(const Stream&) = delete;
  Stream& operator=(const Stream&) = delete;

  // The input not read yet, refilled when there is none: empty at the end of the file or on an
  // error (eof, error).
  std::string_view input();
  void consume(size_t n);
  int get();  // a byte, -1 at the end
  bool unget(char c);
  size_t read(char* p, size_t n);
  // Output: the count written, short on an error.
  bool begin_writing();
  size_t write(const char* p, size_t n);
  bool put(char c);
  int flush();
  int64_t tell();
  int seek(int64_t offset, int whence);
  int set_buffer(char* buffer, int mode, size_t size);
  void purge();
  int close();
  void reopen(int fd, Access access);

  // Wide characters, in UTF-8 on the stream; one can be given back (kWeof otherwise).
  uint32_t get_wide();
  uint32_t unget_wide(uint32_t c);
  uint32_t put_wide(uint32_t c);
  // fwide: the first use of a stream makes it one of bytes (-1) or of wide characters (1).
  int orient(int mode) {
    if (mode && !orientation_) orientation_ = mode > 0 ? 1 : -1;
    return orientation_;
  }

  int fd() const { return fd_; }
  Access access() const { return access_; }
  bool reading() const { return reading_; }
  bool writing() const { return writing_; }
  bool line_buffered() const { return line_buffered_; }
  size_t buffer_size() const { return size_; }
  size_t pending() const { return writing_ ? size_t(at_ - buffer_) : 0; }
  size_t unread() const { return ungot_.size() + (reading_ ? size_t(end_ - at_) : 0); }

  bool eof = false, error = false;
  bool locked_by_caller = false;  // __fsetlocking
  char* line = nullptr;           // fgetln's
  size_t line_size = 0;
  std::recursive_mutex lock;

 private:
  void start(int fd, Access access);
  bool begin_reading();
  bool refill();
  void make_buffer();
  void drop_buffer();
  size_t usual_size() const { return fd_ >= 0 ? 4096 : 1024; }  // st_blksize, BUFSIZ
  int64_t device_read(char* p, size_t n);
  int64_t device_write(const char* p, size_t n);
  int64_t device_seek(int64_t offset, int whence);

  int fd_ = -1;
  Access access_ = kNone;
  bool reading_ = false, writing_ = false;  // what it did last
  bool line_buffered_ = false, unbuffered_ = false, own_buffer_ = false, has_wide_ = false;
  char one_ = 0;  // the buffer of an unbuffered stream
  int8_t orientation_ = 0;
  char32_t wide_ = 0;
  MbState wide_state_{};
  std::unique_ptr<Device> device_;
  // Reading: [at_, end_) is unread. Writing: [buffer_, at_) is not written yet.
  char *buffer_ = nullptr, *at_ = nullptr, *end_ = nullptr;
  size_t size_ = 0;
  std::string ungot_;  // given back by ungetc, the next character last
};

// flockfile for a scope, unless the caller locks by itself or called an *_unlocked function.
template <bool Locked = true>
class StreamGuard {
 public:
  explicit StreamGuard(Stream& f) : stream_(Locked && !f.locked_by_caller ? &f : nullptr) {
    if (stream_) stream_->lock.lock();
  }
  ~StreamGuard() {
    if (stream_) stream_->lock.unlock();
  }
  StreamGuard(const StreamGuard&) = delete;
  StreamGuard& operator=(const StreamGuard&) = delete;

 private:
  Stream* stream_;
};

// bionic's CHECK_FP: a null FILE* ends the process.
inline Stream& checked(Stream* f, const char* function) {
  if (!f) fortify_fatal(std::string(function) + ": null FILE*");
  return *f;
}

Stream& standard_input();
Stream& standard_output();
Stream& standard_error();
// A stream of the list that fflush(NULL) walks.
Stream* new_stream(int fd, Stream::Access access, std::unique_ptr<Device> device = nullptr);
// fopen's mode: the flags of open(2); false (EINVAL) when it is none.
bool parse_mode(const char* mode, int* flags, Stream::Access* access);
Stream* open_descriptor(int fd, const char* mode);  // fdopen

}  // namespace aa::bionic
