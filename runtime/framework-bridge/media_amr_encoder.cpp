// C2SoftAmrNbEnc (media_amr.h).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_amr.h"

#include <gsmamr_enc.h>

namespace aa::bridge::media {

namespace {

constexpr size_t kFrameSamples = 160, kFrameBytes = kFrameSamples * 2;
constexpr size_t kLongestFrame = 32;

// onInit's: a bitrate that is not one of the eight gets 7950.
Mode mode_of(int32_t bitrate) {
  switch (bitrate) {
    case 4750: return MR475;
    case 5150: return MR515;
    case 5900: return MR59;
    case 6700: return MR67;
    case 7400: return MR74;
    case 10200: return MR102;
    case 12200: return MR122;
    default: return MR795;
  }
}

class AmrEncoder final : public Encoder {
 public:
  explicit AmrEncoder(const EncoderConfig& config)
      : config_(config), mode_(mode_of(config.bitrate)) {}
  AmrEncoder(const AmrEncoder&) = delete;
  AmrEncoder& operator=(const AmrEncoder&) = delete;
  ~AmrEncoder() override {
    if (encoder_) AMREncodeExit(&encoder_, &sid_);
  }

  bool init() { return AMREncodeInit(&encoder_, &sid_, false) == 0; }

  OutputFormat initial_format() const override {
    OutputFormat f;
    f.encoded_mime = config_.mime;
    f.sample_rate = config_.sample_rate;
    f.channels = config_.channels;
    f.bitrate = config_.bitrate;
    return f;
  }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (ended_ || (flags & kFlagCodecConfig)) return true;  // CCodecBufferChannel ignores what follows the end
    const bool eos = flags & kFlagEndOfStream;
    append_pcm16(pcm_, data, config_.pcm_encoding);
    if (eos && !pcm_.empty()) pcm_.resize((pcm_.size() + kFrameBytes - 1) / kFrameBytes * kFrameBytes, 0);

    // All the frames that this input completes, in one buffer.
    const int64_t before = samples_;
    DecodedBuffer buffer;
    size_t at = 0;
    for (; pcm_.size() - at >= kFrameBytes; at += kFrameBytes) {
      int16_t pcm[kFrameSamples];
      std::memcpy(pcm, pcm_.data() + at, kFrameBytes);
      uint8_t bytes[kLongestFrame * 2] = {};
      Frame_Type_3GPP type{};
      const int size = AMREncode(encoder_, sid_, mode_, pcm, bytes, &type, AMR_TX_WMF);
      if (size <= 0 || size_t(size) > kLongestFrame) {
        if (error) *error = "AMR : l'encodeur a échoué";
        return false;
      }
      bytes[0] = uint8_t((bytes[0] << 3 | 4) & 0x7c);  // the header of a file (RFC 4867), not WMF's
      buffer.data.insert(buffer.data.end(), bytes, bytes + size);
      samples_ += int64_t(kFrameSamples);
    }
    pcm_.erase(pcm_.begin(), pcm_.begin() + std::ptrdiff_t(at));
    ended_ = eos;
    if (buffer.data.empty() && !eos) return true;
    buffer.eos = eos;
    buffer.pts_us = pts_us;
    if (!buffer.data.empty()) {
      if (first_) {
        first_ = false;
        anchor_us_ = pts_us;
      }
      buffer.pts_us = int64_t(uint64_t(anchor_us_) + uint64_t(before * 1000000 / config_.sample_rate));
      if (!announced_) {
        announced_ = true;
        DecodedBuffer change;
        change.format_change = true;
        change.format = initial_format();
        out.push_back(std::move(change));
      }
    }
    out.push_back(std::move(buffer));
    return true;
  }

  void flush() override {
    AMREncodeReset(encoder_, sid_);
    pcm_.clear();
    samples_ = anchor_us_ = 0;
    first_ = true;
    ended_ = false;
  }

  void request_key_frame() override {}
  void set_bitrate(int32_t) override {}  // "video-bitrate" is not an audio encoder's

 private:
  const EncoderConfig config_;
  const Mode mode_;
  void* encoder_ = nullptr;
  void* sid_ = nullptr;
  std::vector<uint8_t> pcm_;  // less than a frame
  int64_t samples_ = 0;       // encoded
  int64_t anchor_us_ = 0;     // the time of the first input that gave a frame
  bool first_ = true, announced_ = false, ended_ = false;
};

}  // namespace

const EncoderLimits& amr_encoder_limits() {
  static const EncoderLimits limits{{8000}, {1}, 4750, 12200, 0, 0, 0, 0};
  return limits;
}

std::unique_ptr<Encoder> create_amr_encoder(const EncoderConfig& config, std::string* error) {
  if (config.sample_rate != 8000 || config.channels != 1) {
    if (error) {
      *error = "l'encodeur AMR ne prend pas " + std::to_string(config.sample_rate) + " Hz avec " + std::to_string(config.channels) + " canaux";
    }
    return nullptr;
  }
  EncoderConfig taken = config;
  taken.bitrate = std::clamp(config.bitrate, amr_encoder_limits().min_bitrate, amr_encoder_limits().max_bitrate);
  auto encoder = std::make_unique<AmrEncoder>(taken);
  if (encoder->init()) return encoder;
  if (error) *error = "l'encodeur AMR ne démarre pas";
  return nullptr;
}

}  // namespace aa::bridge::media
