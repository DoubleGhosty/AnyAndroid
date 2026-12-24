// stdio.h: FILE streams over the shims' descriptors (files.cpp) and the printf family
// (format.cpp), after bionic's libc/stdio/stdio.cpp (android-17.0.0_r1). FILE is opaque to an
// LP64 .so (stdio.h declares struct __sFILE only), so the stream is the shims' own structure;
// stdin, stdout and stderr are the FILE* variables bionic exports since API 23.
// Not here: wide-character scanf and printf on streams, popen, tmpfile.

#include <algorithm>
#include <bit>
#include <climits>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <vector>

#include "bionic/internal.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

struct Stream {
  int fd = -1;
  bool readable = false, writable = false;
  bool eof = false, error = false;
  std::vector<char> in;   // read ahead, consumed from in_pos
  size_t in_pos = 0;
  std::string out;        // written, not yet flushed
  bool line_buffered = false;
  std::recursive_mutex lock;
};

// bionic's __sF[3] (stdin, stdout, stderr of libraries built before API 23: `stdout` is
// &__sF[1]): the three standard streams lie at intervals of sizeof(FILE), 152 bytes on LP64.
constexpr size_t kBionicFileSize = 152;
static_assert(sizeof(Stream) <= kBionicFileSize);
alignas(16) unsigned char g_sF[3][kBionicFileSize];
Stream& g_stdin = *new (g_sF[0]) Stream{0, true, false};
Stream& g_stdout = *new (g_sF[1]) Stream{1, false, true};
Stream& g_stderr = *new (g_sF[2]) Stream{2, false, true};
Stream* g_stdin_ptr = &g_stdin;
Stream* g_stdout_ptr = &g_stdout;
Stream* g_stderr_ptr = &g_stderr;

std::mutex g_streams_lock;
std::set<Stream*>& open_streams() {
  static std::set<Stream*> s{&g_stdin, &g_stdout, &g_stderr};
  return s;
}

int flush(Stream* f) {
  if (f->out.empty()) return 0;
  size_t done = 0;
  while (done < f->out.size()) {
    int64_t n = fd_write(f->fd, f->out.data() + done, f->out.size() - done);
    if (n <= 0) {
      f->error = true;
      f->out.erase(0, done);
      return -1;
    }
    done += size_t(n);
  }
  f->out.clear();
  return 0;
}

// Unread input goes back to the descriptor's offset before a seek or a write.
void drop_input(Stream* f) {
  size_t unread = f->in.size() - f->in_pos;
  if (unread && f->fd > 2) fd_seek(f->fd, -int64_t(unread), 1 /* SEEK_CUR */);
  f->in.clear();
  f->in_pos = 0;
}

size_t write_stream(Stream* f, const char* data, size_t n) {
  if (!f->writable) {
    f->error = true;
    set_errno(kEBADF);
    return 0;
  }
  drop_input(f);
  f->out.append(data, n);
  bool now = f->fd <= 2 || f->out.size() >= 4096 || (f->line_buffered && std::memchr(data, '\n', n));
  if (now && flush(f) != 0) return 0;
  return n;
}

bool fill(Stream* f) {
  if (f->in_pos < f->in.size()) return true;
  if (!f->readable) {
    f->error = true;
    set_errno(kEBADF);
    return false;
  }
  flush(f);
  f->in.resize(4096);
  int64_t n = fd_read(f->fd, f->in.data(), f->in.size());
  if (n <= 0) {
    f->in.clear();
    f->in_pos = 0;
    if (n == 0) {
      f->eof = true;
    } else {
      f->error = true;
    }
    return false;
  }
  f->in.resize(size_t(n));
  f->in_pos = 0;
  return true;
}

// fopen's mode: r, w, a, + and the b, e, x modifiers.
bool parse_mode(const char* mode, int* flags, bool* readable, bool* writable) {
  int access;
  switch (mode[0]) {
    case 'r': access = vfs::kO_RDONLY, *flags = 0; break;
    case 'w': access = vfs::kO_WRONLY, *flags = vfs::kO_CREAT | vfs::kO_TRUNC; break;
    case 'a': access = vfs::kO_WRONLY, *flags = vfs::kO_CREAT | vfs::kO_APPEND; break;
    default: return false;
  }
  for (const char* p = mode + 1; *p; ++p) {
    if (*p == '+') access = vfs::kO_RDWR;
    if (*p == 'x') *flags |= vfs::kO_EXCL;
  }
  *flags |= access;
  *readable = access != vfs::kO_WRONLY;
  *writable = access != vfs::kO_RDONLY;
  return true;
}

Stream* new_stream(int fd, bool readable, bool writable) {
  auto* f = new Stream;
  f->fd = fd;
  f->readable = readable;
  f->writable = writable;
  std::lock_guard<std::mutex> lock(g_streams_lock);
  open_streams().insert(f);
  return f;
}

Stream* AA_SYSV bi_fopen(const char* path, const char* mode) {
  int flags;
  bool r, w;
  if (!mode || !parse_mode(mode, &flags, &r, &w)) return set_errno(kEINVAL), nullptr;
  int fd = fd_open(path, flags, 0666);
  if (fd < 0) return nullptr;
  return new_stream(fd, r, w);
}

Stream* AA_SYSV bi_fdopen(int fd, const char* mode) {
  int flags;
  bool r, w;
  if (!mode || !parse_mode(mode, &flags, &r, &w)) return set_errno(kEINVAL), nullptr;
  if (fd < 0) return set_errno(kEBADF), nullptr;
  return new_stream(fd, r, w);
}

int AA_SYSV bi_fclose(Stream* f) {
  int r;
  {
    std::lock_guard<std::recursive_mutex> l(f->lock);
    r = flush(f);
    if (fd_close(f->fd) != 0) r = -1;
  }
  if (f == &g_stdin || f == &g_stdout || f == &g_stderr) return r;
  {
    std::lock_guard<std::mutex> lock(g_streams_lock);
    open_streams().erase(f);
  }
  delete f;
  return r == 0 ? 0 : -1;  // EOF
}

int AA_SYSV bi_fflush(Stream* f) {
  if (!f) {
    std::lock_guard<std::mutex> lock(g_streams_lock);
    int r = 0;
    for (Stream* s : open_streams()) {
      std::lock_guard<std::recursive_mutex> l(s->lock);
      if (flush(s) != 0) r = -1;
    }
    return r;
  }
  std::lock_guard<std::recursive_mutex> l(f->lock);
  return flush(f);
}

size_t AA_SYSV bi_fwrite(const void* p, size_t size, size_t n, Stream* f) {
  if (!size || !n) return 0;
  if (n > SIZE_MAX / size) return set_errno(kEINVAL), 0;
  std::lock_guard<std::recursive_mutex> l(f->lock);
  return write_stream(f, static_cast<const char*>(p), size * n) / size;
}

size_t AA_SYSV bi_fread(void* p, size_t size, size_t n, Stream* f) {
  if (!size || !n) return 0;
  if (n > SIZE_MAX / size) return set_errno(kEINVAL), 0;
  std::lock_guard<std::recursive_mutex> l(f->lock);
  size_t want = size * n, got = 0;
  char* out = static_cast<char*>(p);
  while (got < want && fill(f)) {
    size_t k = f->in.size() - f->in_pos;
    if (k > want - got) k = want - got;
    std::memcpy(out + got, f->in.data() + f->in_pos, k);
    f->in_pos += k;
    got += k;
  }
  return got / size;
}

int AA_SYSV bi_fgetc(Stream* f) {
  std::lock_guard<std::recursive_mutex> l(f->lock);
  if (!fill(f)) return -1;
  return static_cast<unsigned char>(f->in[f->in_pos++]);
}

int AA_SYSV bi_ungetc(int c, Stream* f) {
  if (c == -1) return -1;
  std::lock_guard<std::recursive_mutex> l(f->lock);
  if (f->in_pos > 0) {
    f->in[--f->in_pos] = char(c);
  } else {
    f->in.insert(f->in.begin() + std::ptrdiff_t(f->in_pos), char(c));
  }
  f->eof = false;
  return static_cast<unsigned char>(c);
}

char* AA_SYSV bi_fgets(char* s, int size, Stream* f) {
  if (size <= 0) return set_errno(kEINVAL), nullptr;
  std::lock_guard<std::recursive_mutex> l(f->lock);
  int i = 0;
  while (i < size - 1) {
    if (!fill(f)) break;
    char c = f->in[f->in_pos++];
    s[i++] = c;
    if (c == '\n') break;
  }
  if (i == 0) return nullptr;
  s[i] = '\0';
  return s;
}

// getdelim, getline (OpenBSD's getdelim.c): the bytes up to `sep` included, or to the end, in a
// buffer of malloc that grows; -1 when there is none, or on an error.
int64_t AA_SYSV bi_getdelim(char** buf, size_t* size, int sep, Stream* f) {
  std::lock_guard<std::recursive_mutex> l(f->lock);
  if (!buf || !size) return f->error = true, fail(kEINVAL);
  if (!*buf) *size = 0;
  size_t used = 0;
  bool found = false;
  while (!found && fill(f)) {
    const char* from = f->in.data() + f->in_pos;
    size_t n = f->in.size() - f->in_pos;
    if (const void* end = std::memchr(from, sep, n)) {
      n = size_t(static_cast<const char*>(end) - from) + 1;
      found = true;
    }
    if (used + n + 1 > *size) {
      const size_t wanted = std::max<size_t>(128, std::bit_ceil(used + n + 1));
      auto* grown = static_cast<char*>(reallocate(*buf, wanted));
      if (!grown) return f->error = true, fail(kENOMEM);
      *buf = grown, *size = wanted;
    }
    std::memcpy(*buf + used, from, n);
    f->in_pos += n, used += n;
  }
  if (used == 0 || (!found && f->error)) return -1;
  (*buf)[used] = '\0';
  return int64_t(used);
}
int64_t AA_SYSV bi_getline(char** buf, size_t* size, Stream* f) { return bi_getdelim(buf, size, '\n', f); }

// fgetwc, getwc, ungetwc, fputwc, putwc: wide characters through the stream's bytes, in UTF-8 (the
// encoding of bionic's C.UTF-8 locale and of its multibyte functions here). WEOF is 0xffffffff;
// an invalid sequence sets EILSEQ and the stream's error.
constexpr uint32_t kWeof = 0xffffffffu;
constexpr int kEILSEQ = 84;
uint32_t AA_SYSV bi_fgetwc(Stream* f) {
  std::lock_guard<std::recursive_mutex> l(f->lock);
  int c = bi_fgetc(f);
  if (c < 0) return kWeof;
  int extra = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : -1;
  if (extra < 0) return f->error = true, set_errno(kEILSEQ), kWeof;
  uint32_t value = extra == 0 ? uint32_t(c) : uint32_t(c & (0x3f >> extra));
  for (int i = 0; i < extra; ++i) {
    int k = bi_fgetc(f);
    if (k < 0 || (k & 0xc0) != 0x80) {
      if (k >= 0) bi_ungetc(k, f);
      f->error = true;
      set_errno(kEILSEQ);
      return kWeof;
    }
    value = (value << 6) | uint32_t(k & 0x3f);
  }
  static const uint32_t kMin[4] = {0, 0x80, 0x800, 0x10000};
  if (value < kMin[extra] || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) {
    f->error = true;
    set_errno(kEILSEQ);
    return kWeof;
  }
  return value;
}
size_t utf8_encode(uint32_t wc, char out[4]) {
  if (wc < 0x80) return out[0] = char(wc), 1;
  if (wc < 0x800) return out[0] = char(0xc0 | (wc >> 6)), out[1] = char(0x80 | (wc & 0x3f)), 2;
  if (wc < 0x10000) {
    if (wc >= 0xd800 && wc <= 0xdfff) return 0;
    out[0] = char(0xe0 | (wc >> 12));
    out[1] = char(0x80 | ((wc >> 6) & 0x3f));
    out[2] = char(0x80 | (wc & 0x3f));
    return 3;
  }
  if (wc > 0x10ffff) return 0;
  out[0] = char(0xf0 | (wc >> 18));
  out[1] = char(0x80 | ((wc >> 12) & 0x3f));
  out[2] = char(0x80 | ((wc >> 6) & 0x3f));
  out[3] = char(0x80 | (wc & 0x3f));
  return 4;
}
uint32_t AA_SYSV bi_ungetwc(uint32_t wc, Stream* f) {
  if (wc == kWeof) return kWeof;
  char bytes[4];
  size_t n = utf8_encode(wc, bytes);
  if (n == 0) return set_errno(kEILSEQ), kWeof;
  std::lock_guard<std::recursive_mutex> l(f->lock);
  for (size_t i = n; i-- > 0;) bi_ungetc(static_cast<unsigned char>(bytes[i]), f);
  return wc;
}
uint32_t AA_SYSV bi_fputwc(uint32_t wc, Stream* f) {
  char bytes[4];
  size_t n = utf8_encode(wc, bytes);
  if (n == 0) return f->error = true, set_errno(kEILSEQ), kWeof;
  std::lock_guard<std::recursive_mutex> l(f->lock);
  return write_stream(f, bytes, n) == n ? wc : kWeof;
}

int AA_SYSV bi_fputc(int c, Stream* f) {
  char ch = char(c);
  std::lock_guard<std::recursive_mutex> l(f->lock);
  return write_stream(f, &ch, 1) == 1 ? static_cast<unsigned char>(ch) : -1;
}
int AA_SYSV bi_fputs(const char* s, Stream* f) {
  size_t n = std::strlen(s);
  std::lock_guard<std::recursive_mutex> l(f->lock);
  return write_stream(f, s, n) == n ? 0 : -1;
}
int AA_SYSV bi_puts(const char* s) {
  std::lock_guard<std::recursive_mutex> l(g_stdout.lock);
  if (bi_fputs(s, &g_stdout) != 0 || bi_fputc('\n', &g_stdout) == -1) return -1;
  return 0;
}
int AA_SYSV bi_putchar(int c) { return bi_fputc(c, &g_stdout); }
int AA_SYSV bi_getchar() { return bi_fgetc(&g_stdin); }

int AA_SYSV bi_feof(Stream* f) { return f->eof; }
int AA_SYSV bi_ferror(Stream* f) { return f->error; }
void AA_SYSV bi_clearerr(Stream* f) { f->eof = f->error = false; }
int AA_SYSV bi_fileno(Stream* f) { return f->fd; }

int AA_SYSV bi_fseek(Stream* f, int64_t offset, int whence) {
  std::lock_guard<std::recursive_mutex> l(f->lock);
  if (flush(f) != 0) return -1;
  drop_input(f);
  if (fd_seek(f->fd, offset, whence) < 0) return -1;
  f->eof = false;
  return 0;
}
int64_t AA_SYSV bi_ftell(Stream* f) {
  std::lock_guard<std::recursive_mutex> l(f->lock);
  int64_t pos = fd_seek(f->fd, 0, 1 /* SEEK_CUR */);
  if (pos < 0) return -1;
  return pos - int64_t(f->in.size() - f->in_pos) + int64_t(f->out.size());
}
void AA_SYSV bi_rewind(Stream* f) {
  bi_fseek(f, 0, 0);
  f->error = false;
}
int AA_SYSV bi_setvbuf(Stream* f, char*, int mode, size_t) {
  f->line_buffered = mode == 1;  // _IOLBF; _IONBF and _IOFBF: the defaults above
  return 0;
}

// setbuf (bionic's stdio.cpp): setvbuf with the buffer given, full buffering, BUFSIZ (1024); or
// none without a buffer.
void AA_SYSV bi_setbuf(Stream* f, char* buf) { bi_setvbuf(f, buf, buf != nullptr ? 0 : 2, 1024); }

// --- scanf (scan.cpp) -----------------------------------------------------------------------------

struct StreamSource final : Source {
  explicit StreamSource(Stream* f) : f_(f) {}
  int peek() override { return fill(f_) ? uint8_t(f_->in[f_->in_pos]) : -1; }
  void next() override { ++f_->in_pos; }
  void back(char c) override { bi_ungetc(uint8_t(c), f_); }
  void fail() override { f_->error = true; }
  Stream* f_;
};
int AA_SYSV bi_vfscanf(Stream* f, const char* fmt, SysvVaList* ap) {
  std::lock_guard<std::recursive_mutex> l(f->lock);
  StreamSource source(f);
  return scan(source, fmt, ap);
}
int AA_SYSV bi_fscanf(Stream* f, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vfscanf(f, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}
int AA_SYSV bi_vscanf(const char* fmt, SysvVaList* ap) { return bi_vfscanf(&g_stdin, fmt, ap); }
int AA_SYSV bi_scanf(const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vfscanf(&g_stdin, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}

// --- printf ---------------------------------------------------------------------------------------

// The number of characters, or -1 with EOVERFLOW past INT_MAX (bionic's __vfprintf).
int counted(const std::string& s) {
  if (s.size() > size_t(INT_MAX)) return fail(kEOVERFLOW);
  return int(s.size());
}

int AA_SYSV bi_vsnprintf(char* s, size_t n, const char* fmt, SysvVaList* ap) {
  if (n > size_t(INT64_MAX)) fortify_fatal("vsnprintf: size " + std::to_string(n) + " > SSIZE_MAX");
  std::string text = format(fmt, ap);
  if (n) {
    size_t k = text.size() < n - 1 ? text.size() : n - 1;
    std::memcpy(s, text.data(), k);
    s[k] = '\0';
  }
  return counted(text);
}
int AA_SYSV bi_snprintf(char* s, size_t n, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vsnprintf(s, n, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}
int AA_SYSV bi_vsprintf(char* s, const char* fmt, SysvVaList* ap) {
  std::string text = format(fmt, ap);
  std::memcpy(s, text.c_str(), text.size() + 1);
  return counted(text);
}
int AA_SYSV bi_sprintf(char* s, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vsprintf(s, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}
int AA_SYSV bi_vasprintf(char** out, const char* fmt, SysvVaList* ap) {
  std::string text = format(fmt, ap);
  int n = counted(text);
  if (n < 0) return -1;
  char* p = static_cast<char*>(allocate(text.size() + 1));
  if (!p) return -1;
  std::memcpy(p, text.c_str(), text.size() + 1);
  *out = p;
  return n;
}
int AA_SYSV bi_asprintf(char** out, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vasprintf(out, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}
int AA_SYSV bi_vfprintf(Stream* f, const char* fmt, SysvVaList* ap) {
  std::string text = format(fmt, ap);
  std::lock_guard<std::recursive_mutex> l(f->lock);
  if (write_stream(f, text.data(), text.size()) != text.size()) return -1;
  return counted(text);
}
int AA_SYSV bi_fprintf(Stream* f, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vfprintf(f, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}
int AA_SYSV bi_vprintf(const char* fmt, SysvVaList* ap) { return bi_vfprintf(&g_stdout, fmt, ap); }
int AA_SYSV bi_printf(const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vfprintf(&g_stdout, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}
int AA_SYSV bi_vdprintf(int fd, const char* fmt, SysvVaList* ap) {
  std::string text = format(fmt, ap);
  if (fd_write(fd, text.data(), text.size()) < 0) return -1;
  return counted(text);
}
int AA_SYSV bi_dprintf(int fd, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vdprintf(fd, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}

void AA_SYSV bi_perror(const char* msg) {
  if (!msg) msg = "";
  int e = error_number();
  const char* t = error_text(e);
  std::string text = std::string(msg) + (*msg ? ": " : "") + (t ? t : "Unknown error " + std::to_string(e)) + "\n";
  std::lock_guard<std::recursive_mutex> l(g_stderr.lock);
  write_stream(&g_stderr, text.data(), text.size());
}

// --- FORTIFY ------------------------------------------------------------------------------------

void check_access(const char* fn, const char* action, size_t claim, size_t actual) {
  if (claim > actual) {
    fortify_fatal(std::string(fn) + ": prevented " + std::to_string(claim) + "-byte " + action + " " +
                  std::to_string(actual) + "-byte buffer");
  }
}

int AA_SYSV bi_vsnprintf_chk(char* s, size_t n, int, size_t dst_len, const char* fmt, SysvVaList* ap) {
  check_access("vsnprintf", "write into", n, dst_len);
  return bi_vsnprintf(s, n, fmt, ap);
}
int AA_SYSV bi_snprintf_chk(char* s, size_t n, int flags, size_t dst_len, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vsnprintf_chk(s, n, flags, dst_len, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}
int AA_SYSV bi_vsprintf_chk(char* s, int, size_t dst_len, const char* fmt, SysvVaList* ap) {
  // The size is checked before writing (bionic writes with vsnprintf then checks the result).
  std::string text = format(fmt, ap);
  check_access("vsprintf", "write into", text.size() + 1, dst_len);
  std::memcpy(s, text.c_str(), text.size() + 1);
  return counted(text);
}
int AA_SYSV bi_sprintf_chk(char* s, int flags, size_t dst_len, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  int r = bi_vsprintf_chk(s, flags, dst_len, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}
char* AA_SYSV bi_fgets_chk(char* s, int size, Stream* f, size_t dst_len) {
  check_access("fgets", "write into", size_t(size), dst_len);
  return bi_fgets(s, size, f);
}
size_t AA_SYSV bi_fread_chk(void* p, size_t size, size_t n, Stream* f, size_t buf_size) {
  if (size && n <= SIZE_MAX / size) check_access("fread", "write into", size * n, buf_size);
  return bi_fread(p, size, n, f);
}
size_t AA_SYSV bi_fwrite_chk(const void* p, size_t size, size_t n, Stream* f, size_t buf_size) {
  if (size && n <= SIZE_MAX / size) check_access("fwrite", "read from", size * n, buf_size);
  return bi_fwrite(p, size, n, f);
}

}  // namespace

void add_stdio(Table& t) {
  t["stdin"] = &g_stdin_ptr;
  t["__sF"] = g_sF;
  t["stdout"] = &g_stdout_ptr;
  t["stderr"] = &g_stderr_ptr;
  t["fopen"] = addr(&bi_fopen);
  t["fopen64"] = addr(&bi_fopen);
  t["fdopen"] = addr(&bi_fdopen);
  t["fclose"] = addr(&bi_fclose);
  t["fflush"] = addr(&bi_fflush);
  t["fwrite"] = addr(&bi_fwrite);
  t["fread"] = addr(&bi_fread);
  t["fgetc"] = addr(&bi_fgetc);
  t["getc"] = addr(&bi_fgetc);
  t["ungetc"] = addr(&bi_ungetc);
  t["fgets"] = addr(&bi_fgets);
  t["getdelim"] = addr(&bi_getdelim);
  t["getline"] = addr(&bi_getline);
  t["fputc"] = addr(&bi_fputc);
  t["fgetwc"] = addr(&bi_fgetwc);
  t["getwc"] = addr(&bi_fgetwc);
  t["ungetwc"] = addr(&bi_ungetwc);
  t["fputwc"] = addr(&bi_fputwc);
  t["putwc"] = addr(&bi_fputwc);
  t["putc"] = addr(&bi_fputc);
  t["fputs"] = addr(&bi_fputs);
  t["puts"] = addr(&bi_puts);
  t["putchar"] = addr(&bi_putchar);
  t["getchar"] = addr(&bi_getchar);
  t["feof"] = addr(&bi_feof);
  t["ferror"] = addr(&bi_ferror);
  t["clearerr"] = addr(&bi_clearerr);
  t["fileno"] = addr(&bi_fileno);
  t["fseek"] = addr(&bi_fseek);
  t["fseeko"] = addr(&bi_fseek);
  t["fseeko64"] = addr(&bi_fseek);
  t["ftell"] = addr(&bi_ftell);
  t["ftello"] = addr(&bi_ftell);
  t["ftello64"] = addr(&bi_ftell);
  t["rewind"] = addr(&bi_rewind);
  t["setvbuf"] = addr(&bi_setvbuf);
  t["setbuf"] = addr(&bi_setbuf);
  t["fscanf"] = addr(&bi_fscanf);
  t["vfscanf"] = addr(&bi_vfscanf);
  t["scanf"] = addr(&bi_scanf);
  t["vscanf"] = addr(&bi_vscanf);
  t["vsnprintf"] = addr(&bi_vsnprintf);
  t["snprintf"] = addr(&bi_snprintf);
  t["vsprintf"] = addr(&bi_vsprintf);
  t["sprintf"] = addr(&bi_sprintf);
  t["vasprintf"] = addr(&bi_vasprintf);
  t["asprintf"] = addr(&bi_asprintf);
  t["vfprintf"] = addr(&bi_vfprintf);
  t["fprintf"] = addr(&bi_fprintf);
  t["vprintf"] = addr(&bi_vprintf);
  t["printf"] = addr(&bi_printf);
  t["vdprintf"] = addr(&bi_vdprintf);
  t["dprintf"] = addr(&bi_dprintf);
  t["perror"] = addr(&bi_perror);
  t["__vsnprintf_chk"] = addr(&bi_vsnprintf_chk);
  t["__snprintf_chk"] = addr(&bi_snprintf_chk);
  t["__vsprintf_chk"] = addr(&bi_vsprintf_chk);
  t["__sprintf_chk"] = addr(&bi_sprintf_chk);
  t["__fgets_chk"] = addr(&bi_fgets_chk);
  t["__fread_chk"] = addr(&bi_fread_chk);
  t["__fwrite_chk"] = addr(&bi_fwrite_chk);
}

}  // namespace aa::bionic
