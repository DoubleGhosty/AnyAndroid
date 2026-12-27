// libz.so (zlib 1.3.2.1 on Android 17, /system/lib64): the streams of zlib_stream.h behind Linux's
// z_stream (LP64: uLong is 8 bytes), the one-call functions, the checks. The gz* functions are in
// gzfile.cpp. The caller's allocators (zalloc, zfree) are not called; inflatePrime takes bits for a raw
// stream only, before or between its data; inflateMark never says that a copy or a match is unfinished,
// and inflateCodesUsed says 0 (tinfl has no such table). Not here: deflateUsed, which the NDK does not
// offer (libz.map.txt); tdefl does not say how much of its last byte counts.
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

// One of the three.
struct State {
  std::unique_ptr<zlib::Inflate> inflate;
  std::unique_ptr<zlib::Deflate> deflate;
  std::unique_ptr<zlib::InflateBack> back = nullptr;
};
zlib::Inflate* inflate_of(ZStream* s) { return s && s->state ? static_cast<State*>(s->state)->inflate.get() : nullptr; }
zlib::Deflate* deflate_of(ZStream* s) { return s && s->state ? static_cast<State*>(s->state)->deflate.get() : nullptr; }

const char* const kErrors[10] = {  // z_errmsg: from Z_NEED_DICT (2) down
    "need dictionary", "stream end",          "",             "file error",           "stream error",
    "data error",      "insufficient memory", "buffer error", "incompatible version", ""};
const char* error_name(int e) { return kErrors[e < -6 || e > 2 ? 9 : 2 - e]; }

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
  const uint64_t bound = coder ? coder->bound(size) : zlib::Deflate().bound(size);
  return bound < size ? UINT64_MAX : bound;
}

// The rest of a stream's life: copies, dictionaries read back, bits, gzip headers, damaged data.
int AA_SYSV bi_inflateCopy(ZStream* to, ZStream* from) {
  zlib::Inflate* coder = inflate_of(from);
  if (!coder || !to) return kStreamError;
  auto copy = std::make_unique<zlib::Inflate>(*coder);
  *to = *from;
  to->state = new State{std::move(copy), nullptr};
  return kOk;
}
int AA_SYSV bi_deflateCopy(ZStream* to, ZStream* from) {
  zlib::Deflate* coder = deflate_of(from);
  if (!coder || !to) return kStreamError;
  auto copy = coder->clone();
  *to = *from;
  to->state = new State{nullptr, std::move(copy)};
  return kOk;
}
int AA_SYSV bi_inflateGetDictionary(ZStream* s, uint8_t* to, uint32_t* size) {
  zlib::Inflate* coder = inflate_of(s);
  if (!coder) return kStreamError;
  const size_t n = coder->dictionary(to);
  if (size) *size = uint32_t(n);
  return kOk;
}
int AA_SYSV bi_deflateGetDictionary(ZStream* s, uint8_t* to, uint32_t* size) {
  zlib::Deflate* coder = deflate_of(s);
  if (!coder) return kStreamError;
  const size_t n = coder->dictionary(to);
  if (size) *size = uint32_t(n);
  return kOk;
}
int AA_SYSV bi_inflateResetKeep(ZStream* s) {
  zlib::Inflate* coder = inflate_of(s);
  if (!coder) return kStreamError;
  coder->reset(true);
  restart(s, coder->check(), coder->raw());
  return kOk;
}
int AA_SYSV bi_inflateSync(ZStream* s) {
  zlib::Inflate* coder = inflate_of(s);
  if (!coder) return kStreamError;
  zlib::Io io{s->next_in, s->avail_in, nullptr, 0};
  const int r = coder->sync(io);
  s->total_in += s->avail_in - io.in_size;
  s->next_in = io.in, s->avail_in = uint32_t(io.in_size);
  if (r == kOk) s->msg = nullptr;
  return r;
}
int AA_SYSV bi_inflateSyncPoint(ZStream* s) {
  zlib::Inflate* coder = inflate_of(s);
  return coder ? coder->at_sync_point() : kStreamError;
}
int AA_SYSV bi_inflatePrime(ZStream* s, int bits, int value) {
  zlib::Inflate* coder = inflate_of(s);
  return coder ? coder->prime(bits, value) : kStreamError;
}
int AA_SYSV bi_inflateValidate(ZStream* s, int check) {
  zlib::Inflate* coder = inflate_of(s);
  if (!coder) return kStreamError;
  coder->validate(check != 0);
  return kOk;
}
// Data that reaches back too far is refused, whatever is asked (as Android's build).
int AA_SYSV bi_inflateUndermine(ZStream* s, int) { return inflate_of(s) ? kDataError : kStreamError; }
int64_t AA_SYSV bi_inflateMark(ZStream*) { return -65536; }  // between two codes, or no stream
uint64_t AA_SYSV bi_inflateCodesUsed(ZStream* s) { return inflate_of(s) ? 0 : UINT64_MAX; }
int AA_SYSV bi_inflateGetHeader(ZStream* s, zlib::GzHeader* header) {
  zlib::Inflate* coder = inflate_of(s);
  return coder && coder->set_header(header) ? kOk : kStreamError;
}
int AA_SYSV bi_deflateSetHeader(ZStream* s, const zlib::GzHeader* header) {
  zlib::Deflate* coder = deflate_of(s);
  return coder && coder->set_header(header) ? kOk : kStreamError;
}
int AA_SYSV bi_deflatePending(ZStream* s, uint32_t* bytes, int* bits) {
  zlib::Deflate* coder = deflate_of(s);
  if (!coder) return kStreamError;
  const auto [waiting, more] = coder->waiting();
  if (bits) *bits = more;
  if (bytes) *bytes = waiting > UINT32_MAX ? UINT32_MAX : uint32_t(waiting);
  return bytes && waiting > UINT32_MAX ? kBufError : kOk;
}
int AA_SYSV bi_deflatePrime(ZStream* s, int bits, int value) {
  zlib::Deflate* coder = deflate_of(s);
  return coder ? coder->prime(bits, value) : kStreamError;
}
int AA_SYSV bi_deflateTune(ZStream* s, int, int, int, int max_chain) {
  zlib::Deflate* coder = deflate_of(s);
  if (!coder) return kStreamError;
  coder->tune(max_chain);
  return kOk;
}

using InFunc = uint32_t(AA_SYSV*)(void*, const uint8_t**);
using OutFunc = int(AA_SYSV*)(void*, uint8_t*, uint32_t);
zlib::InflateBack* back_of(ZStream* s) { return s && s->state ? static_cast<State*>(s->state)->back.get() : nullptr; }
int AA_SYSV bi_inflateBackInit_(ZStream* s, int window_bits, uint8_t* window, const char* version, int size) {
  if (int r = version_error(version, size)) return r;
  if (!s || !window || window_bits < 8 || window_bits > 15) return kStreamError;
  s->msg = nullptr;
  s->state = new State{nullptr, nullptr, std::make_unique<zlib::InflateBack>(window_bits, window)};
  return kOk;
}
int AA_SYSV bi_inflateBack(ZStream* s, InFunc in, void* in_context, OutFunc out, void* out_context) {
  zlib::InflateBack* coder = back_of(s);
  if (!coder) return kStreamError;
  s->msg = nullptr;
  zlib::Io io{s->next_in, s->next_in ? s->avail_in : 0, nullptr, 0};
  const int r = coder->run(
      io, [&](const uint8_t** next) { return size_t(in(in_context, next)); },
      [&](uint8_t* data, size_t n) { return out(out_context, data, uint32_t(n)); });
  s->next_in = io.in, s->avail_in = uint32_t(io.in_size);
  if (r == kDataError) s->msg = "invalid block data";
  return r;
}
int AA_SYSV bi_inflateBackEnd(ZStream* s) {
  if (!back_of(s)) return kStreamError;
  delete static_cast<State*>(s->state);
  s->state = nullptr;
  return kOk;
}

uint64_t AA_SYSV bi_crc32(uint64_t crc, const uint8_t* buf, uint32_t len) {
  return buf ? mz_crc32(mz_ulong(crc), buf, len) : 0;
}
uint64_t AA_SYSV bi_adler32(uint64_t adler, const uint8_t* buf, uint32_t len) {
  return buf ? mz_adler32(mz_ulong(adler), buf, len) : 1;
}

// crc32_combine (zlib's crc32.c): the CRC of two blocks from their CRCs and the second's length. Bits are
// the coefficients of a polynomial over GF(2), the first one the highest bit; the first CRC goes through
// the second block's length by a product with x^(8 len2) modulo the CRC's polynomial, which
// crc32_combine_gen computes and crc32_combine_op applies.
uint32_t times_modulo(uint32_t a, uint32_t b) {
  uint32_t product = 0;
  for (; a; a <<= 1) {
    if (a & 0x80000000u) product ^= b;
    b = b & 1 ? (b >> 1) ^ 0xedb88320u : b >> 1;
  }
  return product;
}
uint64_t AA_SYSV bi_crc32_combine_gen(int64_t len2) {
  if (len2 < 0) return 0;
  uint32_t power = 0x80000000u, square = 0x00800000u;  // 1, then x^8 squared at each turn
  for (uint64_t n = uint64_t(len2); n; n >>= 1) {
    if (n & 1) power = times_modulo(square, power);
    square = times_modulo(square, square);
  }
  return power;
}
uint64_t AA_SYSV bi_crc32_combine_op(uint64_t crc1, uint64_t crc2, uint64_t op) {
  return op ? times_modulo(uint32_t(op), uint32_t(crc1)) ^ uint32_t(crc2) : 0;
}
uint64_t AA_SYSV bi_crc32_combine(uint64_t crc1, uint64_t crc2, int64_t len2) {
  return bi_crc32_combine_op(crc1, crc2, bi_crc32_combine_gen(len2));
}
// adler32_combine (adler32.c): both sums modulo 65521, the second one counting the first block's sum
// once by byte of the second block.
uint64_t AA_SYSV bi_adler32_combine(uint64_t adler1, uint64_t adler2, int64_t len2) {
  if (len2 < 0) return 0xffffffffu;
  constexpr uint64_t kBase = 65521;
  const uint64_t n = uint64_t(len2) % kBase, a1 = adler1 & 0xffff, a2 = adler2 & 0xffff;
  const uint64_t low = (a1 + a2 + kBase - 1) % kBase;
  const uint64_t high = (n * a1 + (adler1 >> 16 & 0xffff) + (adler2 >> 16 & 0xffff) + kBase - n) % kBase;
  return high << 16 | low;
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
// uInt of 4 bytes; uLong, pointers and offsets of 8.
uint64_t AA_SYSV bi_zlibCompileFlags() { return 1 | 2 << 2 | 2 << 4 | 2 << 6; }
const char kDeflateCopyright[] = " deflate 1.3.2.1 Copyright 1995-2026 Jean-loup Gailly and Mark Adler ";
const char kInflateCopyright[] = " inflate 1.3.2.1 Copyright 1995-2026 Mark Adler ";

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
  // size_t, uLong and both z_off_t are 64 bits.
  t["compressBound_z"] = addr(&bi_compressBound);
  t["compress2_z"] = addr(&bi_compress2);
  t["compress_z"] = addr(&bi_compress);
  t["uncompress_z"] = addr(&bi_uncompress);
  t["uncompress2_z"] = addr(&bi_uncompress2);
  t["deflateBound_z"] = addr(&bi_deflateBound);
  t["crc32_combine64"] = addr(&bi_crc32_combine);
  t["crc32_combine_gen"] = t["crc32_combine_gen64"] = addr(&bi_crc32_combine_gen);
  t["crc32_combine_op"] = addr(&bi_crc32_combine_op);
  t["adler32_combine"] = t["adler32_combine64"] = addr(&bi_adler32_combine);
  t["inflateCopy"] = addr(&bi_inflateCopy);
  t["deflateCopy"] = addr(&bi_deflateCopy);
  t["inflateGetDictionary"] = addr(&bi_inflateGetDictionary);
  t["deflateGetDictionary"] = addr(&bi_deflateGetDictionary);
  t["inflateResetKeep"] = addr(&bi_inflateResetKeep);
  t["deflateResetKeep"] = addr(&bi_deflateReset);
  t["inflateSync"] = addr(&bi_inflateSync);
  t["inflateSyncPoint"] = addr(&bi_inflateSyncPoint);
  t["inflatePrime"] = addr(&bi_inflatePrime);
  t["inflateValidate"] = addr(&bi_inflateValidate);
  t["inflateUndermine"] = addr(&bi_inflateUndermine);
  t["inflateMark"] = addr(&bi_inflateMark);
  t["inflateCodesUsed"] = addr(&bi_inflateCodesUsed);
  t["inflateGetHeader"] = addr(&bi_inflateGetHeader);
  t["deflateSetHeader"] = addr(&bi_deflateSetHeader);
  t["deflatePending"] = addr(&bi_deflatePending);
  t["deflatePrime"] = addr(&bi_deflatePrime);
  t["deflateTune"] = addr(&bi_deflateTune);
  t["inflateBackInit_"] = addr(&bi_inflateBackInit_);
  t["inflateBack"] = addr(&bi_inflateBack);
  t["inflateBackEnd"] = addr(&bi_inflateBackEnd);
  t["zlibCompileFlags"] = addr(&bi_zlibCompileFlags);
  t["z_errmsg"] = const_cast<const char**>(kErrors);
  t["deflate_copyright"] = const_cast<char*>(kDeflateCopyright);
  t["inflate_copyright"] = const_cast<char*>(kInflateCopyright);
}

}  // namespace aa::bionic
