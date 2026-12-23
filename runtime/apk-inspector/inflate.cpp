#include "apk-inspector/inflate.h"

#include <cstring>
#include <string>

#include "common/bytes.h"

// Canonical-Huffman inflater with strict validation. Structure follows RFC 1951 section 3.2;
// codes of up to kFastBits bits are decoded through a lookup table, longer ones bit by bit.
namespace aa::apk {

namespace {

constexpr int kMaxBits = 15;
constexpr int kMaxLitLen = 288;
constexpr int kMaxDist = 30;

constexpr uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                   2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr uint16_t kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                    193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
constexpr uint8_t kCodeLenOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

struct Huffman {
  uint16_t count[kMaxBits + 1] = {};
  uint16_t symbol[kMaxLitLen] = {};
};

// Builds a canonical code from code lengths. Returns 0 for a complete code,
// > 0 for an incomplete one and < 0 for an over-subscribed one.
int build(Huffman& h, const uint8_t* lengths, int n) {
  for (auto& c : h.count) c = 0;
  for (int s = 0; s < n; ++s) h.count[lengths[s]]++;
  if (h.count[0] == n) return 0;  // no codes: complete but useless
  int left = 1;
  for (int len = 1; len <= kMaxBits; ++len) {
    left <<= 1;
    left -= h.count[len];
    if (left < 0) return left;
  }
  uint16_t offs[kMaxBits + 1];
  offs[1] = 0;
  for (int len = 1; len < kMaxBits; ++len) offs[len + 1] = uint16_t(offs[len] + h.count[len]);
  for (int s = 0; s < n; ++s) {
    if (lengths[s] != 0) h.symbol[offs[lengths[s]]++] = uint16_t(s);
  }
  return left;
}

// Lookup table for the codes of at most kFastBits bits, indexed by the next kFastBits bits of
// the stream (LSB first, as DEFLATE packs codes): symbol | (length << 12), 0 when the bits start
// a longer code or no code at all (then decode() walks the canonical code bit by bit, as before).
constexpr int kFastBits = 10;
struct FastTable {
  uint16_t entry[1u << kFastBits] = {};
};

void build_fast(FastTable& t, const Huffman& h) {
  for (auto& e : t.entry) e = 0;
  int code = 0, index = 0;
  for (int len = 1; len <= kFastBits; ++len) {
    for (int k = 0; k < h.count[len]; ++k, ++code, ++index) {
      int rev = 0;
      for (int b = 0; b < len; ++b) rev |= ((code >> (len - 1 - b)) & 1) << b;
      const uint16_t e = uint16_t(h.symbol[index] | (len << 12));
      for (int fill = rev; fill < (1 << kFastBits); fill += 1 << len) t.entry[fill] = e;
    }
    code <<= 1;
  }
}

class Inflater {
 public:
  Inflater(std::span<const uint8_t> in, size_t expected) : in_(in), expected_(expected), out_(expected) {}

  std::vector<uint8_t> run() {
    bool last = false;
    while (!last) {
      last = bits(1) != 0;
      switch (bits(2)) {
        case 0: stored(); break;
        case 1: fixed(); break;
        case 2: dynamic(); break;
        default: fail("type de bloc invalide");
      }
    }
    if (outpos_ != expected_) {
      fail("taille décompressée " + std::to_string(outpos_) + " au lieu de " + std::to_string(expected_));
    }
    return std::move(out_);
  }

 private:
  [[noreturn]] void fail(const std::string& what) { throw_format("deflate : " + what); }

  // Loads whole bytes while they fit: the buffer may then hold bytes beyond the current one,
  // which stored() gives back.
  void refill() {
    while (bitcnt_ <= 56 && pos_ < in_.size()) {
      bitbuf_ |= uint64_t(in_[pos_++]) << bitcnt_;
      bitcnt_ += 8;
    }
  }

  uint32_t bits(int need) {
    if (bitcnt_ < need) {
      refill();
      if (bitcnt_ < need) fail("flux tronqué");
    }
    const uint32_t val = uint32_t(bitbuf_ & ((uint64_t(1) << need) - 1));
    bitbuf_ >>= need;
    bitcnt_ -= need;
    return val;
  }

  void emit(uint8_t b) {
    if (outpos_ >= expected_) fail("données plus longues que la taille annoncée");
    out_[outpos_++] = b;
  }

  void stored() {
    // Discard the remaining bits of the current byte; whole bytes already buffered go back.
    pos_ -= size_t(bitcnt_ / 8);
    bitbuf_ = 0;
    bitcnt_ = 0;
    if (in_.size() - pos_ < 4) fail("en-tête de bloc stocké tronqué");
    uint16_t len = uint16_t(in_[pos_] | (in_[pos_ + 1] << 8));
    uint16_t nlen = uint16_t(in_[pos_ + 2] | (in_[pos_ + 3] << 8));
    pos_ += 4;
    if (len != uint16_t(~nlen)) fail("longueur de bloc stocké incohérente");
    if (in_.size() - pos_ < len) fail("bloc stocké tronqué");
    if (expected_ - outpos_ < len) fail("données plus longues que la taille annoncée");
    if (len) std::memcpy(out_.data() + outpos_, in_.data() + pos_, len);
    outpos_ += len;
    pos_ += len;
  }

  int decode(const Huffman& h, const FastTable& fast) {
    if (bitcnt_ < kFastBits) refill();
    if (bitcnt_ >= kFastBits) {
      const uint16_t e = fast.entry[bitbuf_ & ((1u << kFastBits) - 1)];
      if (e) {
        const int len = e >> 12;
        bitbuf_ >>= len;
        bitcnt_ -= len;
        return e & 0xFFF;
      }
    }
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= kMaxBits; ++len) {
      code |= int(bits(1));
      int count = h.count[len];
      if (code - count < first) return h.symbol[index + (code - first)];
      index += count;
      first += count;
      first <<= 1;
      code <<= 1;
    }
    fail("code de Huffman invalide");
  }

  // Bits already in the buffer, without a check: the fast loop of codes() made sure of them.
  uint32_t take(int n) {
    const uint32_t val = uint32_t(bitbuf_ & ((uint64_t(1) << n) - 1));
    bitbuf_ >>= n;
    bitcnt_ -= n;
    return val;
  }

  int fast_symbol(const Huffman& h, const FastTable& fast) {
    const uint16_t e = fast.entry[bitbuf_ & ((1u << kFastBits) - 1)];
    if (!e) return decode(h, fast);
    take(e >> 12);
    return e & 0xFFF;
  }

  void codes(const Huffman& lencode, const FastTable& lenfast, const Huffman& distcode, const FastTable& distfast) {
    uint8_t* const out = out_.data();
    for (;;) {
      // Fast loop (as zlib's inflate_fast): 8 input bytes and the longest match plus a word of
      // output are available, so one refill holds the 48 bits a length/distance pair can take
      // (15 + 5 + 15 + 13) and neither the input nor the output needs a check per symbol. Bits
      // above bitcnt_ are those of the next input bytes, as refill() would load them.
      while (in_.size() - pos_ >= 8 && expected_ - outpos_ >= 258 + 8) {
        if (bitcnt_ < 48) {
          uint64_t word;
          std::memcpy(&word, in_.data() + pos_, 8);
          bitbuf_ |= word << bitcnt_;
          pos_ += size_t((63 - bitcnt_) >> 3);
          bitcnt_ |= 56;
        }
        int sym = fast_symbol(lencode, lenfast);
        if (sym < 256) {
          out[outpos_++] = uint8_t(sym);
          continue;
        }
        if (sym == 256) return;
        sym -= 257;
        if (sym >= 29) fail("symbole de longueur invalide");
        const size_t len = kLenBase[sym] + take(kLenExtra[sym]);
        const int dsym = fast_symbol(distcode, distfast);
        if (dsym >= 30) fail("symbole de distance invalide");
        const size_t dist = kDistBase[dsym] + take(kDistExtra[dsym]);
        if (dist > outpos_) fail("distance hors de la fenêtre");
        uint8_t* to = out + outpos_;
        const uint8_t* from = to - dist;
        if (dist >= 8) {
          // Words: each one reads bytes written before it; up to 7 bytes past the match are
          // overwritten later (the output slack above).
          for (size_t i = 0; i < len; i += 8) std::memcpy(to + i, from + i, 8);
        } else {
          for (size_t i = 0; i < len; ++i) to[i] = from[i];  // overlapping: byte by byte
        }
        outpos_ += len;
      }
      // Near the end of the input or of the output: every step checked.
      int sym = decode(lencode, lenfast);
      if (sym < 256) {
        emit(uint8_t(sym));
      } else if (sym == 256) {
        return;
      } else {
        sym -= 257;
        if (sym >= 29) fail("symbole de longueur invalide");
        size_t len = kLenBase[sym] + bits(kLenExtra[sym]);
        int dsym = decode(distcode, distfast);
        if (dsym >= 30) fail("symbole de distance invalide");
        size_t dist = kDistBase[dsym] + bits(kDistExtra[dsym]);
        if (dist > outpos_) fail("distance hors de la fenêtre");
        if (expected_ - outpos_ < len) fail("données plus longues que la taille annoncée");
        uint8_t* to = out + outpos_;
        const uint8_t* from = to - dist;
        if (dist >= len) {
          std::memcpy(to, from, len);
        } else {
          for (size_t i = 0; i < len; ++i) to[i] = from[i];  // overlapping: byte by byte
        }
        outpos_ += len;
      }
    }
  }

  void fixed() {
    struct Tables {
      Huffman lit, dist;
      FastTable litfast, distfast;
    };
    static const Tables* tables = [] {
      auto* t = new Tables;
      uint8_t lengths[kMaxLitLen];
      int s = 0;
      for (; s < 144; ++s) lengths[s] = 8;
      for (; s < 256; ++s) lengths[s] = 9;
      for (; s < 280; ++s) lengths[s] = 7;
      for (; s < kMaxLitLen; ++s) lengths[s] = 8;
      build(t->lit, lengths, kMaxLitLen);
      for (s = 0; s < kMaxDist; ++s) lengths[s] = 5;
      build(t->dist, lengths, kMaxDist);
      build_fast(t->litfast, t->lit);
      build_fast(t->distfast, t->dist);
      return t;
    }();
    codes(tables->lit, tables->litfast, tables->dist, tables->distfast);
  }

  void dynamic() {
    int nlen = int(bits(5)) + 257;
    int ndist = int(bits(5)) + 1;
    int ncode = int(bits(4)) + 4;
    if (nlen > 286 || ndist > 30) fail("nombre de codes invalide");

    uint8_t lengths[kMaxLitLen + kMaxDist] = {};
    for (int i = 0; i < ncode; ++i) lengths[kCodeLenOrder[i]] = uint8_t(bits(3));
    Huffman lencode, distcode;
    if (build(lencode, lengths, 19) != 0) fail("code des longueurs incomplet");
    build_fast(lenfast_, lencode);

    int index = 0;
    while (index < nlen + ndist) {
      int sym = decode(lencode, lenfast_);
      if (sym < 16) {
        lengths[index++] = uint8_t(sym);
        continue;
      }
      uint8_t len = 0;
      int repeat;
      if (sym == 16) {
        if (index == 0) fail("répétition sans longueur précédente");
        len = lengths[index - 1];
        repeat = 3 + int(bits(2));
      } else if (sym == 17) {
        repeat = 3 + int(bits(3));
      } else {
        repeat = 11 + int(bits(7));
      }
      if (index + repeat > nlen + ndist) fail("trop de longueurs");
      while (repeat--) lengths[index++] = len;
    }
    if (lengths[256] == 0) fail("pas de code de fin de bloc");

    // Incomplete codes are only allowed when they contain a single code.
    int err = build(lencode, lengths, nlen);
    if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1)) fail("code littéral/longueur invalide");
    err = build(distcode, lengths + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1)) fail("code de distance invalide");
    build_fast(lenfast_, lencode);
    build_fast(distfast_, distcode);
    codes(lencode, lenfast_, distcode, distfast_);
  }

  std::span<const uint8_t> in_;
  size_t pos_ = 0;
  uint64_t bitbuf_ = 0;
  int bitcnt_ = 0;
  size_t expected_;
  std::vector<uint8_t> out_;
  size_t outpos_ = 0;
  FastTable lenfast_, distfast_;
};

}  // namespace

std::vector<uint8_t> inflate_raw(std::span<const uint8_t> input, size_t expected_size) {
  return Inflater(input, expected_size).run();
}

}  // namespace aa::apk
