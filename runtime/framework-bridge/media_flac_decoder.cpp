// C2SoftFlacDec and its FLACDecoder (media_flac.h).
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

#include "framework-bridge/media_flac.h"

namespace aa::bridge::media {

namespace {

class FlacDecoder final : public Decoder {
 public:
  explicit FlacDecoder(const CodecConfig& config) : header_(config.csd0) {
    // The component's parameters keep their default for a value they do not allow.
    format_.sample_rate = config.sample_rate >= 1 && config.sample_rate <= kMaxRate ? config.sample_rate : 44100;
    format_.channels = config.channels >= 1 && config.channels <= 8 ? config.channels : 1;
    if (config.pcm_encoding == kFloat) format_.pcm_encoding = kFloat;
  }

  OutputFormat initial_format() const override { return format_; }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (ended_) return true;  // CCodecBufferChannel ignores what follows the end
    // csd-0 comes before the first buffer, as MediaCodec queues it.
    if (const std::vector<uint8_t> csd = std::exchange(header_, {}); !csd.empty() && !configure(csd, error)) return false;
    DecodedBuffer buffer;
    buffer.pts_us = pts_us;
    buffer.eos = ended_ = flags & kFlagEndOfStream;
    bool decoded = false;
    if (!data.empty()) {
      // "First frame has to include configuration, forcing config"
      if (!started_ || (flags & kFlagCodecConfig)) {
        if (!configure(data, error)) return false;
      } else {
        if (!decode(data, buffer, error)) return false;
        decoded = true;  // a buffer goes out, even an empty one
      }
    }
    if (decoded && !reported_) {
      reported_ = true;
      DecodedBuffer change;
      change.format_change = true;
      change.format = format_;
      out.push_back(std::move(change));
    }
    if (decoded || buffer.eos) out.push_back(std::move(buffer));
    return true;
  }

  // onStop: the metadata may come again. FLACDecoder keeps the STREAMINFO it checks frames against,
  // libFLAC, reset, does not: a frame that leaves its rate or bits to it is none then.
  void flush() override {
    pending_.clear();
    stream_ = {};
    last_ = {};
    configured_ = failed_ = ended_ = stream_ended_ = false;
  }

 private:
  static constexpr int32_t kMaxRate = 655350;
  static constexpr int32_t kFloat = 4;  // AudioFormat.ENCODING_PCM_FLOAT

  bool fail(std::string* error, const char* what) {
    failed_ = true;
    if (error) *error = std::string("FLAC : ") + what;
    return false;
  }

  // parseMetadata: "fLaC", then blocks up to the one that says it is the last.
  bool configure(std::span<const uint8_t> data, std::string* error) {
    if (failed_) return fail(error, "décodeur en erreur");
    if (configured_) return true;  // "Ignore Codec Config"
    pending_.insert(pending_.end(), data.begin(), data.end());
    if (std::memcmp(pending_.data(), "fLaC", std::min<size_t>(pending_.size(), 4)) != 0) return fail(error, "en-tête attendu");
    started_ = true;
    FlacInfo info;
    bool found = false, last = false;
    size_t at = 4;
    while (!last && at + 4 <= pending_.size()) {
      const uint8_t* h = pending_.data() + at;
      const size_t size = size_t(h[1]) << 16 | size_t(h[2]) << 8 | h[3];
      if (size > pending_.size() - at - 4) break;
      if ((h[0] & 0x7F) == 0 && size >= 34 && !found) {
        info = parse_flac_info(h + 4);
        found = true;
      }
      last = h[0] & 0x80;
      at += 4 + size;
    }
    // Not whole yet: the next buffer goes on. A STREAMINFO alone, not said to be the last block, will do.
    if (!last && !(found && at == pending_.size())) return true;
    if (!found) return fail(error, "bloc STREAMINFO manquant");
    if (info.max_block == 0) return fail(error, "taille de bloc nulle");
    if (!flac_bits_allowed(info.bits)) return fail(error, "nombre de bits non pris en charge");
    if (info.sample_rate > uint32_t(kMaxRate)) return fail(error, "fréquence non prise en charge");
    pending_.clear();
    info_ = stream_ = info;
    if (info.sample_rate == 0) return true;  // it configures nothing then
    configured_ = true;
    if (format_.sample_rate != int32_t(info.sample_rate) || format_.channels != int32_t(info.channels)) reported_ = false;
    format_.sample_rate = int32_t(info.sample_rate);
    format_.channels = int32_t(info.channels);
    return true;
  }

  // decodeOneFrame: the bytes go behind those left, and the first frame there comes out; nothing at
  // the end of what there is, where libFLAC stays.
  bool decode(std::span<const uint8_t> data, DecodedBuffer& out, std::string* error) {
    if (failed_) return fail(error, "décodeur en erreur");
    if (stream_ended_) return true;
    pending_.insert(pending_.end(), data.begin(), data.end());
    FlacFrame frame;
    uint64_t effort = 0;
    for (size_t at = next_flac_sync(pending_, 0); at + 1 < pending_.size(); at = next_flac_sync(pending_, at + frame.resume)) {
      const FlacResult result = decode_flac_frame(std::span<const uint8_t>(pending_).subspan(at), stream_, frame);
      if (result == FlacResult::kCutHeader) return fail(error, "en-tête de trame tronqué");
      if (result == FlacResult::kFrame) {
        if (last_.misses(frame)) return fail(error, "échantillons manquants entre deux trames");
        last_.keep(frame);
        if (!flac_frame_fits(frame, info_)) return fail(error, "trame différente de ce que dit STREAMINFO");
        // Without a STREAMINFO, the first frame tells the size of the blocks.
        if (stream_.max_block == 0 && frame.first == 0) stream_.min_block = stream_.max_block = frame.block;
        out.data = flac_pcm(frame, format_.pcm_encoding == kFloat);
        pending_.erase(pending_.begin(), pending_.begin() + ptrdiff_t(at + frame.size));
        return true;
      }
      effort += 64 + frame.size + uint64_t(frame.channels) * frame.block;
      if (effort > kMaxEffort) return fail(error, "données invalides");
    }
    pending_.clear();
    stream_ended_ = true;
    return true;
  }

  static constexpr uint64_t kMaxEffort = 16 * 1024 * 1024;  // as FlacStream's

  std::vector<uint8_t> header_;   // csd-0, until it is read
  std::vector<uint8_t> pending_;  // FLACDecoder's buffer
  FlacInfo info_, stream_;        // what a frame is to be, and what libFLAC knows
  FlacLast last_;
  bool stream_ended_ = false;     // FLAC__STREAM_DECODER_END_OF_STREAM
  OutputFormat format_;
  bool started_ = false;     // something came: mInputBufferCount
  bool configured_ = false;  // mHasStreamInfo
  bool reported_ = false;
  bool failed_ = false;
  bool ended_ = false;
};

}  // namespace

std::unique_ptr<Decoder> create_flac_decoder(const CodecConfig& config) { return std::make_unique<FlacDecoder>(config); }

}  // namespace aa::bridge::media
