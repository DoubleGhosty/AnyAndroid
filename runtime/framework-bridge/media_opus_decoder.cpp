// C2SoftOpusDec (media_opus.h).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_opus.h"

#include <opus_multistream.h>

namespace aa::bridge::media {

namespace {

constexpr int32_t kRate = 48000;
constexpr int32_t kMaxChannels = 8;
constexpr int32_t kMaxPacketSamples = 960 * 6;  // 120 ms
constexpr size_t kHeadSize = 19, kMaxHeadSize = kHeadSize + 2 + 255;
constexpr size_t kMarkerSize = 8, kLengthSize = 8, kNumberSize = kMarkerSize + kLengthSize + 8;

uint64_t le64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; --i) v = v << 8 | p[i];
  return v;
}

// ns_to_samples, in floating point as there.
int64_t to_samples(uint64_t ns) { return int64_t(double(ns) * kRate / 1000000000); }

struct Destroy {
  void operator()(OpusMSDecoder* d) const { opus_multistream_decoder_destroy(d); }
};

class OpusDecoder final : public Decoder {
 public:
  explicit OpusDecoder(const CodecConfig& config) : csd_{config.csd0, config.csd1, config.csd2} {
    // The component's parameters keep their default for a value they do not allow.
    format_.sample_rate = config.sample_rate >= 8000 && config.sample_rate <= kRate ? config.sample_rate : kRate;
    format_.channels = config.channels >= 1 && config.channels <= kMaxChannels ? config.channels : 1;
  }

  OutputFormat initial_format() const override { return format_; }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (ended_) return true;  // CCodecBufferChannel ignores what follows the end
    // csd-0 to csd-2 come before the first buffer, as MediaCodec queues them.
    for (std::vector<uint8_t>& csd : csd_) {
      const std::vector<uint8_t> bytes = std::exchange(csd, {});
      DecodedBuffer none;
      if (!bytes.empty() && !process(bytes, 0, true, none, error)) return false;
    }
    DecodedBuffer buffer;
    buffer.pts_us = pts_us;
    buffer.eos = ended_ = flags & kFlagEndOfStream;
    if (!data.empty() && !process(data, pts_us, flags & kFlagCodecConfig, buffer, error)) return false;
    if (!buffer.data.empty() && !reported_) {
      reported_ = true;
      DecodedBuffer change;
      change.format_change = true;
      change.format = format_;
      out.push_back(std::move(change));
    }
    // A packet that is all dropped gives no buffer.
    if (!buffer.data.empty() || buffer.eos) out.push_back(std::move(buffer));
    return true;
  }

  void flush() override {
    ended_ = false;
    if (!decoder_) return;
    opus_multistream_decoder_ctl(decoder_.get(), OPUS_RESET_STATE);
    to_drop_ = seek_preroll_;
    samples_ = 0;
    first_ = true;
  }

 private:
  bool fail(std::string* error, const std::string& what) {
    failed_ = true;
    if (error) *error = "Opus : " + what;
    return false;
  }

  bool configure(std::span<const uint8_t> data, std::string* error) {
    OpusConfig config;
    OpusHeader header;
    if (!split_opus_config(data, config) || !parse_opus_header(config.head, header)) return fail(error, "en-tête OpusHead invalide");
    int status = OPUS_INVALID_STATE;
    decoder_.reset(opus_multistream_decoder_create(kRate, header.channels, header.streams, header.coupled, header.map, &status));
    if (!decoder_ || status != OPUS_OK) return fail(error, opus_strerror(status));
    status = opus_multistream_decoder_ctl(decoder_.get(), OPUS_SET_GAIN(header.gain));
    if (status != OPUS_OK) return fail(error, opus_strerror(status));
    channels_ = header.channels;
    if (config.codec_delay_ns) {
      codec_delay_ = to_drop_ = to_samples(*config.codec_delay_ns);
      ++headers_;
    }
    if (config.seek_preroll_ns) {
      seek_preroll_ = to_samples(*config.seek_preroll_ns);
      ++headers_;
    }
    return true;
  }

  bool process(std::span<const uint8_t> data, int64_t pts_us, bool config, DecodedBuffer& out, std::string* error) {
    if (failed_) return fail(error, "décodeur en erreur");
    if (headers_ < 3) {
      if (headers_ == 0) {
        if (!configure(data, error)) return false;
      } else {
        if (data.size() < 8) return fail(error, "délai ou pré-roulement trop court");
        const int64_t samples = to_samples(le64(data.data()));
        if (headers_ == 1) codec_delay_ = to_drop_ = samples;
        else seek_preroll_ = samples;
      }
      if (++headers_ == 3) {
        format_.sample_rate = kRate;
        format_.channels = channels_;
      }
      return true;
    }
    if (config) return true;  // the same again, behind a flush
    if (pts_us == 0) to_drop_ = codec_delay_;
    pcm_.resize(size_t(kMaxPacketSamples) * size_t(channels_));
    const auto size = opus_int32(std::min<size_t>(data.size(), INT32_MAX));
    int frames = opus_multistream_decode(decoder_.get(), data.data(), size, pcm_.data(), kMaxPacketSamples, 0);
    if (frames < 0) return fail(error, opus_strerror(frames));
    const auto dropped = int32_t(std::min<int64_t>(to_drop_, frames));
    to_drop_ -= dropped;
    frames -= dropped;
    if (first_) {
      anchor_us_ = pts_us;
      first_ = false;
    }
    if (frames == 0) return true;
    out.pts_us = int64_t(uint64_t(anchor_us_) + uint64_t(samples_ * 1000000 / kRate));
    out.data.resize(size_t(frames) * size_t(channels_) * sizeof(int16_t));
    std::memcpy(out.data.data(), pcm_.data() + size_t(dropped) * size_t(channels_), out.data.size());
    samples_ += frames;
    return true;
  }

  std::vector<uint8_t> csd_[3];
  std::unique_ptr<OpusMSDecoder, Destroy> decoder_;
  std::vector<int16_t> pcm_;
  OutputFormat format_;
  int32_t channels_ = 0;
  int headers_ = 0;  // mInputBufferCount: those read of the three
  int64_t codec_delay_ = 0, seek_preroll_ = 0;
  int64_t to_drop_ = 0;
  int64_t anchor_us_ = 0, samples_ = 0;
  bool first_ = true;
  bool reported_ = false;
  bool failed_ = false;
  bool ended_ = false;
};

}  // namespace

bool parse_opus_header(std::span<const uint8_t> data, OpusHeader& header) {
  if (data.size() < kHeadSize) return false;
  header = {};
  header.channels = data[9];
  if (header.channels < 1 || header.channels > kMaxChannels) return false;
  header.gain = int16_t(data[16] | data[17] << 8);
  if (data[18] == 0) {
    // The mapping is left out: mono or stereo.
    if (header.channels > 2) return false;
    header.streams = 1;
    header.coupled = header.channels - 1;
    header.map[1] = 1;
    return true;
  }
  if (data.size() < size_t(21 + header.channels)) return false;
  header.streams = data[19];
  header.coupled = data[20];
  if (header.coupled > header.streams || header.streams + header.coupled != header.channels) return false;
  for (int32_t i = 0; i < header.channels; ++i) {
    header.map[i] = data[size_t(21 + i)];
    if (header.map[i] != 255 && header.map[i] >= header.channels) return false;
  }
  // C2SoftOpusDec keeps the default one of mono and stereo, whatever the header says.
  if (header.channels <= 2) header.map[0] = 0, header.map[1] = 1;
  return true;
}

bool split_opus_config(std::span<const uint8_t> data, OpusConfig& config) {
  config = {};
  if (data.size() < kMarkerSize) return false;
  if (std::memcmp(data.data(), "OpusHead", kMarkerSize) == 0) {
    if (data.size() < kHeadSize || data.size() > kMaxHeadSize) return false;
    config.head = data;
    return true;
  }
  constexpr size_t kPrefix = kMarkerSize + kLengthSize;
  if (std::memcmp(data.data(), "AOPUS", 5) != 0 || data.size() < kPrefix + kHeadSize + 2 * kNumberSize ||
      data.size() > kPrefix + kMaxHeadSize + 2 * kNumberSize) {
    return false;
  }
  for (size_t at = 0; at + kPrefix <= data.size();) {
    const uint8_t* p = data.data() + at;
    const bool head = std::memcmp(p, "AOPUSHDR", kMarkerSize) == 0, delay = std::memcmp(p, "AOPUSDLY", kMarkerSize) == 0;
    if (!head && !delay && std::memcmp(p, "AOPUSPRL", kMarkerSize) != 0) {
      ++at;
      continue;
    }
    const uint64_t length = le64(p + kMarkerSize);
    if (head ? length < kHeadSize || length > kMaxHeadSize : length != 8) return false;
    at += kPrefix + size_t(length);
    if (at > data.size()) return false;
    if (head) config.head = {p + kPrefix, size_t(length)};
    else (delay ? config.codec_delay_ns : config.seek_preroll_ns) = le64(p + kPrefix);
  }
  return !config.head.empty();
}

std::unique_ptr<Decoder> create_opus_decoder(const CodecConfig& config) { return std::make_unique<OpusDecoder>(config); }

}  // namespace aa::bridge::media
