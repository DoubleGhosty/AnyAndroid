#pragma once
// The silence an encoder adds, taken off by MediaCodec: what CCodec does behind every audio decoder
// configured with "encoder-delay" or "encoder-padding" (android-17.0.0_r1: CCodecBuffers.cpp's
// OutputBuffers over media/libstagefright/SkipCutBuffer.cpp). The decoders of media_mp3.h and
// media_codec_mf.h (AAC) end with it.
#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace aa::bridge::media {

// SkipCutBuffer: drops the first frames of a stream and always keeps the last ones back.
class SkipCut {
 public:
  SkipCut(int32_t delay, int32_t padding, int32_t channels) {
    if (channels <= 0 || channels > INT32_MAX / 2) return;
    const uint32_t frame = uint32_t(channels) * 2;
    // Out of range (a negative number is, as a size_t): everything passes.
    if (uint32_t(delay) > INT32_MAX / frame || uint32_t(padding) > INT32_MAX / frame ||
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

// The SkipCutBuffer of a codec's output, made for the format it is configured with, and again when
// the stream turns out to have another one (HE-AAC's doubled rate).
class Gapless {
 public:
  // OutputBuffers::initSkipCutBuffer; nothing is cut when both numbers are 0 or absent.
  Gapless(std::optional<int32_t> delay, std::optional<int32_t> padding, int32_t sample_rate, int32_t channels)
      : delay_(delay.value_or(0)), padding_(padding.value_or(0)), sample_rate_(sample_rate), channels_(channels) {
    if (delay_ || padding_) skip_cut_.emplace(delay_, padding_, channels_);
  }

  // updateSkipCutBuffer: the numbers count samples of the configured rate.
  void set_format(int32_t sample_rate, int32_t channels) {
    if (!skip_cut_ || (sample_rate == sample_rate_ && channels == channels_)) return;
    int32_t delay = delay_, padding = padding_;
    if (sample_rate != sample_rate_ && sample_rate_ > 0) {
      delay = int32_t(int64_t(delay) * sample_rate / sample_rate_);
      padding = int32_t(int64_t(padding) * sample_rate / sample_rate_);
    }
    // As there, the next change scales the first numbers from this rate.
    sample_rate_ = sample_rate;
    channels_ = channels;
    skip_cut_.emplace(delay, padding, channels);
  }

  // What is left of a decoded buffer; it goes out all the same when that is nothing.
  void submit(std::vector<uint8_t>& data) {
    if (skip_cut_) skip_cut_->submit(data);
  }

  // A flush: the next buffer is taken for the start of the stream, wherever it comes from.
  void clear() {
    if (skip_cut_) skip_cut_->clear();
  }

 private:
  int32_t delay_, padding_, sample_rate_, channels_;
  std::optional<SkipCut> skip_cut_;
};

}  // namespace aa::bridge::media
