#pragma once
// The encoders behind android.media.MediaCodec: AMR narrow band, on AOSP's own library (media_amr.h), there on any
// PC; AAC LC, H.264 and HEVC, on the encoders Windows ships with Media Foundation (synchronous MFTs: the
// Microsoft AAC and H.264 encoders, and the one of the HEVC extension where it is installed). They take and
// give what AOSP's software components do (C2SoftAmrNbEnc, C2SoftAacEnc, C2SoftAvcEnc, C2SoftHevcEnc), whose
// names and conduct they have; an encoder this PC does not have, or that does not work here, is not offered.
//
// - AAC (audio/mp4a-latm): interleaved 16-bit PCM of any length in; raw access units of 1024 samples
//   out, after the AudioSpecificConfig. Their times are C2SoftAacEnc's: the first input's, then by the
//   samples encoded, and the input's again after a gap. The sound comes 1600 samples late in what is
//   decoded, as with that component, and whole.
// - H.264 (video/avc) and HEVC (video/hevc): one picture (I420 or NV12, rows packed) in, one Annex B
//   access unit out with the same time, no B pictures. The parameter sets come first, alone, in a
//   buffer flagged BUFFER_FLAG_CODEC_CONFIG, and are taken out of the key frames. They do not say the
//   picture's colours (these encoders do not write them): only the output format does.
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

// MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_*.
constexpr int32_t kBitrateModeCq = 0, kBitrateModeVbr = 1, kBitrateModeCbr = 2;

// What MediaCodec.configure gives the encoder.
struct EncoderConfig {
  std::string mime;
  int32_t bitrate = 0;  // 0: the component's default (64000)
  int32_t bitrate_mode = kBitrateModeVbr;
  int32_t sample_rate = 0;  // audio
  int32_t channels = 0;
  int32_t pcm_encoding = 2;  // AudioFormat's: 16-bit, 8-bit (3) or float (4)
  int32_t width = 0;  // video
  int32_t height = 0;
  int32_t color_format = 0;    // semi_planar: NV12; any other: I420
  float frame_rate = 0;
  float key_interval_s = 1;    // "i-frame-interval": negative, only the first; 0, every picture
  int32_t profile = 0;         // CodecProfileLevel's, 0 for the default
  int32_t color_standard = 0;  // MediaFormat's; written into the stream and the output format
  int32_t color_range = 0;
  int32_t color_transfer = 0;
};

// The keys of the MediaFormat given to MediaCodec.configure that are numbers, by their name.
struct EncoderRequest {
  std::map<std::string, double, std::less<>> numbers;
  bool has(std::string_view key) const { return numbers.contains(key); }
  double number(std::string_view key, double otherwise = 0) const {
    const auto it = numbers.find(key);
    return it == numbers.end() ? otherwise : it->second;
  }
  int32_t int32(std::string_view key) const { return int32_t(std::clamp(number(key), -2147483648.0, 2147483647.0)); }
};
// The configuration it asks for; nothing, and the reason (French) in *why, for a format without the keys CCodec
// demands of an encoder or that asks what the encoder does not do (BAD_VALUE there).
std::optional<EncoderConfig> encoder_config(const std::string& mime, const EncoderRequest& request, std::string* why);

// What an encoder takes, for MediaCodecList and MediaCodec.configure.
struct EncoderLimits {
  std::vector<int32_t> sample_rates;  // audio, ascending
  std::vector<int32_t> channel_counts;
  int32_t min_bitrate = 0, max_bitrate = 0;
  int32_t min_width = 0, max_width = 0, min_height = 0, max_height = 0;  // video
};

// The encoders this build knows, available or not.
const std::vector<CodecDescription>& encoder_descriptions();
// Whether the encoder of `mime` works here (one short encoding was tried); otherwise false and the reason
// (French) in *why. Cached after the first answer.
bool encoder_available(const std::string& mime, std::string* why = nullptr);
// The limits of an available encoder.
const EncoderLimits& encoder_limits(const std::string& mime);

// Whether a codec of either list is an encoder.
bool is_encoder(const CodecDescription& codec);

// An encoder's output format, with the keys CCodec reports (but "crop", which the two APIs write apart): also
// what a track of media_muxer.h is made of.
Format encoded_format(const OutputFormat& format);
// The format of what the encoder takes (its raw input), likewise.
Format raw_format(const EncoderConfig& config);

// COLOR_FormatYUV420PackedPlanar, COLOR_FormatYUV420PackedSemiPlanar, COLOR_FormatSurface.
constexpr int32_t kColorYUV420PackedPlanar = 20, kColorYUV420PackedSemiPlanar = 39, kColorSurface = 0x7F000789;
constexpr bool semi_planar(int32_t color_format) {
  return color_format == kColorYUV420SemiPlanar || color_format == kColorYUV420PackedSemiPlanar;
}

// The size of the encoder's input buffers: C2SoftAacEnc's 1024 samples, C2SoftAmrNbEnc's 8 KiB, or one picture.
int32_t encoder_input_size(const EncoderConfig& config);

// The application's samples, as 16-bit ones (AudioConverter; memcpy_to_i16_from_float), after those of `pcm`.
void append_pcm16(std::vector<uint8_t>& pcm, std::span<const uint8_t> data, int32_t pcm_encoding);

class Encoder : public Decoder {
 public:
  // An encoder for `config`, or nullptr with the reason in *error (a format the encoder does not take).
  static std::unique_ptr<Encoder> create(const EncoderConfig& config, std::string* error);
  // "request-sync": the next picture is a key frame.
  virtual void request_key_frame() = 0;
  // "video-bitrate": from the next picture on.
  virtual void set_bitrate(int32_t bits_per_second) = 0;
  // The pictures are NV12 from now on, whatever the format asked for: those of an input surface (video_input.h).
  virtual void take_nv12() {}
};

}  // namespace aa::bridge::media
