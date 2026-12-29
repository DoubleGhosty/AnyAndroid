#pragma once
// The decoders behind android.media.MediaCodec (framework_media_codec.cpp): the software codecs of
// AOSP's codec list (media_codecs_google_c2_audio.xml and _video.xml). c2.android.aac.decoder
// and c2.android.avc.decoder run here on the decoders Windows ships with Media Foundation
// (synchronous MFTs found by MFTEnumEx: the Microsoft AAC and H.264 decoders);
// c2.android.amrnb.decoder, c2.android.amrwb.decoder, c2.android.mp3.decoder, c2.android.opus.decoder,
// c2.android.raw.decoder and c2.android.vorbis.decoder are AOSP's own (media_amr.h, media_mp3.h, media_opus.h,
// media_wav.h, media_vorbis.h), and c2.android.flac.decoder is written here
// (media_flac.h): they are there on any Windows.
// So are the video decoders, on AOSP's libraries: c2.android.vp8.decoder and c2.android.vp9.decoder
// (media_vpx.h), c2.android.av1-dav1d.decoder (media_dav1d.h), c2.android.hevc.decoder (media_hevc.h),
// c2.android.mpeg4.decoder and c2.android.h263.decoder (media_mpeg4.h).
//
// - AAC (audio/mp4a-latm): raw access units after the AudioSpecificConfig (csd-0, or a buffer
//   flagged BUFFER_FLAG_CODEC_CONFIG), or ADTS frames with "is-adts" = 1, as C2SoftAacDec takes
//   them; the output is interleaved 16-bit PCM (KEY_PCM_ENCODING 2), without the encoder's delay and
//   padding when the format gives them (media_gapless.h).
// - H.264 (video/avc): Annex B access units (start codes), the SPS and PPS given as csd-0 and
//   csd-1 or in codec config buffers, as MPEG4Extractor and the other extractors hand them over;
//   each picture is the visible (cropped) area, in YUV420Planar (I420) by default, or NV12 when
//   the format asks for COLOR_FormatYUV420SemiPlanar.
//
// Media Foundation is loaded at run time (mfplat.dll): on a Windows without it (Windows Server
// without its Media Foundation feature, N editions without the Media Feature Pack) neither is
// offered, as on a device without those codecs, and decoder_available says why (AA_NO_MEDIA_FOUNDATION=1
// in the environment does the same on any Windows).
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace aa::bridge::media {

// One codec of the list MediaCodecList reports (its name, the OMX alias phones keep or null, its type).
struct CodecDescription {
  const char* name;
  const char* alias;
  const char* mime;
};
// Every codec this build knows, available or not.
const std::vector<CodecDescription>& codec_descriptions();
// Whether `name` is the codec's name or its alias.
bool named(const CodecDescription& codec, std::string_view name);

// Whether the platform decoder for `mime` can be created here; otherwise false and the reason
// (French) in *why. Cached after the first answer.
bool decoder_available(const std::string& mime, std::string* why = nullptr);

// MediaCodec's flags of an input buffer.
constexpr uint32_t kFlagKeyFrame = 1, kFlagCodecConfig = 2, kFlagEndOfStream = 4;

// MediaCodecInfo.CodecCapabilities color formats the video decoder produces.
constexpr int32_t kColorYUV420Planar = 19, kColorYUV420SemiPlanar = 21, kColorYUV420Flexible = 0x7F420888;

// What MediaCodec.configure gives the decoder (the keys of the MediaFormat it reads).
struct CodecConfig {
  std::string mime;
  int32_t sample_rate = 0;  // audio
  int32_t channels = 0;
  int32_t pcm_encoding = 2;   // "pcm-encoding": raw; FLAC, 16-bit or float (the others give 16-bit)
  bool adts = false;          // "is-adts"
  std::optional<int32_t> encoder_delay;  // "encoder-delay", "encoder-padding": AAC, MP3 (media_gapless.h)
  std::optional<int32_t> encoder_padding;
  int32_t width = 0;          // video
  int32_t height = 0;
  int32_t color_format = 0;   // 0: not asked
  std::vector<uint8_t> csd0;  // AudioSpecificConfig, the SPS, HEVC's parameter sets, Vorbis's identification header, OpusHead, or FLAC's metadata
  std::vector<uint8_t> csd1;  // the PPS, Vorbis's setup header, or Opus's codec delay
  std::vector<uint8_t> csd2;  // Opus's seek pre-roll
};

// The output format the codec reports (MediaCodec.getOutputFormat).
struct OutputFormat {
  bool audio = true;
  int32_t sample_rate = 0;
  int32_t channels = 0;
  int32_t pcm_encoding = 2;  // AudioFormat.ENCODING_PCM_16BIT
  std::optional<int32_t> encoder_delay;  // AAC, MP3: the configuration's, which CCodec reports
  std::optional<int32_t> encoder_padding;
  int32_t width = 0;
  int32_t height = 0;
  int32_t stride = 0;
  int32_t slice_height = 0;
  int32_t color_format = 0;
  // The colours the stream gives (H.264, HEVC, AV1), as MediaFormat's KEY_COLOR_STANDARD, KEY_COLOR_RANGE and
  // KEY_COLOR_TRANSFER name them; 0 when it does not say.
  int32_t color_standard = 0;
  int32_t color_range = 0;
  int32_t color_transfer = 0;
  // The application's, which CCodecConfig reports (0 without one): the decoder does not set it.
  int32_t rotation = 0;
  // An encoder's output (media_encoder.h): the type of what it encodes; empty for a decoder.
  std::string encoded_mime;
  int32_t bitrate = 0;
  int32_t bitrate_mode = 0;
  float frame_rate = 0;
  int32_t profile = 0;  // MediaCodecInfo.CodecProfileLevel's
  int32_t level = 0;
  std::vector<uint8_t> csd0;  // AudioSpecificConfig, the SPS, or HEVC's parameter sets
  std::vector<uint8_t> csd1;  // the PPS
  bool operator==(const OutputFormat&) const = default;
};

// One result of the decoder, in output order: a format change, a decoded buffer, or the end of
// the stream (a buffer flagged BUFFER_FLAG_END_OF_STREAM: empty, MP3's last sound, or the picture of the
// last input for VP8, VP9, AV1, MPEG-4 and H.263).
struct DecodedBuffer {
  bool format_change = false;
  OutputFormat format;
  std::vector<uint8_t> data;
  int64_t pts_us = 0;
  bool eos = false;
  uint32_t flags = 0;  // an encoder's: kFlagKeyFrame, kFlagCodecConfig (the end of the stream is `eos`)
};

// The size of the codec's input buffers, as CCodec sets it: the component's, a header's
// when it is larger, or `asked` ("max-input-size") when that is.
int32_t input_buffer_size(const CodecConfig& config, int32_t asked);

class Decoder {
 public:
  virtual ~Decoder() = default;
  // A decoder for `config.mime`, or nullptr with the reason in *error.
  static std::unique_ptr<Decoder> create(const CodecConfig& config, std::string* error);
  // The format announced before any output (from the configuration).
  virtual OutputFormat initial_format() const = 0;
  // One input buffer (an access unit, codec config data, or the end of the stream with or
  // without data). What it completes is appended to `out`. False with *error on a decoding
  // error (MediaCodec.CodecException).
  virtual bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
                     std::string* error) = 0;
  // MediaCodec.flush: the frames in progress are dropped; the next access unit starts anew.
  virtual void flush() = 0;
};

// A flush of the decoded buffers that nobody has taken yet: they go, but not the last change of format,
// which no decoder announces twice.
void drop_decoded(std::deque<DecodedBuffer>& buffers);

// Parses an AudioSpecificConfig (ISO 14496-3 1.6.2.1): sampling rate and channel count.
bool parse_audio_specific_config(std::span<const uint8_t> asc, int32_t& sample_rate, int32_t& channels);

// Reads the colours of the sequence parameter set before the first slice of an Annex B access unit
// (ISO 14496-10 7.3.2.1.1 and annex E) into `format`; false when there is no such set.
bool parse_h264_colors(std::span<const uint8_t> unit, OutputFormat& format);

}  // namespace aa::bridge::media
