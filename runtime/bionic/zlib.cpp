// libz.so (zlib 1.3.2.1 on Android 17, /system/lib64): the streams of zlib_stream.h behind Linux's
// z_stream (LP64: uLong is 8 bytes), the one-call functions, the checks. The gz* functions are in
// gzfile.cpp. Not here: inflateBack, inflateSync, inflatePrime, inflateMark, inflateCopy,
// deflatePrime, deflateCopy, deflatePending, deflateTune, the gzip headers of deflateSetHeader and
// inflateGetHeader; the caller's allocators (zalloc, zfree) are not called.
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>

#include "internal.h"
#include "miniz.h"
#include "zlib_stream.h"

namespace aa::bionic {

namespace {

using zlib::kOk, zlib::kStreamError, zlib::kVersionError, zlib::kBufError, zlib::kStreamEnd, zlib::kDataError, zlib::kNeedDict;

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

// One of the two.
struct State {
  std::unique_ptr<zlib::Inflate> inflate;
  std::unique_ptr<zlib::Deflate> deflate;
};
zlib::Inflate* inflate_of(ZStream* s) { return s && s->state ? static_cast<State*>(s->state)->inflate.get() : nullptr; }
zlib::Deflate* deflate_of(ZStream* s) { return s && s->state ? static_cast<State*>(s->state)->deflate.get() : nullptr; }

const char* error_name(int e) {  // zlib's z_errmsg
  switch (e) {
    case 2: return "need dictionary";
    case 1: return "stream end";
    case 0: return "";
    case -1: return "file error";
    case -2: return "stream error";
    case -3: return "data error";
    case -4: return "insufficient memory";
    case -5: return "buffer error";
    case -6: return "incompatible version";
    default: return "";
  }
}

// Runs `op` on the caller's buffers, then gives the progress back.
template <typename Coder, typename Op>
int step(ZStream* s, Coder* coder, Op op) {
  if (!coder) return kStreamError;
  zlib::Io io{s->next_in, s->avail_in, s->next_out, s->avail_out};
  const int r = op(io);
  s->total_in += s->avail_in - io.in_size;
  s->total_out += s->avail_out - io.out_size;
  s->next_in = io.in, s->avail_in = uint32_t(io.in_size);
  s->next_out = io.out, s->avail_out = uint32_t(io.out_size);
  if (!coder->raw()) s->adler = coder->check();
  return r;
}

void restart(ZStream* s, uint32_t check, bool raw) {
  s->total_in = s->total_out = 0;
  s->msg = nullptr;
  if (!raw) s->adler = check;
}

int version_error(const char* version, int size) {
  return !version || version[0] != '1' || size != int(sizeof(ZStream)) ? kVersionError : kOk;
}

int AA_SYSV bi_inflateInit2_(ZStream* s, int window_bits, const char* version, int size) {
  if (int r = version_error(version, size)) return r;
  if (!s) return kStreamError;
  s->state = nullptr;
  auto coder = std::make_unique<zlib::Inflate>();
  if (!coder->reset(window_bits)) return kStreamError;
  restart(s, coder->check(), coder->raw());
  s->state = new State{std::move(coder), nullptr};
  return kOk;
}
int AA_SYSV bi_inflateInit_(ZStream* s, const char* version, int size) { return bi_inflateInit2_(s, 15, version, size); }
int AA_SYSV bi_deflateInit2_(ZStream* s, int level, int method, int window_bits, int mem_level, int strategy,
                             const char* version, int size) {
  if (int r = version_error(version, size)) return r;
  if (!s || method != 8 /* Z_DEFLATED */ || mem_level < 1 || mem_level > 9) return kStreamError;
  s->state = nullptr;
  auto coder = std::make_unique<zlib::Deflate>();
  if (!coder->reset(window_bits, level, strategy)) return kStreamError;
  restart(s, coder->check(), coder->raw());
  s->state = new State{nullptr, std::move(coder)};
  return kOk;
}
int AA_SYSV bi_deflateInit_(ZStream* s, int level, const char* version, int size) {
  return bi_deflateInit2_(s, level, 8, 15, 8, 0, version, size);
}
int AA_SYSV bi_inflate(ZStream* s, int flush) {
  zlib::Inflate* coder = inflate_of(s);
  const int r = step(s, coder, [&](zlib::Io& io) { return coder->run(io, flush); });
  if (r == kDataError) s->msg = coder->message();
  return r;
}
int AA_SYSV bi_deflate(ZStream* s, int flush) {
  zlib::Deflate* coder = deflate_of(s);
  const int r = step(s, coder, [&](zlib::Io& io) { return coder->run(io, flush); });
  if (coder && r < 0) s->msg = error_name(r);
  return r;
}
int AA_SYSV bi_inflateEnd(ZStream* s) {
  if (!inflate_of(s)) return kStreamError;
  delete static_cast<State*>(s->state);
  s->state = nullptr;
  return kOk;
}
int AA_SYSV bi_deflateEnd(ZStream* s) {
  zlib::Deflate* coder = deflate_of(s);
  if (!coder) return kStreamError;
  const bool dropped = coder->unfinished();
  delete static_cast<State*>(s->state);
  s->state = nullptr;
  return dropped ? kDataError : kOk;
}
int AA_SYSV bi_inflateReset(ZStream* s) {
  zlib::Inflate* coder = inflate_of(s);
  if (!coder) return kStreamError;
  coder->reset();
  restart(s, coder->check(), coder->raw());
  return kOk;
}
int AA_SYSV bi_inflateReset2(ZStream* s, int window_bits) {
  zlib::Inflate* coder = inflate_of(s);
  if (!coder || !coder->reset(window_bits)) return kStreamError;
  restart(s, coder->check(), coder->raw());
  return kOk;
}
int AA_SYSV bi_deflateReset(ZStream* s) {
  zlib::Deflate* coder = deflate_of(s);
  if (!coder) return kStreamError;
  coder->reset();
  restart(s, coder->check(), coder->raw());
  return kOk;
}
int AA_SYSV bi_inflateSetDictionary(ZStream* s, const uint8_t* data, uint32_t size) {
  zlib::Inflate* coder = inflate_of(s);
  return coder ? coder->set_dictionary(data, size) : kStreamError;
}
int AA_SYSV bi_deflateSetDictionary(ZStream* s, const uint8_t* data, uint32_t size) {
  zlib::Deflate* coder = deflate_of(s);
  const int r = coder ? coder->set_dictionary(data, size) : kStreamError;
  if (r == kOk && !coder->raw()) s->adler = coder->dictionary_check();
  return r;
}
int AA_SYSV bi_deflateParams(ZStream* s, int level, int strategy) {
  zlib::Deflate* coder = deflate_of(s);
  return step(s, coder, [&](zlib::Io& io) { return coder->params(io, level, strategy); });
}
uint64_t AA_SYSV bi_deflateBound(ZStream* s, uint64_t size) {
  zlib::Deflate* coder = deflate_of(s);
  return coder ? coder->bound(size) : zlib::Deflate().bound(size);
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

const char* AA_SYSV bi_zlibVersion() { return "1.3.2.1-motley"; }

uint64_t AA_SYSV bi_crc32_z(uint64_t crc, const uint8_t* buf, size_t len) { return buf ? mz_crc32(mz_ulong(crc), buf, len) : 0; }
uint64_t AA_SYSV bi_adler32_z(uint64_t adler, const uint8_t* buf, size_t len) {
  return buf ? mz_adler32(mz_ulong(adler), buf, len) : 1;
}
const uint32_t* AA_SYSV bi_get_crc_table() {
  static const auto table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  return table.data();
}
const char* AA_SYSV bi_zError(int e) { return error_name(e); }

// compress, compress2, compressBound, uncompress, uncompress2 (zlib's compress.c and uncompr.c): one
// call, a zlib stream; uLong is 64 bits on LP64. compressBound is Android 17's formula (0.8 % more
// than zlib's).
uint64_t AA_SYSV bi_compressBound(uint64_t len) {
  uint64_t bound = len + (len >> 12) + (len >> 14) + (len >> 25) + 13;
  bound += bound >> 7;
  return bound < len ? UINT64_MAX : bound;
}
int AA_SYSV bi_compress2(uint8_t* dest, uint64_t* dest_len, const uint8_t* source, uint64_t source_len, int level) {
  if ((source_len && !source) || !dest_len || (*dest_len && !dest)) return kStreamError;
  zlib::Deflate coder;
  if (!coder.reset(15, level, 0)) return kStreamError;
  zlib::Io io{source, size_t(source_len), dest, size_t(*dest_len)};
  const int r = coder.run(io, zlib::kFinish);
  *dest_len -= io.out_size;
  return r == kStreamEnd ? kOk : r == kOk ? kBufError : r;
}
int AA_SYSV bi_compress(uint8_t* dest, uint64_t* dest_len, const uint8_t* source, uint64_t source_len) {
  return bi_compress2(dest, dest_len, source, source_len, -1);
}
// *source_len: what was read. A stream that wants more output, or more input than there is, fails
// as zlib says: Z_BUF_ERROR, Z_DATA_ERROR.
int AA_SYSV bi_uncompress2(uint8_t* dest, uint64_t* dest_len, const uint8_t* source, uint64_t* source_len) {
  if (!source_len || (*source_len && !source) || !dest_len || (*dest_len && !dest)) return kStreamError;
  zlib::Inflate coder;
  coder.reset(15);
  uint8_t none;
  zlib::Io io{source, size_t(*source_len), *dest_len ? dest : &none, size_t(*dest_len)};
  const int r = coder.run(io, zlib::kNoFlush);
  *source_len -= io.in_size;
  *dest_len -= io.out_size;
  if (r == kStreamEnd) return kOk;
  if (r == kNeedDict) return kDataError;
  return r == kOk || r == kBufError ? (io.in_size ? kBufError : kDataError) : r;
}
int AA_SYSV bi_uncompress(uint8_t* dest, uint64_t* dest_len, const uint8_t* source, uint64_t source_len) {
  return bi_uncompress2(dest, dest_len, source, &source_len);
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
  t["inflateReset2"] = addr(&bi_inflateReset2);
  t["inflateSetDictionary"] = addr(&bi_inflateSetDictionary);
  t["deflateSetDictionary"] = addr(&bi_deflateSetDictionary);
  t["deflateParams"] = addr(&bi_deflateParams);
  t["crc32"] = addr(&bi_crc32);
  t["crc32_z"] = addr(&bi_crc32_z);
  t["adler32_z"] = addr(&bi_adler32_z);
  t["get_crc_table"] = addr(&bi_get_crc_table);
  t["zError"] = addr(&bi_zError);
  t["adler32"] = addr(&bi_adler32);
  t["crc32_combine"] = addr(&bi_crc32_combine);
  t["zlibVersion"] = addr(&bi_zlibVersion);
  t["compressBound"] = addr(&bi_compressBound);
  t["compress2"] = addr(&bi_compress2);
  t["compress"] = addr(&bi_compress);
  t["uncompress"] = addr(&bi_uncompress);
  t["uncompress2"] = addr(&bi_uncompress2);
}

}  // namespace aa::bionic
