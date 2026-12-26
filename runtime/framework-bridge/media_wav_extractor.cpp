// WAVExtractor (media_wav.h).
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_wav.h"

namespace aa::bridge::media {

namespace {

constexpr uint16_t kPcm = 1, kFloat = 3, kALaw = 6, kMuLaw = 7, kMsGsm = 0x31, kExtensible = 0xfffe;
constexpr uint16_t kMostChannels = 12;    // FCC_12
constexpr size_t kMaxFrameSize = 32768;

// The end of the subformat's GUID, behind the two bytes of the format.
constexpr uint8_t kWaveExtSubformat[14] = {0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
constexpr uint8_t kAmbisonicSubformat[14] = {0, 0, 0x21, 7, 0xd3, 0x11, 0x86, 0x44, 0xc8, 0xc1, 0xca, 0, 0, 0};

uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

// The chunks' headers, read 4 KiB at a time: a file can hold nothing but empty chunks.
class HeaderReader {
 public:
  explicit HeaderReader(ByteSource& source) : source_(source) {}
  // Eight bytes, or null at the end of the file.
  const uint8_t* at(uint64_t offset) {
    if (offset < start_ || offset - start_ + 8 > size_) {
      start_ = offset;
      size_ = source_.read_at(offset, block_);
      if (size_ < 8) return nullptr;
    }
    return block_ + (offset - start_);
  }

 private:
  ByteSource& source_;
  uint8_t block_[4096];
  uint64_t start_ = 0;
  size_t size_ = 0;
};

// clamp16_from_float (system/media/audio_utils/include/audio_utils/primitives.h), as the image's
// libwavextractor.so computes it: to the nearest, halves away from zero; not a number is the largest.
int16_t from_float(float f) {
  float x = f * 32768.0f;
  x = x < 32767.0f ? x : 32767.0f;
  x = x > -32768.0f ? x : -32768.0f;
  return int16_t(x + std::copysign(0.49999997f, x));
}

// memcpy_to_i16_from_u8, _p24, _i32, _float.
int16_t to_16_bits(const uint8_t* p, uint16_t format, uint16_t bits) {
  if (format == kFloat) return from_float(std::bit_cast<float>(le32(p)));
  if (bits == 8) return int16_t(uint16_t((p[0] ^ 0x80) << 8));
  return int16_t(le16(p + bits / 8 - 2));  // the upper two bytes
}

}  // namespace

bool is_wav(const uint8_t* head) { return std::memcmp(head, "RIFF", 4) == 0 && std::memcmp(head + 8, "WAVE", 4) == 0; }

// The "fmt " chunk at `offset`, of sixteen bytes at least.
bool WavStream::read_format(ByteSource& source, uint64_t offset, std::string* error) {
  uint8_t spec[40];
  const auto cut = [&] {
    *error = "bloc « fmt » du fichier WAV tronqué";
    return false;
  };
  if (source.read_at(offset, std::span(spec).first(2)) < 2) return cut();
  uint16_t format = le16(spec);
  const size_t size = format == kExtensible ? 40 : 16;
  const auto unsupported = [&] {
    *error = "codage WAV non pris en charge (format " + std::to_string(format) + ")";
    return false;
  };
  if (format != kPcm && format != kFloat && format != kALaw && format != kMuLaw && format != kMsGsm && format != kExtensible) return unsupported();
  if (source.read_at(offset, std::span(spec).first(size)) < size) return cut();
  channels_ = le16(spec + 2);
  rate_ = le32(spec + 4);
  bits_ = le16(spec + 14);
  if (channels_ < 1 || channels_ > kMostChannels || rate_ == 0) {
    *error = "fichier WAV à " + std::to_string(channels_) + " canaux et " + std::to_string(rate_) + " Hz non pris en charge";
    return false;
  }
  if (format == kExtensible) {
    const uint16_t valid_bits = le16(spec + 18);
    mask_ = le32(spec + 20);
    format = le16(spec + 24);
    if ((valid_bits != 0 && valid_bits != bits_) || mask_ >> 18 != 0 || (mask_ != 0 && std::popcount(mask_) != channels_) ||
        (std::memcmp(spec + 26, kWaveExtSubformat, 14) != 0 && std::memcmp(spec + 26, kAmbisonicSubformat, 14) != 0)) {
      *error = "en-tête WAVE_FORMAT_EXTENSIBLE non pris en charge";
      return false;
    }
  }
  if (format == kALaw || format == kMuLaw || format == kMsGsm) {
    *error = std::string("fichier WAV en ") + (format == kALaw ? "A-law" : format == kMuLaw ? "µ-law" : "MS-GSM") + " : pas de décodeur ici";
    return false;
  }
  if (format == kPcm ? bits_ != 8 && bits_ != 16 && bits_ != 24 && bits_ != 32 : format != kFloat || bits_ != 32) return unsupported();
  format_ = format;
  return true;
}

WavStream::Status WavStream::read(ByteSource& source, int64_t& position, int64_t seek_us, Sample& sample) const {
  const int64_t frame = channels_ * (bits_ / 8);
  if (seek_us >= 0) {
    int64_t to = 0;
    if (__builtin_mul_overflow(seek_us, int64_t(rate_), &to) || __builtin_mul_overflow(to / 1000000, frame, &to)) return Status::kError;
    position = std::min(to, int64_t(size_));
  }
  // Whole frames, of which 16-bit samples fill the buffer at most.
  size_t want = size_t(std::min(int64_t(bits_ == 8 ? kMaxFrameSize / 2 : kMaxFrameSize), int64_t(size_) - position));
  want -= want % size_t(frame);
  std::vector<uint8_t> bytes(want);
  const size_t n = source.read_at(offset_ + uint64_t(position), bytes);
  if (n == 0) return Status::kEndOfStream;
  if (format_ == kPcm && bits_ == 16) {
    bytes.resize(n - n % size_t(frame));
  } else {
    // What is left of a cut frame: float samples count one by one.
    const size_t width = bits_ / 8, count = format_ == kFloat ? n / 4 : n / size_t(frame) * channels_;
    std::vector<uint8_t> pcm(count * 2);
    for (size_t i = 0; i < count; ++i) {
      const auto v = uint16_t(to_16_bits(bytes.data() + i * width, format_, bits_));
      pcm[2 * i] = uint8_t(v);
      pcm[2 * i + 1] = uint8_t(v >> 8);
    }
    bytes = std::move(pcm);
  }
  sample = Sample{};
  sample.offset = offset_ + uint64_t(position);
  sample.size = uint32_t(bytes.size());
  sample.time_us = 1000000 * position / frame / int64_t(rate_);
  sample.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
  position += int64_t(n);
  return Status::kOk;
}

bool open_wav(ByteSource& source, Container& out, std::string* error) {
  std::string ignored;
  if (!error) error = &ignored;
  uint8_t head[12];
  if (source.read_at(0, head) < sizeof head || !is_wav(head)) {
    *error = "ce n'est pas un fichier WAV";
    return false;
  }
  auto stream = std::make_shared<WavStream>();
  HeaderReader headers(source);
  uint64_t offset = 12;
  // What the header leaves; the chunks' headers alone are taken from it.
  for (uint32_t left = le32(head + 4); left >= 8;) {
    const uint8_t* chunk = headers.at(offset);
    if (!chunk) break;
    left -= 8;
    offset += 8;
    const uint32_t size = le32(chunk + 4);
    if (size > left) {
      *error = "bloc d'un fichier WAV plus grand que lui";
      return false;
    }
    if (std::memcmp(chunk, "fmt ", 4) == 0) {
      if (size < 16) {
        *error = "bloc « fmt » du fichier WAV trop court";
        return false;
      }
      if (!stream->read_format(source, offset, error)) return false;
    } else if (std::memcmp(chunk, "data", 4) == 0 && stream->format_ != 0) {
      stream->offset_ = offset;
      stream->size_ = size;
      Track track;
      track.mime = "audio/raw";
      track.audio = true;
      Format& f = track.format;
      f.set_string("mime", track.mime);
      f.set_int64("durationUs", int64_t(1000000 * uint64_t(size / (stream->channels_ * (stream->bits_ / 8u))) / stream->rate_));
      f.set_int32("channel-count", stream->channels_);
      f.set_int32("sample-rate", int32_t(stream->rate_));
      f.set_int32("bits-per-sample", stream->bits_);
      f.set_int32("channel-mask", int32_t(stream->mask_));
      f.set_int32("pcm-encoding", 2);  // kAudioEncodingPcm16bit
      // convertMessageToMetaData wants a sample rate above zero.
      track.format_valid = int32_t(stream->rate_) > 0;
      track.wav = std::move(stream);
      out.format.set_string("mime", "audio/x-wav");
      out.tracks.push_back(std::move(track));
      return true;
    }
    offset += size;
  }
  *error = "fichier WAV sans bloc « fmt » ou « data »";
  return false;
}

}  // namespace aa::bridge::media
