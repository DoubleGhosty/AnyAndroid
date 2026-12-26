// C2SoftRawDec (media_wav.h).
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <utility>

#include "framework-bridge/media_wav.h"

namespace aa::bridge::media {

namespace {

class RawDecoder final : public Decoder {
 public:
  explicit RawDecoder(const CodecConfig& config) {
    // The component's parameters keep their default for a value they do not allow.
    format_.sample_rate = config.sample_rate > 0 ? config.sample_rate : 44100;
    format_.channels = config.channels >= 1 && config.channels <= 12 ? config.channels : 2;
    // AudioFormat.ENCODING_PCM_16BIT, _8BIT, _FLOAT, _24BIT_PACKED, _32BIT (Codec2Mapper).
    for (int32_t encoding : {2, 3, 4, 21, 22}) {
      if (config.pcm_encoding == encoding) format_.pcm_encoding = encoding;
    }
  }

  OutputFormat initial_format() const override { return format_; }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out, std::string*) override {
    if (ended_) return true;  // CCodecBufferChannel ignores what follows the end
    ended_ = flags & kFlagEndOfStream;
    if (data.empty() && !ended_) return true;
    if (!data.empty() && !reported_) {
      reported_ = true;
      DecodedBuffer change;
      change.format_change = true;
      change.format = format_;
      out.push_back(std::move(change));
    }
    DecodedBuffer buffer;
    buffer.data.assign(data.begin(), data.end());
    buffer.pts_us = pts_us;
    buffer.eos = ended_;
    out.push_back(std::move(buffer));
    return true;
  }

  void flush() override { ended_ = false; }

 private:
  OutputFormat format_;
  bool reported_ = false;
  bool ended_ = false;
};

}  // namespace

std::unique_ptr<Decoder> create_raw_decoder(const CodecConfig& config) { return std::make_unique<RawDecoder>(config); }

}  // namespace aa::bridge::media
