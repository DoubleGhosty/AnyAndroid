// The frames of FLAC (media_flac.h), from RFC 9639: the sections named are its own.
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include "framework-bridge/media_flac.h"

namespace aa::bridge::media {

namespace {

uint32_t be16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }
uint32_t be24(const uint8_t* p) { return uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2]; }

// 9.1.8: x^8 + x^2 + x + 1, and 9.3: x^16 + x^15 + x^2 + 1, both from zero.
constexpr auto kCrc8 = [] {
  std::array<uint8_t, 256> t{};
  for (uint32_t i = 0; i < 256; ++i) {
    uint32_t c = i;
    for (int k = 0; k < 8; ++k) c = c & 0x80 ? c << 1 ^ 0x07 : c << 1;
    t[i] = uint8_t(c);
  }
  return t;
}();
constexpr auto kCrc16 = [] {
  std::array<uint16_t, 256> t{};
  for (uint32_t i = 0; i < 256; ++i) {
    uint32_t c = i << 8;
    for (int k = 0; k < 8; ++k) c = c & 0x8000 ? c << 1 ^ 0x8005 : c << 1;
    t[i] = uint16_t(c);
  }
  return t;
}();

// The bits of a frame, the most significant first. Past the end it gives zeros and says so.
class Bits {
 public:
  Bits(std::span<const uint8_t> data, size_t from) : data_(data), at_(from * 8) {}

  bool cut() const { return at_ > data_.size() * 8; }
  size_t position() const { return at_; }

  uint32_t get(uint32_t n) {  // up to 32
    if (n == 0) return 0;
    const uint32_t v = uint32_t(peek() >> (64 - n));
    at_ += n;
    return v;
  }
  int64_t get_signed(uint32_t n) {  // up to 33
    if (n == 0) return 0;
    const int64_t v = n > 32 ? int64_t(uint64_t(get(n - 32)) << 32 | get(32)) : int64_t(get(n));
    return v << (64 - n) >> (64 - n);
  }
  // The zeros before the next one bit, which goes too.
  uint32_t unary() {
    uint32_t zeros = 0;
    while (at_ < data_.size() * 8) {
      const uint64_t bits = peek();
      if (bits != 0) {
        const auto n = uint32_t(std::countl_zero(bits));
        at_ += n + 1;
        return zeros + n;
      }
      at_ += 56;
      zeros += 56;
    }
    at_ = data_.size() * 8 + 1;
    return 0;
  }

 private:
  // The next 57 bits at least, at the top.
  uint64_t peek() const {
    const size_t byte = at_ / 8;
    uint8_t b[8] = {};
    if (byte + 8 <= data_.size()) std::memcpy(b, data_.data() + byte, 8);
    else if (byte < data_.size()) std::memcpy(b, data_.data() + byte, data_.size() - byte);
    uint64_t v = 0;
    for (uint8_t x : b) v = v << 8 | x;
    return v << (at_ % 8);
  }

  std::span<const uint8_t> data_;
  size_t at_;
};

// 9.2.7: the residual of a subframe into out[order...].
FlacResult read_residual(Bits& bits, uint32_t block, uint32_t order, int64_t* out) {
  const uint32_t method = bits.get(2);
  if (method > 1) return FlacResult::kNoFrame;
  const uint32_t width = method == 0 ? 4 : 5, escape = method == 0 ? 15 : 31;
  const uint32_t partition_order = bits.get(4);
  const uint32_t partition = block >> partition_order;
  if (partition << partition_order != block || partition < order) return FlacResult::kNoFrame;
  uint32_t i = order;
  for (uint32_t p = 0; p < 1u << partition_order; ++p) {
    const uint32_t end = (p + 1) * partition;
    const uint32_t k = bits.get(width);
    if (k == escape) {
      const uint32_t n = bits.get(5);
      if (n == 0) {
        std::fill(out + i, out + end, 0);
        i = end;
      }
      for (; i < end && !bits.cut(); ++i) out[i] = bits.get_signed(n);
    } else {
      for (; i < end && !bits.cut(); ++i) {
        const uint64_t v = uint64_t(bits.unary()) << k | bits.get(k);
        // 9.2.7.3: a residual has 32 bits, and is not the lowest of them.
        if (v >= UINT32_MAX) return FlacResult::kNoFrame;
        out[i] = int64_t(v >> 1) ^ -int64_t(v & 1);
      }
    }
    if (bits.cut()) return FlacResult::kCut;
  }
  return FlacResult::kFrame;
}

// Predictions wrap as libFLAC's do, in 32 bits (33 for a side channel of 32-bit sound): those of a
// hostile frame cannot grow, and the check of the samples sees what they left.
int64_t in_bits(int64_t v, uint32_t bits) { return int64_t(uint64_t(v) << (64 - bits)) >> (64 - bits); }

// 9.2: a subframe of `width` bits a sample.
FlacResult read_subframe(Bits& bits, uint32_t block, uint32_t width, int64_t* out) {
  const uint32_t kept = width > 32 ? 33 : 32;
  if (bits.get(1) != 0) return bits.cut() ? FlacResult::kCut : FlacResult::kNoFrame;
  const uint32_t type = bits.get(6);
  uint32_t wasted = 0;
  if (bits.get(1)) {
    wasted = bits.unary() + 1;
    if (bits.cut()) return FlacResult::kCut;
    if (wasted >= width) return FlacResult::kNoFrame;
    width -= wasted;
  }
  if (type == 0) {
    std::fill(out, out + block, bits.get_signed(width));
  } else if (type == 1) {
    for (uint32_t i = 0; i < block && !bits.cut(); ++i) out[i] = bits.get_signed(width);
  } else if (type >= 8 && type <= 12) {
    // 9.2.5: the fixed predictors.
    const uint32_t order = type - 8;
    if (order >= block) return FlacResult::kNoFrame;
    for (uint32_t i = 0; i < order; ++i) out[i] = bits.get_signed(width);
    if (const FlacResult r = read_residual(bits, block, order, out); r != FlacResult::kFrame) return r;
    for (uint32_t i = order; i < block; ++i) {
      const int64_t* s = out + i;
      const int64_t p = order == 0 ? 0
                      : order == 1 ? s[-1]
                      : order == 2 ? 2 * s[-1] - s[-2]
                      : order == 3 ? 3 * s[-1] - 3 * s[-2] + s[-3]
                                   : 4 * s[-1] - 6 * s[-2] + 4 * s[-3] - s[-4];
      out[i] = in_bits(out[i] + p, kept);
    }
  } else if (type >= 32) {
    // 9.2.6: the linear predictor; 32 products of 33 and 15 bits stay within 53.
    const uint32_t order = type - 31;
    if (order >= block) return FlacResult::kNoFrame;
    for (uint32_t i = 0; i < order; ++i) out[i] = bits.get_signed(width);
    const uint32_t precision = bits.get(4) + 1;
    const int64_t shift = bits.get_signed(5);
    if (bits.cut()) return FlacResult::kCut;
    if (precision == 16 || shift < 0) return FlacResult::kNoFrame;
    int64_t coefficients[32] = {};
    for (uint32_t i = 0; i < order; ++i) coefficients[i] = bits.get_signed(precision);
    if (const FlacResult r = read_residual(bits, block, order, out); r != FlacResult::kFrame) return r;
    for (uint32_t i = order; i < block; ++i) {
      int64_t sum = 0;
      for (uint32_t j = 0; j < order; ++j) sum += coefficients[j] * out[i - 1 - j];
      out[i] = in_bits(out[i] + (sum >> shift), kept);
    }
  } else {
    return bits.cut() ? FlacResult::kCut : FlacResult::kNoFrame;
  }
  if (bits.cut()) return FlacResult::kCut;
  if (wasted != 0) {
    for (uint32_t i = 0; i < block; ++i) out[i] = in_bits(int64_t(uint64_t(out[i]) << wasted), kept);
  }
  return FlacResult::kFrame;
}

// 9.1.5: a number of up to 36 bits (a sample's) or 31 (a frame's), coded as UTF-8 codes characters.
bool read_coded_number(std::span<const uint8_t> data, bool of_sample, size_t& at, uint64_t& number, bool& cut) {
  if (at >= data.size()) return !(cut = true);
  const uint8_t head = data[at++];
  const int ones = std::countl_one(head);
  if (ones == 1 || ones > (of_sample ? 7 : 6)) return false;
  number = ones == 0 ? head : head & (0x7Fu >> ones);
  for (int i = 1; i < ones; ++i) {
    if (at >= data.size()) return !(cut = true);
    if ((data[at] & 0xC0) != 0x80) return false;
    number = number << 6 | (data[at++] & 0x3F);
  }
  return true;
}

}  // namespace

FlacInfo parse_flac_info(const uint8_t* b) {
  FlacInfo i;
  i.min_block = be16(b);
  i.max_block = be16(b + 2);
  i.min_frame = be24(b + 4);
  i.max_frame = be24(b + 7);
  i.sample_rate = be24(b + 10) >> 4;
  i.channels = (b[12] >> 1 & 7) + 1;
  i.bits = ((b[12] & 1u) << 4 | b[13] >> 4) + 1;
  i.total = uint64_t(b[13] & 15) << 32 | uint64_t(be16(b + 14)) << 16 | be16(b + 16);
  std::copy(b + 18, b + 34, i.md5.begin());
  return i;
}

bool flac_bits_allowed(uint32_t bits) { return bits == 8 || bits == 16 || bits == 24 || bits == 32; }

bool flac_frame_fits(const FlacFrame& frame, const FlacInfo& info) {
  return frame.block != 0 && frame.block <= info.max_block && frame.sample_rate == info.sample_rate && frame.channels == info.channels &&
         frame.bits == info.bits;
}

std::vector<uint8_t> flac_pcm(const FlacFrame& frame, bool as_float) {
  std::vector<uint8_t> out(size_t(frame.block) * frame.channels * (as_float ? 4 : 2));
  uint8_t* to = out.data();
  for (uint32_t i = 0; i < frame.block; ++i) {
    for (uint32_t c = 0; c < frame.channels; ++c) {
      const uint32_t v = uint32_t(frame.samples[size_t(frame.block) * c + i]) << (32 - frame.bits);
      if (as_float) {
        const float f = float(int32_t(v)) * 0x1p-31f;  // float_from_i32
        std::memcpy(to, &f, 4);
        to += 4;
      } else {
        *to++ = uint8_t(v >> 16);
        *to++ = uint8_t(v >> 24);
      }
    }
  }
  return out;
}

size_t next_flac_sync(std::span<const uint8_t> data, size_t from) {
  while (from < data.size()) {
    const void* found = std::memchr(data.data() + from, 0xFF, data.size() - from);
    if (!found) break;
    from = size_t(static_cast<const uint8_t*>(found) - data.data());
    if (from + 1 == data.size() || (data[from + 1] & 0xFE) == 0xF8) return from;
    ++from;
  }
  return data.size();
}

FlacResult decode_flac_frame(std::span<const uint8_t> data, const FlacInfo& info, FlacFrame& frame) {
  // 9.1: the header, read as read_frame_header_ does: what it has read of a wrong one is not looked
  // at again, but for a last byte that may start another.
  frame.channels = 0;
  frame.block = 0;
  frame.size = 0;
  const auto wrong = [&](size_t resume) {
    frame.resume = uint32_t(resume);
    return FlacResult::kNoFrame;
  };
  if (data.size() < 2) return FlacResult::kCutHeader;
  if (data[0] != 0xFF || (data[1] & 0xFE) != 0xF8) return wrong(1);
  for (size_t i = 2; i < 4; ++i) {
    if (i >= data.size()) return FlacResult::kCutHeader;
    if (data[i] == 0xFF) return wrong(i);
  }
  const uint32_t block_code = data[2] >> 4, rate_code = data[2] & 15, channel_code = data[3] >> 4, bits_code = data[3] >> 1 & 7;
  if (rate_code == 15) return wrong(4);
  // Blocks of varied sizes are numbered by their first sample; so are those of an old stream that
  // only STREAMINFO tells so.
  const bool variable = (data[1] & 1) || info.min_block != info.max_block;
  size_t at = 4;
  uint64_t number = 0;
  bool cut = false;
  if (!read_coded_number(data, variable, at, number, cut)) return cut ? FlacResult::kCutHeader : wrong(at - 1);
  if (data.size() < at + (block_code == 6 ? 1u : block_code == 7 ? 2u : 0u)) return FlacResult::kCutHeader;
  uint32_t block = block_code == 1 ? 192 : block_code < 6 ? 144u << block_code : block_code < 8 ? 0 : 1u << block_code;
  if (block_code == 6) block = data[at++] + 1u;
  if (block_code == 7) block = be16(&data[at]) + 1, at += 2;
  if (block > 65535) return wrong(at - 1);
  if (data.size() < at + (rate_code == 12 ? 1u : rate_code > 12 ? 2u : 0u) + 1) return FlacResult::kCutHeader;
  static constexpr uint32_t kRates[] = {0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000};
  frame.sample_rate = rate_code == 0 ? info.sample_rate : rate_code < 12 ? kRates[rate_code] : 0;
  if (rate_code == 12) frame.sample_rate = data[at++] * 1000u;
  if (rate_code > 12) frame.sample_rate = be16(&data[at]) * (rate_code == 14 ? 10 : 1), at += 2;
  uint8_t crc8 = 0;
  for (size_t i = 0; i < at; ++i) crc8 = kCrc8[crc8 ^ data[i]];
  if (crc8 != data[at++]) return wrong(at);
  static constexpr uint32_t kBits[] = {0, 8, 12, 0, 16, 20, 24, 32};
  frame.bits = bits_code == 0 ? info.bits : kBits[bits_code];
  // What is reserved, or left to a STREAMINFO that is not there.
  if (block_code == 0 || channel_code > 10 || (data[3] & 1) || frame.bits == 0 || (rate_code == 0 && info.sample_rate == 0)) return wrong(at);
  frame.block = block;
  frame.channels = channel_code < 8 ? channel_code + 1 : 2;
  // The frame's number in a stream of fixed blocks, whose last one alone is shorter.
  frame.first = variable ? number : number * (info.max_block != 0 ? info.max_block : block);

  // From here on, a frame that is none is looked for again right behind its sync code.
  frame.resume = 2;
  // 9.2: the subframes; a side channel has one bit more.
  Bits bits(data, at);
  std::vector<int64_t> samples;
  samples.reserve(size_t(block) * frame.channels);
  for (uint32_t c = 0; c < frame.channels; ++c) {
    samples.resize(size_t(block) * (c + 1));
    const bool side = channel_code == 9 ? c == 0 : channel_code >= 8 && c == 1;
    const FlacResult r = read_subframe(bits, block, frame.bits + side, &samples[size_t(block) * c]);
    if (r != FlacResult::kFrame) {
      frame.size = uint32_t(std::min(bits.position() / 8, data.size()));
      return r;
    }
  }
  // 9.3: zeros up to a whole byte, and the CRC-16 of all that is before it.
  const size_t end = (bits.position() + 7) / 8;
  frame.size = uint32_t(std::min(end + 2, data.size()));
  if (bits.get(uint32_t(end * 8 - bits.position())) != 0) return FlacResult::kNoFrame;
  if (data.size() < end + 2) return FlacResult::kCut;
  uint16_t crc16 = 0;
  for (size_t i = 0; i < end; ++i) crc16 = uint16_t(crc16 << 8 ^ kCrc16[(crc16 >> 8 ^ data[i]) & 0xFF]);
  if (crc16 != be16(&data[end])) return FlacResult::kNoFrame;

  // 4.2: the channels back from their difference, in the 32 bits of libFLAC's.
  if (channel_code >= 8) {
    int64_t *a = samples.data(), *b = a + block;
    const uint32_t kept = frame.bits == 32 ? 34 : 32;
    for (uint32_t i = 0; i < block; ++i) {
      if (channel_code == 8) {
        b[i] = in_bits(a[i] - b[i], 32);
      } else if (channel_code == 9) {
        a[i] = in_bits(a[i] + b[i], 32);
      } else {
        const int64_t mid = a[i] * 2 + (b[i] & 1), side = b[i];
        a[i] = in_bits(in_bits(mid + side, kept) >> 1, 32);
        b[i] = in_bits(in_bits(mid - side, kept) >> 1, 32);
      }
    }
  }
  // FLAC__STREAM_DECODER_ERROR_STATUS_OUT_OF_BOUNDS.
  frame.samples.resize(samples.size());
  for (size_t i = 0; i < samples.size(); ++i) {
    if (samples[i] != in_bits(samples[i], frame.bits)) return FlacResult::kNoFrame;
    frame.samples[i] = int32_t(samples[i]);
  }
  return FlacResult::kFrame;
}

bool FlacLast::misses(const FlacFrame& next) const {
  if (!set || block < 16 || first + block >= next.first) return false;
  if (sample_rate != next.sample_rate || channels != next.channels || bits != next.bits) return false;
  return uint32_t(next.first - (first + block)) != 0;  // padding_samples_needed has 32 bits
}

void FlacLast::keep(const FlacFrame& frame) {
  set = true;
  first = frame.first;
  block = frame.block;
  sample_rate = frame.sample_rate;
  channels = frame.channels;
  bits = frame.bits;
}

}  // namespace aa::bridge::media
