// libz.so's gzip files (gzopen, gzread, gzgets, gzprintf...), on the shims' descriptors (files.cpp)
// and the streams of zlib_stream.h: the behaviour of zlib's gzlib.c, gzread.c and gzwrite.c as
// Android 17 ships them (1.3.2.1, android-17.0.0_r1). Reading takes a gzip file of one or more
// members, ignores what follows the last one, and gives a file that is not gzip as it is.
// Not here: gzopen's 'N' (non-blocking descriptors), which is ignored.
#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "internal.h"
#include "vfs/vfs.h"
#include "zlib_stream.h"

namespace aa::bionic {

namespace {

using zlib::kBufError, zlib::kDataError, zlib::kErrno, zlib::kNeedDict, zlib::kOk, zlib::kStreamEnd, zlib::kStreamError;

constexpr int kSet = 0, kCur = 1, kEnd = 2;  // whence

struct GzFile {
  // zlib.h's struct gzFile_s: the gzgetc macro reads and moves these three from the caller's code.
  uint32_t have = 0;
  uint8_t* next = nullptr;
  int64_t pos = 0;  // in the uncompressed data

  bool writing = false;
  int fd = -1;
  std::string path;
  size_t size = 0, want = 8192;  // of the buffers; size 0: not allocated yet
  std::vector<uint8_t> in, out;
  int direct = 0;  // reading: 1 auto-detect or not gzip, 0 gzip, -1 gzip only; writing: 1 no compression
  int64_t skip = 0;
  int err = kOk;
  std::string message;

  // Reading.
  enum class How { kLook, kCopy, kGzip } how = How::kLook;
  int64_t start = 0;
  bool eof = false, past = false;
  int junk = -1;  // -1: the first member; 1: what follows a member, perhaps not gzip; 0: gzip
  zlib::Io raw;   // the compressed bytes read and not decoded yet, in `in`
  std::unique_ptr<zlib::Inflate> inflate;

  // Writing.
  int level = -1, strategy = 0;
  bool reset = false;  // the member is finished: the next data starts another
  size_t filled = 0;   // of `in`
  std::unique_ptr<zlib::Deflate> deflate;

  // No compressed data left, neither to decode nor to give out.
  bool drained() const { return raw.in_size == 0 && !(inflate && inflate->pending()); }
  bool failed() const { return err != kOk && err != kBufError; }
  void error(int code, const char* text = nullptr) {
    if (code != kOk && code != kBufError) have = 0;
    err = code;
    message = text ? path + ": " + text : std::string();
  }
  void restart() {
    have = 0, pos = 0, skip = 0;
    eof = past = reset = false;
    how = How::kLook;
    junk = -1;
    raw = {};
    filled = 0;
    error(kOk);
  }
};

bool open_flags(const char* mode, GzFile& f, int* flags) {
  char kind = 0;
  bool exclusive = false;
  for (; *mode; ++mode) {
    switch (*mode) {
      case 'r': case 'w': case 'a': kind = *mode; break;
      case '+': return false;
      case 'x': exclusive = true; break;
      case 'f': f.strategy = 1; break;  // Z_FILTERED
      case 'h': f.strategy = 2; break;  // Z_HUFFMAN_ONLY
      case 'R': f.strategy = 3; break;  // Z_RLE
      case 'F': f.strategy = 4; break;  // Z_FIXED
      case 'G': f.direct = -1; break;
      case 'T': f.direct = 1; break;
      default:
        if (*mode >= '0' && *mode <= '9') f.level = *mode - '0';
        break;
    }
  }
  f.writing = kind != 'r';
  if (!kind || f.direct == (f.writing ? -1 : 1)) return false;
  if (!f.writing) {
    if (f.direct == 0) f.direct = 1;
    *flags = vfs::kO_RDONLY;
  } else {
    *flags = vfs::kO_WRONLY | vfs::kO_CREAT | (exclusive ? vfs::kO_EXCL : 0) | (kind == 'w' ? vfs::kO_TRUNC : vfs::kO_APPEND);
  }
  return true;
}

GzFile* open_gz(const char* path, int fd, const char* mode) {
  if (!path || !mode) return nullptr;
  auto f = std::make_unique<GzFile>();
  int flags = 0;
  if (!open_flags(mode, *f, &flags)) return nullptr;
  f->path = path;
  f->fd = fd == -1 ? fd_open(path, flags, 0666) : fd;
  if (f->fd == -1) return nullptr;
  if (f->writing && (flags & vfs::kO_APPEND)) fd_seek(f->fd, 0, kEnd);  // for gzoffset
  if (!f->writing) f->start = std::max<int64_t>(fd_seek(f->fd, 0, kCur), 0);
  return f.release();
}

GzFile* AA_SYSV bi_gzopen(const char* path, const char* mode) { return open_gz(path, -1, mode); }
GzFile* AA_SYSV bi_gzdopen(int fd, const char* mode) {
  if (fd == -1) return nullptr;
  return open_gz(("<fd:" + std::to_string(fd) + ">").c_str(), fd, mode);
}
int AA_SYSV bi_gzbuffer(GzFile* f, uint32_t size) {
  if (!f || f->size != 0 || uint32_t(size << 1) < size) return -1;
  f->want = std::max(size, 8u);
  return 0;
}

// --- Reading --------------------------------------------------------------------------------------

// Up to `n` bytes of the file; false on an error, `eof` set at the end.
bool load(GzFile* f, uint8_t* to, size_t n, size_t* got) {
  *got = 0;
  while (*got < n) {
    const int64_t r = fd_read(f->fd, to + *got, n - *got);
    if (r < 0) return f->error(kErrno, error_text(error_number())), false;
    if (r == 0) {
      f->eof = true;
      break;
    }
    *got += size_t(r);
  }
  return true;
}

// More compressed bytes after those left in `in`.
bool refill(GzFile* f) {
  if (f->failed()) return false;
  if (f->eof) return true;
  if (f->raw.in_size && f->raw.in != f->in.data()) std::memmove(f->in.data(), f->raw.in, f->raw.in_size);
  size_t got = 0;
  if (!load(f, f->in.data() + f->raw.in_size, f->size - f->raw.in_size, &got)) return false;
  f->raw.in = f->in.data();
  f->raw.in_size += got;
  return true;
}

// At the start of a member, or of a file that is not gzip.
bool look(GzFile* f) {
  if (f->size == 0) {
    f->in.resize(f->want);
    f->out.resize(f->want * 2);
    f->size = f->want;
    f->inflate = std::make_unique<zlib::Inflate>();
    f->inflate->reset(15 + 16);
  }
  if (f->direct == -1 || f->junk == 0) {
    f->inflate->reset();
    f->how = GzFile::How::kGzip;
    f->junk = f->junk != -1;
    f->direct = 0;
    return true;
  }
  if (!refill(f)) return false;
  if (f->raw.in_size == 0) return true;
  const uint8_t* p = f->raw.in;
  if (f->raw.in_size > 3 && p[0] == 31 && p[1] == 139 && p[2] == 8 && p[3] < 32) {
    f->inflate->reset();
    f->how = GzFile::How::kGzip;
    f->junk = 1;
    f->direct = 0;
    return true;
  }
  std::memcpy(f->out.data(), f->raw.in, f->raw.in_size);
  f->next = f->out.data();
  f->have = uint32_t(f->raw.in_size);
  f->raw.in_size = 0;
  f->how = GzFile::How::kCopy;
  return true;
}

// Decodes into `to`; `have` and `next` say what came.
bool decode(GzFile* f, uint8_t* to, size_t size) {
  zlib::Io& io = f->raw;
  io.out = to, io.out_size = size;
  int r = kOk;
  do {
    if (f->drained() && !refill(f)) {
      r = f->err;
      break;
    }
    if (f->drained()) {
      f->error(kBufError, "unexpected end of file");
      break;
    }
    r = f->inflate->run(io, zlib::kNoFlush);
    if (io.out_size < size) f->junk = 0;
    if (r == kStreamError || r == kNeedDict) {
      f->error(kStreamError, "internal error: inflate stream corrupt");
      break;
    }
    if (r == kDataError) {
      if (f->junk == 1) {  // not a member: what follows the last one is ignored
        io.in_size = 0;
        f->eof = true;
        f->how = GzFile::How::kLook;
        r = kOk;
        break;
      }
      f->error(kDataError, f->inflate->message() ? f->inflate->message() : "compressed data error");
      break;
    }
  } while (io.out_size && r != kStreamEnd);
  f->have = uint32_t(size - io.out_size);
  f->next = to;
  if (r == kStreamEnd) {
    f->junk = 0;
    f->how = GzFile::How::kLook;
    return true;
  }
  return r == kOk;
}

// Fills `out`; `have` stays 0 at the end of the file.
bool fetch(GzFile* f) {
  do {
    switch (f->how) {
      case GzFile::How::kLook:
        if (!look(f)) return false;
        if (f->how == GzFile::How::kLook) return true;
        break;
      case GzFile::How::kCopy: {
        size_t got = 0;
        const bool ok = load(f, f->out.data(), f->size * 2, &got);
        if (!ok) return false;
        f->have = uint32_t(got);
        f->next = f->out.data();
        return true;
      }
      case GzFile::How::kGzip:
        if (!decode(f, f->out.data(), f->size * 2)) return false;
        break;
    }
  } while (f->have == 0 && (!f->eof || !f->drained()));
  return true;
}

void take(GzFile* f, size_t n) {
  f->have -= uint32_t(n), f->next += n, f->pos += int64_t(n);
}

// The bytes a gzseek still has to pass.
bool pass(GzFile* f) {
  while (f->skip) {
    if (f->have) {
      const size_t n = size_t(std::min<int64_t>(f->have, f->skip));
      take(f, n);
      f->skip -= int64_t(n);
    } else if (f->eof && f->drained()) {
      break;
    } else if (!fetch(f)) {
      return false;
    }
  }
  return true;
}

size_t read(GzFile* f, uint8_t* to, size_t size) {
  if (size == 0 || (f->skip && !pass(f))) return 0;
  size_t got = 0;
  for (bool error = false; got < size && !error;) {
    size_t n = std::min<size_t>(size - got, UINT32_MAX);
    if (f->have) {
      n = std::min<size_t>(n, f->have);
      std::memcpy(to + got, f->next, n);
      f->next += n, f->have -= uint32_t(n);
      if (f->err != kOk) error = true;  // of the fetch that gave these bytes
    } else if (f->eof && f->drained()) {
      break;
    } else if (f->how == GzFile::How::kLook || n < f->size * 2) {
      if (!fetch(f) && f->have == 0) error = true;
      continue;
    } else if (f->how == GzFile::How::kCopy) {
      error = !load(f, to + got, n, &n);
    } else {
      error = !decode(f, to + got, n);
      n = f->have;
      f->have = 0;
    }
    got += n;
    f->pos += int64_t(n);
  }
  if (got < size && f->eof) f->past = true;
  return got;
}

// Whether `f` can be read now; the error of a file cut short is forgotten.
bool readable(GzFile* f) {
  if (!f || f->writing || f->failed()) return false;
  f->error(kOk);
  return true;
}

int AA_SYSV bi_gzread(GzFile* f, void* to, uint32_t size) {
  if (!readable(f)) return -1;
  if (int32_t(size) < 0) return f->error(kStreamError, "request does not fit in an int"), -1;
  const size_t got = read(f, static_cast<uint8_t*>(to), size);
  return got == 0 && f->failed() ? -1 : int(got);
}
size_t AA_SYSV bi_gzfread(void* to, size_t size, size_t count, GzFile* f) {
  if (!readable(f)) return 0;
  if (size && count > SIZE_MAX / size) return f->error(kStreamError, "request does not fit in a size_t"), 0;
  return size && count ? read(f, static_cast<uint8_t*>(to), size * count) / size : 0;
}
int AA_SYSV bi_gzgetc(GzFile* f) {
  if (!readable(f)) return -1;
  uint8_t c;
  return read(f, &c, 1) < 1 ? -1 : c;
}
int AA_SYSV bi_gzungetc(int c, GzFile* f) {
  if (!f || f->writing) return -1;
  if (f->how == GzFile::How::kLook && f->have == 0) look(f);
  if (!readable(f) || (f->skip && !pass(f)) || c < 0) return -1;
  uint8_t* const end = f->out.data() + f->out.size();
  if (f->have == 0) {
    f->next = end;
  } else if (f->have == f->out.size()) {
    f->error(kDataError, "out of room to push characters");
    return -1;
  } else if (f->next == f->out.data()) {
    std::memmove(end - f->have, f->next, f->have);
    f->next = end - f->have;
  }
  *--f->next = uint8_t(c);
  ++f->have, --f->pos;
  f->past = false;
  return c;
}
char* AA_SYSV bi_gzgets(GzFile* f, char* to, int size) {
  if (!to || size < 1 || !readable(f) || (f->skip && !pass(f))) return nullptr;
  size_t used = 0;
  const size_t room = size_t(size) - 1;
  while (used < room) {
    if (f->have == 0 && !fetch(f)) break;
    if (f->have == 0) {
      f->past = true;
      break;
    }
    size_t n = std::min<size_t>(f->have, room - used);
    const void* eol = std::memchr(f->next, '\n', n);
    if (eol) n = size_t(static_cast<const uint8_t*>(eol) - f->next) + 1;
    std::memcpy(to + used, f->next, n);
    take(f, n);
    used += n;
    if (eol) break;
  }
  if (used == 0) return nullptr;
  to[used] = '\0';
  return to;
}
int AA_SYSV bi_gzdirect(GzFile* f) {
  if (!f) return 0;
  if (!f->writing && f->how == GzFile::How::kLook && f->have == 0) look(f);
  return f->direct == 1;
}

// --- Writing --------------------------------------------------------------------------------------

bool put(GzFile* f, const uint8_t* from, size_t n) {
  while (n) {
    const int64_t w = fd_write(f->fd, from, n);
    if (w < 0) return f->error(kErrno, error_text(error_number())), false;
    from += w, n -= size_t(w);
  }
  return true;
}

void allocate_writer(GzFile* f) {
  if (f->size) return;
  f->size = f->want;
  f->in.resize(f->size);
  if (f->direct) return;
  f->out.resize(f->size);
  f->next = f->out.data();  // the start of what is compressed and not written
  f->raw.out = f->out.data(), f->raw.out_size = f->size;
  f->deflate = std::make_unique<zlib::Deflate>();
  if (!f->deflate->reset(15 + 16, f->level, f->strategy)) f->deflate->reset(15 + 16, -1, 0);
}

// Compresses `n` bytes; a flush also writes everything to the file, Z_FINISH ends the member.
bool compress(GzFile* f, const uint8_t* from, size_t n, int flush) {
  allocate_writer(f);
  if (f->direct) return put(f, from, n);
  if (f->reset) {
    if (n == 0 && flush == zlib::kNoFlush) return true;
    f->deflate->reset();
    f->reset = false;
  }
  zlib::Io& io = f->raw;
  io.in = from, io.in_size = n;
  int r = kOk;
  for (size_t made = 1; made;) {
    if (io.out_size == 0 || (flush != zlib::kNoFlush && (flush != zlib::kFinish || r == kStreamEnd))) {
      uint8_t* const from_out = f->next;
      f->next = io.out;
      if (!put(f, from_out, size_t(io.out - from_out))) return false;
      if (io.out_size == 0) f->next = io.out = f->out.data(), io.out_size = f->size;
    }
    const size_t room = io.out_size;
    r = f->deflate->run(io, flush);
    if (r == kStreamError) return f->error(kStreamError, "internal error: deflate stream corrupt"), false;
    made = room - io.out_size;
  }
  if (flush == zlib::kFinish) f->reset = true;
  return true;
}

// The bytes gathered in `in`.
bool compress_pending(GzFile* f, int flush) {
  const size_t n = f->filled;
  f->filled = 0;
  return compress(f, f->in.data(), n, flush);
}

// The zeros of a gzseek forward.
bool zeros(GzFile* f) {
  if (f->skip == 0) return true;
  if (f->filled && !compress_pending(f, zlib::kNoFlush)) return false;
  allocate_writer(f);
  std::fill(f->in.begin(), f->in.end(), uint8_t(0));
  while (f->skip) {
    const size_t n = size_t(std::min<int64_t>(int64_t(f->size), f->skip));
    if (!compress(f, f->in.data(), n, zlib::kNoFlush)) return false;
    f->pos += int64_t(n), f->skip -= int64_t(n);
  }
  return true;
}

size_t write(GzFile* f, const uint8_t* from, size_t size) {
  if (size == 0) return 0;
  allocate_writer(f);
  if (!zeros(f)) return 0;
  if (size >= f->size) {
    if (f->filled && !compress_pending(f, zlib::kNoFlush)) return 0;
    if (!compress(f, from, size, zlib::kNoFlush)) return 0;
    f->pos += int64_t(size);
    return size;
  }
  for (size_t done = 0; done < size;) {
    if (f->filled == f->size && !compress_pending(f, zlib::kNoFlush)) return 0;
    const size_t n = std::min(size - done, f->size - f->filled);
    std::memcpy(f->in.data() + f->filled, from + done, n);
    f->filled += n, done += n, f->pos += int64_t(n);
  }
  return size;
}

bool writable(GzFile* f) { return f && f->writing && f->err == kOk; }

int AA_SYSV bi_gzwrite(GzFile* f, const void* from, uint32_t size) {
  if (!writable(f)) return 0;
  if (int32_t(size) < 0) return f->error(kDataError, "requested length does not fit in int"), 0;
  return int(write(f, static_cast<const uint8_t*>(from), size));
}
size_t AA_SYSV bi_gzfwrite(const void* from, size_t size, size_t count, GzFile* f) {
  if (!writable(f)) return 0;
  if (size && count > SIZE_MAX / size) return f->error(kStreamError, "request does not fit in a size_t"), 0;
  return size && count ? write(f, static_cast<const uint8_t*>(from), size * count) / size : 0;
}
int AA_SYSV bi_gzputc(GzFile* f, int c) {
  const uint8_t byte = uint8_t(c);
  return writable(f) && write(f, &byte, 1) == 1 ? byte : -1;
}
int AA_SYSV bi_gzputs(GzFile* f, const char* s) {
  if (!writable(f)) return -1;
  const size_t n = std::strlen(s);
  if (n > size_t(INT_MAX)) return f->error(kStreamError, "string length does not fit in int"), -1;
  return n && write(f, reinterpret_cast<const uint8_t*>(s), n) == 0 ? -1 : int(n);
}
// A text of the buffer's size or more is refused: 0, nothing written.
int AA_SYSV bi_gzvprintf(GzFile* f, const char* fmt, SysvVaList* ap) {
  if (!writable(f)) return kStreamError;
  allocate_writer(f);
  if (!zeros(f)) return f->err;
  const std::string text = format(fmt, ap);
  if (text.empty() || text.size() >= f->size) return 0;
  write(f, reinterpret_cast<const uint8_t*>(text.data()), text.size());
  return f->err != kOk ? f->err : int(text.size());
}
int AA_SYSV bi_gzprintf(GzFile* f, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  const int r = bi_gzvprintf(f, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return r;
}
int AA_SYSV bi_gzflush(GzFile* f, int flush) {
  if (!writable(f) || flush < 0 || flush > zlib::kFinish) return kStreamError;
  if (zeros(f)) compress_pending(f, flush);
  return f->err;
}
int AA_SYSV bi_gzsetparams(GzFile* f, int level, int strategy) {
  if (!writable(f) || f->direct) return kStreamError;
  if (level == f->level && strategy == f->strategy) return kOk;
  if (!zeros(f)) return f->err;
  if (f->size) {
    if (f->filled && !compress_pending(f, zlib::kBlock)) return f->err;
    f->raw.in_size = 0;
    f->deflate->params(f->raw, level, strategy);
  }
  f->level = level, f->strategy = strategy;
  return kOk;
}

// --- Both -----------------------------------------------------------------------------------------

int AA_SYSV bi_gzrewind(GzFile* f) {
  if (!f || f->writing || f->failed() || fd_seek(f->fd, f->start, kSet) == -1) return -1;
  f->restart();
  return 0;
}
int64_t AA_SYSV bi_gzseek(GzFile* f, int64_t offset, int whence) {
  if (!f || f->failed() || (whence != kSet && whence != kCur)) return -1;
  if (whence == kSet) {
    offset -= f->pos;
  } else {
    offset += f->past ? 0 : f->skip;
    f->skip = 0;
  }
  if (!f->writing && f->how == GzFile::How::kCopy && f->pos + offset >= 0) {
    if (fd_seek(f->fd, offset - int64_t(f->have), kCur) == -1) return -1;
    f->have = 0;
    f->eof = f->past = false;
    f->skip = 0;
    f->error(kOk);
    f->raw.in_size = 0;
    return f->pos += offset;
  }
  if (offset < 0) {
    if (f->writing) return -1;
    offset += f->pos;
    if (offset < 0 || bi_gzrewind(f) == -1) return -1;
  }
  if (!f->writing) {
    const size_t n = size_t(std::min<int64_t>(f->have, offset));
    take(f, n);
    offset -= int64_t(n);
  }
  f->skip = offset;
  return f->pos + offset;
}
int64_t AA_SYSV bi_gztell(GzFile* f) { return f ? f->pos + (f->past ? 0 : f->skip) : -1; }
int64_t AA_SYSV bi_gzoffset(GzFile* f) {
  const int64_t at = f ? fd_seek(f->fd, 0, kCur) : -1;
  return at == -1 || f->writing ? at : at - int64_t(f->raw.in_size);
}
int AA_SYSV bi_gzeof(GzFile* f) { return f && !f->writing && f->past; }
const char* AA_SYSV bi_gzerror(GzFile* f, int* code) {
  if (!f) return nullptr;
  if (code) *code = f->err;
  return f->message.c_str();
}
void AA_SYSV bi_gzclearerr(GzFile* f) {
  if (!f) return;
  f->eof = f->past = false;
  f->error(kOk);
}
int AA_SYSV bi_gzclose_r(GzFile* f) {
  if (!f || f->writing) return kStreamError;
  const int r = f->err == kBufError ? kBufError : kOk;
  const int closed = fd_close(f->fd);
  delete f;
  return closed ? kErrno : r;
}
int AA_SYSV bi_gzclose_w(GzFile* f) {
  if (!f || !f->writing) return kStreamError;
  int r = kOk;
  if (!zeros(f)) r = f->err;
  if (!compress_pending(f, zlib::kFinish)) r = f->err;
  if (fd_close(f->fd) == -1) r = kErrno;
  delete f;
  return r;
}
int AA_SYSV bi_gzclose(GzFile* f) { return f && f->writing ? bi_gzclose_w(f) : bi_gzclose_r(f); }

}  // namespace

void add_gzfile(Table& t) {
  t["gzopen"] = t["gzopen64"] = addr(&bi_gzopen);
  t["gzdopen"] = addr(&bi_gzdopen);
  t["gzbuffer"] = addr(&bi_gzbuffer);
  t["gzread"] = addr(&bi_gzread);
  t["gzfread"] = addr(&bi_gzfread);
  t["gzgetc"] = t["gzgetc_"] = addr(&bi_gzgetc);
  t["gzungetc"] = addr(&bi_gzungetc);
  t["gzgets"] = addr(&bi_gzgets);
  t["gzdirect"] = addr(&bi_gzdirect);
  t["gzwrite"] = addr(&bi_gzwrite);
  t["gzfwrite"] = addr(&bi_gzfwrite);
  t["gzputc"] = addr(&bi_gzputc);
  t["gzputs"] = addr(&bi_gzputs);
  t["gzprintf"] = addr(&bi_gzprintf);
  t["gzvprintf"] = addr(&bi_gzvprintf);
  t["gzflush"] = addr(&bi_gzflush);
  t["gzsetparams"] = addr(&bi_gzsetparams);
  t["gzrewind"] = addr(&bi_gzrewind);
  t["gzseek"] = t["gzseek64"] = addr(&bi_gzseek);
  t["gztell"] = t["gztell64"] = addr(&bi_gztell);
  t["gzoffset"] = t["gzoffset64"] = addr(&bi_gzoffset);
  t["gzeof"] = addr(&bi_gzeof);
  t["gzerror"] = addr(&bi_gzerror);
  t["gzclearerr"] = addr(&bi_gzclearerr);
  t["gzclose"] = addr(&bi_gzclose);
  t["gzclose_r"] = addr(&bi_gzclose_r);
  t["gzclose_w"] = addr(&bi_gzclose_w);
}

}  // namespace aa::bionic
