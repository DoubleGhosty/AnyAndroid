// stdio.h and stdio_ext.h: the streams (stream.h) and what reads and writes bytes and wide
// characters on them, after bionic's libc/stdio/stdio.cpp and stdio_ext.cpp and OpenBSD's
// fvwrite.c, wsetup.c, ungetc.c, getdelim.c, fgetwc.c (android-17.0.0_r1). stdin, stdout and stderr
// are the FILE* variables bionic exports since API 23. printf: stdio_print.cpp; scanf: scan.cpp;
// the streams without a descriptor: stdio_memory.cpp.
// Unlike bionic: what is written on stdout and stderr reaches the host at once, whatever their
// buffering (a process that ends without exit loses nothing).

#include <algorithm>
#include <bit>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <utility>

#include "bionic/internal.h"
#include "bionic/stream.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

constexpr int kSeekSet = 0, kSeekCur = 1, kSeekEnd = 2;
constexpr int kFullyBuffered = 0, kLineBuffered = 1, kUnbuffered = 2;  // _IOFBF, _IOLBF, _IONBF

// bionic's __sF[3] (stdin, stdout, stderr of libraries built before API 23: `stdout` is
// &__sF[1]): the three standard streams lie at intervals of sizeof(FILE), 152 bytes on LP64.
constexpr size_t kBionicFileSize = 152;
static_assert(sizeof(Stream) <= kBionicFileSize);
alignas(16) unsigned char g_sF[3][kBionicFileSize];
Stream& g_stdin = *new (g_sF[0]) Stream(0, Stream::kRead);
Stream& g_stdout = *new (g_sF[1]) Stream(1, Stream::kWrite);
Stream& g_stderr = [] () -> Stream& {
  auto* f = new (g_sF[2]) Stream(2, Stream::kWrite);
  f->set_buffer(nullptr, kUnbuffered, 0);
  return *f;
}();
Stream* g_stdin_ptr = &g_stdin;
Stream* g_stdout_ptr = &g_stdout;
Stream* g_stderr_ptr = &g_stderr;

std::mutex g_streams_lock;
std::set<Stream*>& open_streams() {
  static std::set<Stream*> s{&g_stdin, &g_stdout, &g_stderr};
  return s;
}
bool standard(const Stream* f) { return f == &g_stdin || f == &g_stdout || f == &g_stderr; }

int flush_all() {
  std::lock_guard<std::mutex> lock(g_streams_lock);
  int r = 0;
  for (Stream* f : open_streams()) {
    StreamGuard guard(*f);
    if (f->flush()) r = -1;
  }
  return r;
}

}  // namespace

// --- Stream ---------------------------------------------------------------------------------------

Stream::Stream(int fd, Access access, std::unique_ptr<Device> device) : device_(std::move(device)) {
  start(fd, access);
}
Stream::~Stream() {
  drop_buffer();
  std::free(line);
}
void Stream::start(int fd, Access access) {
  fd_ = fd;
  access_ = access;
  reading_ = access == kRead;
  writing_ = access == kWrite;
  eof = error = false;
}

int64_t Stream::device_read(char* p, size_t n) {
  return device_ ? device_->read(p, int(std::min(n, size_t(INT_MAX)))) : fd_read(fd_, p, n);
}
int64_t Stream::device_write(const char* p, size_t n) {
  return device_ ? device_->write(p, int(std::min(n, size_t(INT_MAX)))) : fd_write(fd_, p, n);
}
int64_t Stream::device_seek(int64_t offset, int whence) {
  return device_ ? device_->seek(offset, whence) : fd_seek(fd_, offset, whence);
}

void Stream::drop_buffer() {
  if (own_buffer_) std::free(buffer_);
  buffer_ = at_ = end_ = nullptr;
  size_ = 0;
  own_buffer_ = false;
}
void Stream::make_buffer() {
  if (buffer_) return;
  if (!unbuffered_) {
    size_ = usual_size();
    buffer_ = static_cast<char*>(std::malloc(size_));
    own_buffer_ = buffer_ != nullptr;
    if (!device_ && fd_ >= 0 && fd_ <= 2) line_buffered_ = true;  // a terminal (fstat, files.cpp)
  }
  if (!buffer_) unbuffered_ = true, buffer_ = &one_, size_ = 1;
  at_ = end_ = buffer_;
}

bool Stream::begin_reading() {
  if (reading_) return true;
  if (access_ != kBoth) {
    error = true;
    set_errno(kEBADF);
    return false;
  }
  if (writing_ && flush()) return false;
  writing_ = false, reading_ = true;
  at_ = end_ = buffer_;
  return true;
}
bool Stream::begin_writing() {
  if (!writing_) {
    if (access_ != kBoth) {
      error = true;
      set_errno(kEBADF);
      return false;
    }
    if (reading_) ungot_.clear(), eof = false;
    reading_ = false, writing_ = true;
    at_ = end_ = buffer_;
  }
  make_buffer();
  return true;
}

bool Stream::refill() {
  if (!begin_reading()) return false;
  make_buffer();
  if (line_buffered_ || unbuffered_) {  // a prompt appears before its answer is awaited
    StreamGuard guard(g_stdout);
    g_stdout.flush();
  }
  at_ = end_ = buffer_;
  const int64_t n = device_read(buffer_, size_);
  if (n <= 0) {
    (n == 0 ? eof : error) = true;
    return false;
  }
  end_ = buffer_ + n;
  return true;
}
std::string_view Stream::input() {
  if (!ungot_.empty()) return {&ungot_.back(), 1};
  if (!(reading_ && at_ < end_) && !refill()) return {};
  return {at_, size_t(end_ - at_)};
}
void Stream::consume(size_t n) {
  if (!ungot_.empty()) ungot_.pop_back();
  else at_ += n;
}
int Stream::get() {
  const std::string_view in = input();
  if (in.empty()) return -1;
  const uint8_t c = uint8_t(in[0]);
  consume(1);
  return c;
}
bool Stream::unget(char c) {
  if (!reading_ && (access_ != kBoth || !begin_reading())) return false;
  if (ungot_.empty()) {
    eof = false;
    if (at_ > buffer_ && at_[-1] == c) {
      --at_;
      return true;
    }
  }
  ungot_.push_back(c);
  return true;
}
size_t Stream::read(char* p, size_t n) {
  if (!begin_reading()) return 0;
  make_buffer();
  size_t left = n;
  while (left) {
    // What is more than a buffer goes straight to the caller's.
    if (ungot_.empty() && at_ == end_ && left > size_) {
      const int64_t got = device_read(p, left);
      if (got <= 0) {
        (got == 0 ? eof : error) = true;
        break;
      }
      p += got, left -= size_t(got);
      continue;
    }
    const std::string_view in = input();
    if (in.empty()) break;
    const size_t k = std::min(in.size(), left);
    std::memcpy(p, in.data(), k);
    consume(k);
    p += k, left -= k;
  }
  return n - left;
}

int Stream::flush() {
  if (!writing_ || !buffer_) return 0;
  const char* p = buffer_;
  size_t n = size_t(at_ - buffer_);
  at_ = buffer_;  // written or lost, as bionic's
  while (n) {
    const int64_t written = device_write(p, n);
    if (written <= 0) {
      error = true;
      return -1;
    }
    p += written, n -= size_t(written);
  }
  return 0;
}
// __sfvwrite: a buffer partly full is filled then written; what covers whole buffers is written
// without a copy; the rest waits. A line-buffered stream does so line by line, and writes each.
size_t Stream::write(const char* p, size_t n) {
  if (!n || !begin_writing()) return 0;
  size_t left = n;
  while (left) {
    size_t part = left;
    bool line_end = false;
    if (line_buffered_) {
      if (const void* newline = std::memchr(p, '\n', left)) {
        part = size_t(static_cast<const char*>(newline) - p) + 1;
        line_end = true;
      }
    }
    const size_t room = size_ - size_t(at_ - buffer_);
    size_t done = part;
    if (unbuffered_ || (at_ == buffer_ && part >= size_)) {
      const int64_t written = device_write(p, unbuffered_ ? part : part - part % size_);
      if (written <= 0) {
        error = true;
        return n - left;
      }
      done = size_t(written);
    } else {
      done = std::min(part, room);
      std::memcpy(at_, p, done);
      at_ += done;
    }
    p += done, left -= done;
    if ((done < part && at_ > buffer_) || (line_end && done == part)) {
      if (flush()) return n - left;
    }
  }
  if (fd_ == 1 && !device_ && flush()) return 0;
  return n;
}
bool Stream::put(char c) {
  if (!begin_writing()) return false;
  if (unbuffered_ || line_buffered_) return write(&c, 1) == 1;
  if (size_t(at_ - buffer_) >= size_ && flush()) return false;
  *at_++ = c;
  return true;
}

int64_t Stream::tell() {
  flush();
  const int64_t at = device_seek(0, kSeekCur);
  return at == -1 ? -1 : at - int64_t(unread()) + int64_t(pending());
}
int Stream::seek(int64_t offset, int whence) {
  if (whence == kSeekCur) {
    const int64_t at = tell();
    if (at == -1) return -1;
    offset += at;
    whence = kSeekSet;
  } else if (whence != kSeekSet && whence != kSeekEnd) {
    return fail(kEINVAL);
  }
  if (flush() || device_seek(offset, whence) == -1) return -1;
  ungot_.clear();  // an ungetwc stays, as in bionic
  at_ = end_ = buffer_;
  eof = false;
  return 0;
}

int Stream::set_buffer(char* buffer, int mode, size_t size) {
  if (mode != kUnbuffered && ((mode != kFullyBuffered && mode != kLineBuffered) || size > INT_MAX)) return -1;
  flush();
  ungot_.clear();
  orientation_ = 0, has_wide_ = false;
  drop_buffer();
  line_buffered_ = unbuffered_ = eof = false;
  int r = 0;
  if (mode == kUnbuffered) {
    buffer = nullptr;
  } else {
    if (size == 0) buffer = nullptr, size = usual_size();
    if (!buffer) {
      buffer = static_cast<char*>(std::malloc(size));
      if (!buffer) r = -1, size = usual_size(), buffer = static_cast<char*>(std::malloc(size));
      own_buffer_ = buffer != nullptr;
    }
  }
  if (buffer) buffer_ = buffer, size_ = size, line_buffered_ = mode == kLineBuffered;
  else unbuffered_ = true, buffer_ = &one_, size_ = 1;
  at_ = end_ = buffer_;
  return r;
}
void Stream::purge() {
  ungot_.clear();
  orientation_ = 0, has_wide_ = false;
  at_ = end_ = buffer_;
}
int Stream::close() {
  int r = flush();
  if (device_ ? device_->close() < 0 : fd_ >= 0 && fd_close(fd_) < 0) r = -1;
  device_.reset();
  reopen(-1, kNone);
  return r;
}
void Stream::reopen(int fd, Access access) {
  purge();
  drop_buffer();
  line_buffered_ = unbuffered_ = false;
  wide_state_ = {};
  std::free(std::exchange(line, nullptr));
  line_size = 0;
  start(fd, access);
}

uint32_t Stream::get_wide() {
  orient(1);
  if (has_wide_) {
    has_wide_ = false;
    return wide_;
  }
  for (;;) {
    const int byte = get();
    if (byte < 0) return kWeof;
    const char c = char(byte);
    char32_t wide = 0;
    const size_t n = decode_utf8(&wide, &c, 1, &wide_state_);
    if (n == size_t(-1)) {
      error = true;
      return kWeof;
    }
    if (n != size_t(-2)) return wide;
  }
}
uint32_t Stream::unget_wide(uint32_t c) {
  if (c == kWeof) return kWeof;
  orient(1);
  if (has_wide_) return kWeof;
  has_wide_ = true, wide_ = c;
  eof = error = false;
  return c;
}
uint32_t Stream::put_wide(uint32_t c) {
  orient(1);
  has_wide_ = false;
  char bytes[4];
  const size_t n = encode_utf8(bytes, c);
  if (n == size_t(-1)) {
    error = true;
    return kWeof;
  }
  return write(bytes, n) == n ? c : kWeof;
}

Stream& standard_input() { return g_stdin; }
Stream& standard_output() { return g_stdout; }
Stream& standard_error() { return g_stderr; }
void flush_streams() { flush_all(); }

Stream* new_stream(int fd, Stream::Access access, std::unique_ptr<Device> device) {
  auto* f = new Stream(fd, access, std::move(device));
  std::lock_guard<std::mutex> lock(g_streams_lock);
  open_streams().insert(f);
  return f;
}

// __sflags (OpenBSD's flags.c): any other letter after the first is ignored.
bool parse_mode(const char* mode, int* flags, Stream::Access* access) {
  const char kind = mode ? mode[0] : 0;
  if (kind != 'r' && kind != 'w' && kind != 'a') return set_errno(kEINVAL), false;
  *access = kind == 'r' ? Stream::kRead : Stream::kWrite;
  *flags = kind == 'r' ? 0 : vfs::kO_CREAT | (kind == 'w' ? vfs::kO_TRUNC : vfs::kO_APPEND);
  for (const char* p = mode + 1; *p; ++p) {
    if (*p == '+') *access = Stream::kBoth;
    if (*p == 'e') *flags |= kO_CLOEXEC;
    if (*p == 'x' && (*flags & vfs::kO_CREAT)) *flags |= vfs::kO_EXCL;
  }
  *flags |= *access == Stream::kBoth ? vfs::kO_RDWR : *access == Stream::kRead ? vfs::kO_RDONLY : vfs::kO_WRONLY;
  return true;
}

Stream* open_descriptor(int fd, const char* mode) {
  int flags;
  Stream::Access access;
  if (!parse_mode(mode, &flags, &access)) return nullptr;
  const int actual = fd_flags(fd);
  if (actual == -1) return nullptr;
  const int granted = actual & vfs::kO_ACCMODE;
  if (granted != vfs::kO_RDWR && granted != (flags & vfs::kO_ACCMODE)) return set_errno(kEINVAL), nullptr;
  if ((flags & vfs::kO_APPEND) && !(actual & vfs::kO_APPEND) && fd_set_flags(fd, actual | vfs::kO_APPEND) == -1) return nullptr;
  return new_stream(fd, access);
}

namespace {

// --- Opening and closing --------------------------------------------------------------------------

Stream* AA_SYSV bi_fopen(const char* path, const char* mode) {
  int flags;
  Stream::Access access;
  if (!parse_mode(mode, &flags, &access)) return nullptr;
  const int fd = fd_open(path, flags, 0666);
  if (fd < 0) return nullptr;
  if (flags & vfs::kO_APPEND) fd_seek(fd, 0, kSeekEnd);  // where reading starts
  return new_stream(fd, access);
}
Stream* AA_SYSV bi_fdopen(int fd, const char* mode) { return open_descriptor(fd, mode); }

int AA_SYSV bi_fclose(Stream* f) {
  int r;
  {
    StreamGuard guard(checked(f, "fclose"));
    r = f->close();
  }
  if (standard(f)) return r;
  {
    std::lock_guard<std::mutex> lock(g_streams_lock);
    open_streams().erase(f);
  }
  delete f;
  return r;
}

// Without a path, the file the stream has, through its descriptor (/proc/self/fd). The new file
// takes the number of the old descriptor; not that of a standard one, which stays the host's
// (files.cpp): the stream alone is redirected.
Stream* AA_SYSV bi_freopen(const char* path, const char* mode, Stream* f) {
  int flags;
  Stream::Access access;
  checked(f, "freopen");
  if (!parse_mode(mode, &flags, &access)) {
    bi_fclose(f);
    return nullptr;
  }
  StreamGuard guard(*f);
  const int old = f->fd();
  // bionic opens /proc/self/fd/<old>: here the path it was opened with, so not a deleted file.
  const std::string own = path ? path : on_vfs<std::string>({}, [&](vfs::Vfs& v) { return v.fd_path(old); });
  if (f->writing()) f->flush();
  const int fd = fd_open(own.c_str(), flags, 0666);
  const int error = error_number();
  if (fd >= 0 && old > 2) {
    f->reopen(-1, Stream::kNone);  // dup3 closes the old one
    const bool moved = fd_duplicate(fd, old) >= 0;
    if (moved) fd_close(fd);
    f->reopen(moved ? old : fd, access);
  } else {
    f->close();
    if (fd < 0) return set_errno(error), nullptr;
    f->reopen(fd, access);
  }
  if (flags & vfs::kO_APPEND) fd_seek(f->fd(), 0, kSeekEnd);
  return f;
}

// popen runs a shell in a process of its own: there is none here (fork: process.cpp).
Stream* AA_SYSV bi_popen(const char*, const char*) { return set_errno(kENOSYS), nullptr; }

template <bool Locked>
int AA_SYSV bi_fflush(Stream* f) {
  if (!f) return flush_all();
  StreamGuard<Locked> guard(*f);
  return f->flush();
}
int AA_SYSV bi_fpurge(Stream* f) {
  StreamGuard guard(checked(f, "fpurge"));
  f->purge();
  return 0;
}

// --- Bytes ----------------------------------------------------------------------------------------

// size * n, or an error of the stream (EOVERFLOW).
bool total_size(Stream* f, size_t size, size_t n, size_t* total) {
  if (!__builtin_mul_overflow(size, n, total)) return true;
  f->error = true;
  set_errno(kEOVERFLOW);
  return false;
}
template <bool Locked>
size_t AA_SYSV bi_fwrite(const void* p, size_t size, size_t n, Stream* f) {
  StreamGuard<Locked> guard(checked(f, "fwrite"));
  size_t total;
  if (!total_size(f, size, n, &total) || !total) return 0;
  f->orient(-1);
  return f->write(static_cast<const char*>(p), total) / size;
}
template <bool Locked>
size_t AA_SYSV bi_fread(void* p, size_t size, size_t n, Stream* f) {
  StreamGuard<Locked> guard(checked(f, "fread"));
  size_t total;
  if (!total_size(f, size, n, &total) || !total) return 0;
  f->orient(-1);
  return f->read(static_cast<char*>(p), total) / size;
}

template <bool Locked>
int AA_SYSV bi_fgetc(Stream* f) {
  StreamGuard<Locked> guard(checked(f, "getc"));
  f->orient(-1);
  return f->get();
}
template <bool Locked>
int AA_SYSV bi_getchar() {
  return bi_fgetc<Locked>(&g_stdin);
}
int AA_SYSV bi_ungetc(int c, Stream* f) {
  if (c == -1) return -1;
  StreamGuard guard(*f);
  f->orient(-1);
  return f->unget(char(c)) ? int(uint8_t(c)) : -1;
}

template <bool Locked>
char* AA_SYSV bi_fgets(char* s, int size, Stream* f) {
  StreamGuard<Locked> guard(checked(f, "fgets"));
  if (size <= 0) fortify_fatal("fgets: buffer size " + std::to_string(size) + " <= 0");
  f->orient(-1);
  char* out = s;
  for (size_t room = size_t(size) - 1; room;) {
    const std::string_view in = f->input();
    if (in.empty()) {
      if (out == s) return nullptr;
      break;
    }
    const size_t line_end = in.substr(0, room).find('\n');
    const size_t n = line_end == in.npos ? std::min(in.size(), room) : line_end + 1;
    std::memcpy(out, in.data(), n);
    f->consume(n);
    out += n, room -= n;
    if (line_end != in.npos) break;
  }
  *out = 0;
  return s;
}
char* AA_SYSV bi_gets(char* s) {
  char* out = s;
  for (int c; (c = bi_getchar<true>()) != '\n'; *out++ = char(c)) {
    if (c != -1) continue;
    if (out == s) return nullptr;
    break;
  }
  *out = 0;
  return s;
}

// getdelim, getline (OpenBSD's getdelim.c): the bytes up to `sep` included, or to the end, in a
// buffer of malloc that grows; -1 when there is none, or on an error.
int64_t get_until(char** buf, size_t* size, int sep, Stream* f) {
  if (!buf || !size) return f->error = true, fail(kEINVAL);
  if (!*buf) *size = 0;
  f->orient(-1);
  size_t used = 0;
  for (bool found = false; !found;) {
    const std::string_view in = f->input();
    if (in.empty()) {
      if (f->error) return -1;
      break;
    }
    const size_t at = in.find(char(sep));
    found = at != in.npos;
    const size_t n = found ? at + 1 : in.size();
    if (used + n + 1 > *size) {
      const size_t wanted = std::max<size_t>(128, std::bit_ceil(used + n + 1));
      auto* grown = static_cast<char*>(reallocate(*buf, wanted));
      if (!grown) return f->error = true, fail(kENOMEM);
      *buf = grown, *size = wanted;
    }
    std::memcpy(*buf + used, in.data(), n);
    f->consume(n);
    used += n;
  }
  if (*buf) (*buf)[used] = 0;
  return used ? int64_t(used) : -1;
}
int64_t AA_SYSV bi_getdelim(char** buf, size_t* size, int sep, Stream* f) {
  StreamGuard guard(*f);
  return get_until(buf, size, sep, f);
}
int64_t AA_SYSV bi_getline(char** buf, size_t* size, Stream* f) {
  return bi_getdelim(buf, size, '\n', &checked(f, "getline"));
}
char* AA_SYSV bi_fgetln(Stream* f, size_t* length) {
  StreamGuard guard(checked(f, "fgetln"));
  const int64_t n = get_until(&f->line, &f->line_size, '\n', f);
  if (n <= 0) return nullptr;
  *length = size_t(n);
  return f->line;
}

template <bool Locked>
int AA_SYSV bi_fputc(int c, Stream* f) {
  StreamGuard<Locked> guard(checked(f, "putc"));
  f->orient(-1);
  return f->put(char(c)) ? int(uint8_t(c)) : -1;
}
template <bool Locked>
int AA_SYSV bi_putchar(int c) {
  return bi_fputc<Locked>(c, &g_stdout);
}
template <bool Locked>
int AA_SYSV bi_fputs(const char* s, Stream* f) {
  const size_t n = std::strlen(s);
  return bi_fwrite<Locked>(s, 1, n, &checked(f, "fputs")) == n ? 0 : -1;
}
int AA_SYSV bi_puts(const char* s) {
  StreamGuard guard(g_stdout);
  const std::string text = std::string(s) + '\n';
  g_stdout.orient(-1);
  return g_stdout.write(text.data(), text.size()) == text.size() ? 0 : -1;
}

// --- State, position, buffering --------------------------------------------------------------------

template <bool Locked>
int AA_SYSV bi_feof(Stream* f) {
  StreamGuard<Locked> guard(checked(f, "feof"));
  return f->eof;
}
template <bool Locked>
int AA_SYSV bi_ferror(Stream* f) {
  StreamGuard<Locked> guard(checked(f, "ferror"));
  return f->error;
}
template <bool Locked>
void AA_SYSV bi_clearerr(Stream* f) {
  StreamGuard<Locked> guard(checked(f, "clearerr"));
  f->eof = f->error = false;
}
template <bool Locked>
int AA_SYSV bi_fileno(Stream* f) {
  StreamGuard<Locked> guard(checked(f, "fileno"));
  return f->fd() == -1 ? fail(kEBADF) : f->fd();
}

int AA_SYSV bi_fseek(Stream* f, int64_t offset, int whence) {
  StreamGuard guard(checked(f, "fseeko"));
  return f->seek(offset, whence);
}
int64_t AA_SYSV bi_ftell(Stream* f) {
  StreamGuard guard(checked(f, "ftello"));
  return f->tell();
}
void AA_SYSV bi_rewind(Stream* f) {
  StreamGuard guard(checked(f, "rewind"));
  f->seek(0, kSeekSet);
  f->eof = f->error = false;
}
int AA_SYSV bi_fgetpos(Stream* f, int64_t* at) {
  *at = bi_ftell(f);
  return *at == -1 ? -1 : 0;
}
int AA_SYSV bi_fsetpos(Stream* f, const int64_t* at) { return bi_fseek(f, *at, kSeekSet); }

int AA_SYSV bi_setvbuf(Stream* f, char* buf, int mode, size_t size) {
  StreamGuard guard(*f);
  return f->set_buffer(buf, mode, size);
}
void AA_SYSV bi_setbuffer(Stream* f, char* buf, int size) {
  bi_setvbuf(&checked(f, "setbuffer"), buf, buf ? kFullyBuffered : kUnbuffered, size_t(int64_t(size)));
}
void AA_SYSV bi_setbuf(Stream* f, char* buf) { bi_setbuffer(&checked(f, "setbuf"), buf, 1024 /* BUFSIZ */); }
int AA_SYSV bi_setlinebuf(Stream* f) { return bi_setvbuf(&checked(f, "setlinebuf"), nullptr, kLineBuffered, 0); }

void AA_SYSV bi_flockfile(Stream* f) { checked(f, "flockfile").lock.lock(); }
int AA_SYSV bi_ftrylockfile(Stream* f) { return checked(f, "ftrylockfile").lock.try_lock() ? 0 : kEBUSY; }
void AA_SYSV bi_funlockfile(Stream* f) { checked(f, "funlockfile").lock.unlock(); }

// stdio_ext.h.
size_t AA_SYSV bi_fbufsize(Stream* f) { return f->buffer_size(); }
int AA_SYSV bi_freading(Stream* f) { return f->reading(); }
int AA_SYSV bi_fwriting(Stream* f) { return f->writing(); }
int AA_SYSV bi_freadable(Stream* f) { return (f->access() & Stream::kRead) != 0; }
int AA_SYSV bi_fwritable(Stream* f) { return (f->access() & Stream::kWrite) != 0; }
int AA_SYSV bi_flbf(Stream* f) { return f->line_buffered(); }
size_t AA_SYSV bi_fpending(Stream* f) { return f->pending(); }
size_t AA_SYSV bi_freadahead(Stream* f) { return f->unread(); }
void AA_SYSV bi_flushlbf() { flush_all(); }
void AA_SYSV bi_fseterr(Stream* f) { f->error = true; }
int AA_SYSV bi_fsetlocking(Stream* f, int type) {
  constexpr int kQuery = 0, kInternal = 1, kByCaller = 2;
  const int old = f->locked_by_caller ? kByCaller : kInternal;
  if (type == kQuery) return old;
  if (type != kInternal && type != kByCaller) fatal("Bad type (" + std::to_string(type) + ") passed to __fsetlocking");
  f->locked_by_caller = type == kByCaller;
  return old;
}

// --- Wide characters ------------------------------------------------------------------------------

uint32_t AA_SYSV bi_fgetwc(Stream* f) {
  StreamGuard guard(*f);
  return f->get_wide();
}
uint32_t AA_SYSV bi_getwchar() { return bi_fgetwc(&g_stdin); }
uint32_t AA_SYSV bi_ungetwc(uint32_t c, Stream* f) {
  StreamGuard guard(*f);
  return f->unget_wide(c);
}
uint32_t AA_SYSV bi_fputwc(uint32_t c, Stream* f) {
  StreamGuard guard(*f);
  return f->put_wide(c);
}
uint32_t AA_SYSV bi_putwchar(uint32_t c) { return bi_fputwc(c, &g_stdout); }
char32_t* AA_SYSV bi_fgetws(char32_t* s, int size, Stream* f) {
  StreamGuard guard(*f);
  f->orient(1);
  if (size <= 0) return set_errno(kEINVAL), nullptr;
  char32_t* out = s;
  while (size-- > 1) {
    const uint32_t c = f->get_wide();
    if (c == kWeof) {
      if (out == s || (f->error && error_number() == kEILSEQ)) return nullptr;
      break;
    }
    *out++ = c;
    if (c == U'\n') break;
  }
  *out = 0;
  return s;
}
int AA_SYSV bi_fputws(const char32_t* s, Stream* f) {
  StreamGuard guard(*f);
  f->orient(1);
  for (; *s; ++s) {
    if (f->put_wide(*s) == kWeof) return -1;
  }
  return 0;
}
int AA_SYSV bi_fwide(Stream* f, int mode) {
  StreamGuard guard(checked(f, "fwide"));
  return f->orient(mode);
}

// --- FORTIFY --------------------------------------------------------------------------------------

void check_access(const char* fn, const char* action, size_t claim, size_t actual) {
  if (claim > actual) {
    fortify_fatal(std::string(fn) + ": prevented " + std::to_string(claim) + "-byte " + action + " " +
                  std::to_string(actual) + "-byte buffer");
  }
}
char* AA_SYSV bi_fgets_chk(char* s, int size, Stream* f, size_t dst_len) {
  check_access("fgets", "write into", size_t(size), dst_len);
  return bi_fgets<true>(s, size, f);
}
size_t AA_SYSV bi_fread_chk(void* p, size_t size, size_t n, Stream* f, size_t buf_size) {
  size_t total;
  if (!__builtin_mul_overflow(size, n, &total)) check_access("fread", "write into", total, buf_size);
  return bi_fread<true>(p, size, n, f);
}
size_t AA_SYSV bi_fwrite_chk(const void* p, size_t size, size_t n, Stream* f, size_t buf_size) {
  size_t total;
  if (!__builtin_mul_overflow(size, n, &total)) check_access("fwrite", "read from", total, buf_size);
  return bi_fwrite<true>(p, size, n, f);
}

}  // namespace

void add_stdio(Table& t) {
  t["stdin"] = &g_stdin_ptr;
  t["__sF"] = g_sF;
  t["stdout"] = &g_stdout_ptr;
  t["stderr"] = &g_stderr_ptr;
  t["fopen"] = t["fopen64"] = addr(&bi_fopen);
  t["fdopen"] = addr(&bi_fdopen);
  t["freopen"] = t["freopen64"] = addr(&bi_freopen);
  t["fclose"] = t["pclose"] = addr(&bi_fclose);
  t["popen"] = addr(&bi_popen);
  t["fflush"] = addr(&bi_fflush<true>);
  t["fflush_unlocked"] = addr(&bi_fflush<false>);
  t["fpurge"] = t["__fpurge"] = addr(&bi_fpurge);
  t["fwrite"] = addr(&bi_fwrite<true>);
  t["fwrite_unlocked"] = addr(&bi_fwrite<false>);
  t["fread"] = addr(&bi_fread<true>);
  t["fread_unlocked"] = addr(&bi_fread<false>);
  t["fgetc"] = t["getc"] = addr(&bi_fgetc<true>);
  t["fgetc_unlocked"] = t["getc_unlocked"] = addr(&bi_fgetc<false>);
  t["getchar"] = addr(&bi_getchar<true>);
  t["getchar_unlocked"] = addr(&bi_getchar<false>);
  t["ungetc"] = addr(&bi_ungetc);
  t["fgets"] = addr(&bi_fgets<true>);
  t["fgets_unlocked"] = addr(&bi_fgets<false>);
  t["gets"] = addr(&bi_gets);
  t["getdelim"] = addr(&bi_getdelim);
  t["getline"] = addr(&bi_getline);
  t["fgetln"] = addr(&bi_fgetln);
  t["fputc"] = t["putc"] = addr(&bi_fputc<true>);
  t["fputc_unlocked"] = t["putc_unlocked"] = addr(&bi_fputc<false>);
  t["putchar"] = addr(&bi_putchar<true>);
  t["putchar_unlocked"] = addr(&bi_putchar<false>);
  t["fputs"] = addr(&bi_fputs<true>);
  t["fputs_unlocked"] = addr(&bi_fputs<false>);
  t["puts"] = addr(&bi_puts);
  t["feof"] = addr(&bi_feof<true>);
  t["feof_unlocked"] = addr(&bi_feof<false>);
  t["ferror"] = addr(&bi_ferror<true>);
  t["ferror_unlocked"] = addr(&bi_ferror<false>);
  t["clearerr"] = addr(&bi_clearerr<true>);
  t["clearerr_unlocked"] = addr(&bi_clearerr<false>);
  t["fileno"] = addr(&bi_fileno<true>);
  t["fileno_unlocked"] = addr(&bi_fileno<false>);
  t["fseek"] = t["fseeko"] = t["fseeko64"] = addr(&bi_fseek);
  t["ftell"] = t["ftello"] = t["ftello64"] = addr(&bi_ftell);
  t["rewind"] = addr(&bi_rewind);
  t["fgetpos"] = t["fgetpos64"] = addr(&bi_fgetpos);
  t["fsetpos"] = t["fsetpos64"] = addr(&bi_fsetpos);
  t["setvbuf"] = addr(&bi_setvbuf);
  t["setbuf"] = addr(&bi_setbuf);
  t["setbuffer"] = addr(&bi_setbuffer);
  t["setlinebuf"] = addr(&bi_setlinebuf);
  t["flockfile"] = addr(&bi_flockfile);
  t["ftrylockfile"] = addr(&bi_ftrylockfile);
  t["funlockfile"] = addr(&bi_funlockfile);
  t["__fbufsize"] = addr(&bi_fbufsize);
  t["__freading"] = addr(&bi_freading);
  t["__fwriting"] = addr(&bi_fwriting);
  t["__freadable"] = addr(&bi_freadable);
  t["__fwritable"] = addr(&bi_fwritable);
  t["__flbf"] = addr(&bi_flbf);
  t["__fpending"] = addr(&bi_fpending);
  t["__freadahead"] = addr(&bi_freadahead);
  t["_flushlbf"] = addr(&bi_flushlbf);
  t["__fseterr"] = addr(&bi_fseterr);
  t["__fsetlocking"] = addr(&bi_fsetlocking);
  t["fgetwc"] = t["getwc"] = addr(&bi_fgetwc);
  t["getwchar"] = addr(&bi_getwchar);
  t["ungetwc"] = addr(&bi_ungetwc);
  t["fputwc"] = t["putwc"] = addr(&bi_fputwc);
  t["putwchar"] = addr(&bi_putwchar);
  t["fgetws"] = addr(&bi_fgetws);
  t["fputws"] = addr(&bi_fputws);
  t["fwide"] = addr(&bi_fwide);
  t["__fgets_chk"] = addr(&bi_fgets_chk);
  t["__fread_chk"] = addr(&bi_fread_chk);
  t["__fwrite_chk"] = addr(&bi_fwrite_chk);
}

}  // namespace aa::bionic
