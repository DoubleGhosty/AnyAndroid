// C2SoftMp3Dec (media_mp3.h).
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_mp3.h"

#include <pvmp3decoder_api.h>

namespace aa::bridge::media {

namespace {

// SkipCutBuffer (media/libstagefright/SkipCutBuffer.cpp): drops the first frames of a stream and
// always keeps the last ones back.
class SkipCut {
 public:
  SkipCut(int32_t delay, int32_t padding, int32_t channels) {
    const uint32_t frame = uint32_t(channels) * 2;
    // Out of range (a negative number is, as a size_t): everything passes.
    if (channels <= 0 || uint32_t(delay) > INT32_MAX / frame || uint32_t(padding) > INT32_MAX / frame ||
        uint32_t(padding) * frame > INT32_MAX - 4096) {
      return;
    }
    active_ = true;
    front_ = skip_ = uint32_t(delay) * frame;
    cut_ = uint32_t(padding) * frame;
  }

  void submit(std::vector<uint8_t>& data) {
    if (!active_) return;
    const size_t drop = std::min(front_, data.size());
    front_ -= drop;
    held_.insert(held_.end(), data.begin() + long(drop), data.end());
    const auto ready = long(held_.size() > cut_ ? held_.size() - cut_ : 0);
    data.assign(held_.begin(), held_.begin() + ready);
    held_.erase(held_.begin(), held_.begin() + ready);
  }

  void clear() {
    held_.clear();
    front_ = skip_;
  }

 private:
  bool active_ = false;
  size_t skip_ = 0, front_ = 0, cut_ = 0;  // bytes
  std::deque<uint8_t> held_;
};

class Mp3Decoder final : public Decoder {
 public:
  explicit Mp3Decoder(const CodecConfig& config)
      : memory_(pvmp3_decoderMemRequirements()), delay_(config.encoder_delay), padding_(config.encoder_padding) {
    // The component's parameters keep their default for a value they do not allow.
    static constexpr int32_t kRates[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000};
    const bool known = std::find(std::begin(kRates), std::end(kRates), config.sample_rate) != std::end(kRates);
    format_.sample_rate = known ? config.sample_rate : 44100;
    format_.channels = config.channels == 1 || config.channels == 2 ? config.channels : 2;
    format_.encoder_delay = delay_;
    format_.encoder_padding = padding_;
    if (delay_.value_or(0) || padding_.value_or(0)) {
      skip_cut_.emplace(delay_.value_or(0), padding_.value_or(0), format_.channels);
    }
    external_.equalizerType = flat;
    external_.crcEnabled = false;
    pvmp3_InitDecoder(&external_, memory_.data());
  }

  OutputFormat initial_format() const override { return format_; }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (ended_) return true;  // CCodecBufferChannel ignores what follows the end
    const bool eos = flags & kFlagEndOfStream;
    ended_ = eos;
    if (data.empty() && !(gapless_ && eos)) {
      if (eos) {
        DecodedBuffer end;
        end.pts_us = pts_us;
        end.eos = true;
        out.push_back(std::move(end));
      }
      return true;
    }

    // calculateOutSize: the samples of each frame of the buffer.
    std::vector<size_t> frames;
    size_t total = 0;
    for (size_t at = 0; at + 4 < data.size();) {
      const uint32_t header = uint32_t(data[at]) << 24 | uint32_t(data[at + 1]) << 16 | uint32_t(data[at + 2]) << 8 | data[at + 3];
      MpegAudioFrame frame;
      if (!parse_mpeg_audio_header(header, frame)) return fail(error, "en-tête de trame invalide");
      frames.push_back(size_t(frame.samples) * frame.channels);
      total += frames.back();
      at += frame.size;
    }
    if (!data.empty() && frames.empty()) return fail(error, "tampon trop court");
    constexpr size_t kMostSamples = size_t(64) << 20;
    if (total > kMostSamples) return fail(error, "tampon d'entrée trop grand");
    int32_t channels = external_.num_channels, rate = external_.samplingRate;
    // Room for the silence of the end, as many channels as before this buffer: a stream given
    // whole in one buffer has none.
    std::vector<int16_t> pcm(total + size_t(eos ? kDecoderDelay * channels : 0));

    std::vector<uint8_t> input(data.begin(), data.end());
    input.resize(input.size() + 16);  // the bit reader looks ahead
    size_t done = 0, at = 0;
    for (const size_t expected : frames) {
      if (at >= data.size()) break;
      external_.pInputBuffer = input.data() + at;
      external_.inputBufferCurrentLength = int32_t(data.size() - at);
      external_.inputBufferMaxLength = 0;
      external_.inputBufferUsedLength = 0;
      external_.outputFrameSize = int32_t(total - done);
      external_.pOutputBuffer = pcm.data() + done;
      const ERROR_CODE result = pvmp3_framedecoder(&external_, memory_.data());
      if (result == NO_ENOUGH_MAIN_DATA_ERROR || result == SIDE_INFO_ERROR) {
        // Recoverable: the frame plays as silence.
        if (external_.outputFrameSize == 0) external_.outputFrameSize = int32_t(expected);
        std::fill_n(external_.pOutputBuffer, std::min(size_t(external_.outputFrameSize), total - done), int16_t(0));
      } else if (result != NO_DECODING_ERROR) {
        return fail(error, "erreur " + std::to_string(int(result)) + " du décodeur");
      } else {
        rate = external_.samplingRate;
        channels = external_.num_channels;
      }
      if (size_t(external_.outputFrameSize) != expected) return fail(error, "trame de taille inattendue");
      done += expected;
      at += size_t(external_.inputBufferUsedLength);
    }

    // The decoder is 529 samples late: they go from the start, and come back as silence at the end.
    size_t skip = 0;
    if (first_) {
      first_ = false;
      gapless_ = true;
      skip = size_t(kDecoderDelay * channels);
      anchor_us_ = pts_us;
    }
    if (eos && pcm.size() - done >= size_t(kDecoderDelay * channels)) {
      gapless_ = false;
      std::fill_n(pcm.begin() + long(done), kDecoderDelay * channels, int16_t(0));
      done += size_t(kDecoderDelay * channels);
    }

    DecodedBuffer buffer;
    buffer.pts_us = pts_us;
    buffer.eos = eos;
    if (rate > 0 && channels > 0) {
      report_format(rate, channels, out);
      skip = std::min(skip, done);
      buffer.pts_us = int64_t(uint64_t(anchor_us_) + uint64_t(processed_ * 1000000 / rate));
      processed_ += int64_t(done - skip) / channels;
      buffer.data.resize((done - skip) * 2);
      if (!buffer.data.empty()) std::memcpy(buffer.data.data(), pcm.data() + skip, buffer.data.size());
      // What the SkipCutBuffer empties still goes out, as on a phone.
      if (skip_cut_) skip_cut_->submit(buffer.data);
    } else if (!eos) {
      return true;
    }
    out.push_back(std::move(buffer));
    return true;
  }

  void flush() override {
    pvmp3_InitDecoder(&external_, memory_.data());
    first_ = true;
    ended_ = false;
    anchor_us_ = 0;
    processed_ = 0;
    if (skip_cut_) skip_cut_->clear();
  }

 private:
  static constexpr int32_t kDecoderDelay = 529;  // kPVMP3DecoderDelay

  static bool fail(std::string* error, const std::string& what) {
    if (error) *error = "MP3 : " + what;
    return false;
  }

  void report_format(int32_t rate, int32_t channels, std::deque<DecodedBuffer>& out) {
    if (reported_ && rate == format_.sample_rate && channels == format_.channels) return;
    // OutputBuffers::updateSkipCutBuffer: a new one, for the stream's own rate.
    if (skip_cut_ && (rate != format_.sample_rate || channels != format_.channels)) {
      const auto scaled = [&](int32_t n) { return int32_t(int64_t(n) * rate / format_.sample_rate); };
      skip_cut_.emplace(scaled(delay_.value_or(0)), scaled(padding_.value_or(0)), channels);
    }
    reported_ = true;
    format_.sample_rate = rate;
    format_.channels = channels;
    DecodedBuffer change;
    change.format_change = true;
    change.format = format_;
    out.push_back(std::move(change));
  }

  tPVMP3DecoderExternal external_{};
  std::vector<uint8_t> memory_;
  std::optional<int32_t> delay_, padding_;  // the application's
  std::optional<SkipCut> skip_cut_;
  OutputFormat format_;
  bool reported_ = false;
  bool first_ = true;     // no buffer decoded since the start or a flush
  bool gapless_ = false;  // the silence of the end is still to come
  bool ended_ = false;
  int64_t anchor_us_ = 0;
  int64_t processed_ = 0;  // samples per channel
};

}  // namespace

std::unique_ptr<Decoder> create_mp3_decoder(const CodecConfig& config) { return std::make_unique<Mp3Decoder>(config); }

}  // namespace aa::bridge::media
