// libz.so (zlib 1.3, /system/lib64 on Android) over miniz: inflate and deflate streams, crc32 and
// adler32. Linux's z_stream (LP64: uLong is 8 bytes) is copied to and from miniz's mz_stream
// (whose mz_ulong is 4 bytes on Windows) around each call; miniz's return and flush codes are
// zlib's. Not here: gzip framing (windowBits + 16), the gz* file functions, custom allocators
// (zalloc and zfree are ignored, as a null one is in zlib).
#include <cstdint>
#include <cstring>

#include "internal.h"
#include "miniz.h"

namespace aa::bionic {

namespace {

// zlib.h's z_stream on x86_64 Linux (112 bytes).
struct ZStream {
  const uint8_t* next_in;
  uint32_t avail_in;
  uint64_t total_in;
  uint8_t* next_out;
  uint32_t avail_out;
  uint64_t total_out;
  const char* msg;
  void* state;
  void* zalloc;
  void* zfree;
  void* opaque;
  int data_type;
  uint64_t adler;
  uint64_t reserved;
};
static_assert(sizeof(ZStream) == 112);

constexpr int kZStreamError = -2, kZVersionError = -6;

struct State {
  mz_stream mz{};
  bool deflate = false;
};

State* state_of(ZStream* s) { return s ? static_cast<State*>(s->state) : nullptr; }

// Runs `op` on the miniz stream with the caller's buffers, then gives the progress back.
template <typename Op>
int step(ZStream* s, Op op) {
  State* st = state_of(s);
  if (!st) return kZStreamError;
  mz_stream& m = st->mz;
  m.next_in = s->next_in;
  m.avail_in = s->avail_in;
  m.next_out = s->next_out;
  m.avail_out = s->avail_out;
  uint32_t in_before = m.avail_in, out_before = m.avail_out;
  int r = op(m);
  s->total_in += in_before - m.avail_in;
  s->total_out += out_before - m.avail_out;
  s->next_in = m.next_in;
  s->avail_in = m.avail_in;
  s->next_out = m.next_out;
  s->avail_out = m.avail_out;
  s->adler = m.adler;
  s->data_type = m.data_type;
  s->msg = m.msg;
  return r;
}

int start(ZStream* s, const char* version, int size, bool deflate, int level, int window_bits) {
  if (!version || version[0] != '1') return kZVersionError;
  if (!s || size != int(sizeof(ZStream))) return kZStreamError;
  if (window_bits > 15 || window_bits < -15 || (window_bits > 0 && window_bits < 8)) return kZStreamError;  // gzip: +16
  auto* st = new State();
  st->deflate = deflate;
  int r = deflate ? mz_deflateInit2(&st->mz, level, MZ_DEFLATED, window_bits, 8, MZ_DEFAULT_STRATEGY)
                  : mz_inflateInit2(&st->mz, window_bits);
  if (r != MZ_OK) {
    delete st;
    return r;
  }
  s->state = st;
  s->total_in = s->total_out = 0;
  s->msg = nullptr;
  s->adler = st->mz.adler;
  return 0;
}

int AA_SYSV bi_inflateInit_(ZStream* s, const char* version, int size) {
  return start(s, version, size, false, 0, MZ_DEFAULT_WINDOW_BITS);
}
int AA_SYSV bi_inflateInit2_(ZStream* s, int window_bits, const char* version, int size) {
  return start(s, version, size, false, 0, window_bits);
}
int AA_SYSV bi_deflateInit_(ZStream* s, int level, const char* version, int size) {
  return start(s, version, size, true, level, MZ_DEFAULT_WINDOW_BITS);
}
int AA_SYSV bi_deflateInit2_(ZStream* s, int level, int method, int window_bits, int mem_level, int strategy,
                             const char* version, int size) {
  if (method != MZ_DEFLATED || mem_level < 1 || mem_level > 9) return kZStreamError;
  (void)strategy;
  return start(s, version, size, true, level, window_bits);
}
int AA_SYSV bi_inflate(ZStream* s, int flush) {
  State* st = state_of(s);
  if (!st || st->deflate) return kZStreamError;
  return step(s, [&](mz_stream& m) { return mz_inflate(&m, flush); });
}
int AA_SYSV bi_deflate(ZStream* s, int flush) {
  State* st = state_of(s);
  if (!st || !st->deflate) return kZStreamError;
  return step(s, [&](mz_stream& m) { return mz_deflate(&m, flush); });
}
int end(ZStream* s, bool deflate) {
  State* st = state_of(s);
  if (!st || st->deflate != deflate) return kZStreamError;
  int r = deflate ? mz_deflateEnd(&st->mz) : mz_inflateEnd(&st->mz);
  delete st;
  s->state = nullptr;
  return r;
}
int AA_SYSV bi_inflateEnd(ZStream* s) { return end(s, false); }
int AA_SYSV bi_deflateEnd(ZStream* s) { return end(s, true); }
int AA_SYSV bi_inflateReset(ZStream* s) {
  State* st = state_of(s);
  if (!st || st->deflate) return kZStreamError;
  s->total_in = s->total_out = 0;
  return mz_inflateReset(&st->mz);
}
int AA_SYSV bi_deflateReset(ZStream* s) {
  State* st = state_of(s);
  if (!st || !st->deflate) return kZStreamError;
  s->total_in = s->total_out = 0;
  return mz_deflateReset(&st->mz);
}
uint64_t AA_SYSV bi_deflateBound(ZStream* s, uint64_t len) {
  State* st = state_of(s);
  // zlib's bound when the stream is not initialised: the stored-block worst case.
  if (!st) return len + (len >> 12) + (len >> 14) + (len >> 25) + 13 + 6;
  return mz_deflateBound(&st->mz, mz_ulong(len));
}

uint64_t AA_SYSV bi_crc32(uint64_t crc, const uint8_t* buf, uint32_t len) {
  return buf ? mz_crc32(mz_ulong(crc), buf, len) : 0;
}
uint64_t AA_SYSV bi_adler32(uint64_t adler, const uint8_t* buf, uint32_t len) {
  return buf ? mz_adler32(mz_ulong(adler), buf, len) : 1;
}

// crc32_combine (zlib's crc32.c): the CRC of two blocks from their CRCs and the second's length,
// by GF(2) matrix powers of the shift-by-one-zero-bit operator.
uint32_t gf2_times(const uint32_t* mat, uint32_t vec) {
  uint32_t sum = 0;
  for (int i = 0; vec; vec >>= 1, ++i) {
    if (vec & 1) sum ^= mat[i];
  }
  return sum;
}
void gf2_square(uint32_t* square, const uint32_t* mat) {
  for (int n = 0; n < 32; ++n) square[n] = gf2_times(mat, mat[n]);
}
uint64_t AA_SYSV bi_crc32_combine(uint64_t crc1, uint64_t crc2, int64_t len2) {
  if (len2 <= 0) return crc1;
  uint32_t even[32], odd[32];
  odd[0] = 0xedb88320u;  // the CRC-32 polynomial
  uint32_t row = 1;
  for (int n = 1; n < 32; ++n) {
    odd[n] = row;
    row <<= 1;
  }
  gf2_square(even, odd);  // two zero bits
  gf2_square(odd, even);  // four zero bits
  uint32_t c1 = uint32_t(crc1);
  do {
    gf2_square(even, odd);
    if (len2 & 1) c1 = gf2_times(even, c1);
    len2 >>= 1;
    if (len2 == 0) break;
    gf2_square(odd, even);
    if (len2 & 1) c1 = gf2_times(odd, c1);
    len2 >>= 1;
  } while (len2 != 0);
  return c1 ^ uint32_t(crc2);
}

const char* AA_SYSV bi_zlibVersion() { return "1.3.1"; }

// compress, compress2, compressBound, uncompress (zlib's compress.c and uncompr.c): one call, a
// zlib stream; uLong is 64 bits on LP64. compressBound is zlib 1.3.1's formula.
uint64_t AA_SYSV bi_compressBound(uint64_t len) { return len + (len >> 12) + (len >> 14) + (len >> 25) + 13; }
int AA_SYSV bi_compress2(uint8_t* dest, uint64_t* dest_len, const uint8_t* source, uint64_t source_len, int level) {
  mz_ulong n = mz_ulong(*dest_len);
  int r = mz_compress2(dest, &n, source, mz_ulong(source_len), level);
  *dest_len = n;
  return r;
}
int AA_SYSV bi_compress(uint8_t* dest, uint64_t* dest_len, const uint8_t* source, uint64_t source_len) {
  return bi_compress2(dest, dest_len, source, source_len, MZ_DEFAULT_COMPRESSION);
}
int AA_SYSV bi_uncompress(uint8_t* dest, uint64_t* dest_len, const uint8_t* source, uint64_t source_len) {
  mz_ulong n = mz_ulong(*dest_len);
  int r = mz_uncompress(dest, &n, source, mz_ulong(source_len));
  *dest_len = n;
  return r;
}

}  // namespace

void add_zlib(Table& t) {
  t["inflateInit_"] = addr(&bi_inflateInit_);
  t["inflateInit2_"] = addr(&bi_inflateInit2_);
  t["deflateInit_"] = addr(&bi_deflateInit_);
  t["deflateInit2_"] = addr(&bi_deflateInit2_);
  t["inflate"] = addr(&bi_inflate);
  t["deflate"] = addr(&bi_deflate);
  t["inflateEnd"] = addr(&bi_inflateEnd);
  t["deflateEnd"] = addr(&bi_deflateEnd);
  t["inflateReset"] = addr(&bi_inflateReset);
  t["deflateReset"] = addr(&bi_deflateReset);
  t["deflateBound"] = addr(&bi_deflateBound);
  t["crc32"] = addr(&bi_crc32);
  t["adler32"] = addr(&bi_adler32);
  t["crc32_combine"] = addr(&bi_crc32_combine);
  t["zlibVersion"] = addr(&bi_zlibVersion);
  t["compressBound"] = addr(&bi_compressBound);
  t["compress2"] = addr(&bi_compress2);
  t["compress"] = addr(&bi_compress);
  t["uncompress"] = addr(&bi_uncompress);
}

}  // namespace aa::bionic
