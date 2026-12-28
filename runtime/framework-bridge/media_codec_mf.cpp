// The list of the decoders behind MediaCodec, and those of Media Foundation (media_codec_mf.h).
#include "framework-bridge/media_codec_mf.h"

#include "framework-bridge/media_dav1d.h"
#include "framework-bridge/media_flac.h"
#include "framework-bridge/media_gapless.h"
#include "framework-bridge/media_hevc.h"
#include "framework-bridge/media_mp3.h"
#include "framework-bridge/media_mpeg4.h"
#include "framework-bridge/media_opus.h"
#include "framework-bridge/media_vorbis.h"
#include "framework-bridge/media_vpx.h"
#include "framework-bridge/media_wav.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>
#endif

namespace aa::bridge::media {

const std::vector<CodecDescription>& codec_descriptions() {
  // The names and aliases of media_codecs_google_c2_audio.xml and media_codecs_google_c2_video.xml.
  static const std::vector<CodecDescription> list = {
      {"c2.android.aac.decoder", "OMX.google.aac.decoder", "audio/mp4a-latm"},
      {"c2.android.av1-dav1d.decoder", nullptr, "video/av01"},
      {"c2.android.avc.decoder", "OMX.google.h264.decoder", "video/avc"},
      {"c2.android.flac.decoder", "OMX.google.flac.decoder", "audio/flac"},
      {"c2.android.h263.decoder", "OMX.google.h263.decoder", "video/3gpp"},
      {"c2.android.hevc.decoder", "OMX.google.hevc.decoder", "video/hevc"},
      {"c2.android.mp3.decoder", "OMX.google.mp3.decoder", "audio/mpeg"},
      {"c2.android.mpeg4.decoder", "OMX.google.mpeg4.decoder", "video/mp4v-es"},
      {"c2.android.opus.decoder", "OMX.google.opus.decoder", "audio/opus"},
      {"c2.android.raw.decoder", "OMX.google.raw.decoder", "audio/raw"},
      {"c2.android.vorbis.decoder", "OMX.google.vorbis.decoder", "audio/vorbis"},
      {"c2.android.vp8.decoder", "OMX.google.vp8.decoder", "video/x-vnd.on2.vp8"},
      {"c2.android.vp9.decoder", "OMX.google.vp9.decoder", "video/x-vnd.on2.vp9"},
  };
  return list;
}

bool named(const CodecDescription& codec, std::string_view name) {
  return name == codec.name || (codec.alias && name == codec.alias);
}

int32_t input_buffer_size(const CodecConfig& config, int32_t asked) {
  size_t size = 8192;  // C2SoftAacDec, C2SoftMp3Dec
  if (config.mime == "audio/vorbis") size = 8192 * 2 * 2;
  if (config.mime == "audio/flac") size = 32 * 1024;
  if (config.mime == "audio/opus") size = 960 * 6;
  if (config.mime == "audio/raw") size = 64 * 1024;
  if (config.mime.rfind("video/", 0) == 0) size = 2 << 20;  // the components' kMinInputBufferSize
  if (config.mime == "video/mp4v-es" || config.mime == "video/3gpp") {
    // MaxInputSizeSetter of C2SoftMpeg4Dec: a compression ratio of 1.
    const auto blocks = [&](int32_t side) { return (size_t(std::clamp(side, 0, config.mime == "video/3gpp" ? 352 : 1920)) + 15) / 16; };
    size = std::max(size, blocks(config.width) * blocks(config.height) * 384);
  } else if (size == 2 << 20 && config.mime != "video/avc") {
    // MaxInputSizeSetter of C2SoftVpxDec, C2SoftDav1dDec and C2SoftHevcDec.
    const auto blocks = [](int32_t side) { return (uint64_t(std::clamp(side, 0, 4096)) + 63) / 64; };
    size = std::max(size, size_t(blocks(config.width) * blocks(config.height) * 3072));
  }
  size = std::max({size, config.csd0.size(), config.csd1.size(), config.csd2.size()});
  return int32_t(std::max<size_t>(std::min<size_t>(size, INT32_MAX), size_t(std::max(asked, 0))));
}

void drop_decoded(std::deque<DecodedBuffer>& buffers) {
  const auto last = std::find_if(buffers.rbegin(), buffers.rend(), [](const DecodedBuffer& b) { return b.format_change; });
  std::optional<DecodedBuffer> format;
  if (last != buffers.rend()) format = std::move(*last);
  buffers.clear();
  if (format) buffers.push_back(std::move(*format));
}

bool parse_audio_specific_config(std::span<const uint8_t> asc, int32_t& sample_rate, int32_t& channels) {
  // samplingFrequencyIndex (Table 1.18) and channelConfiguration, after a 5-bit audioObjectType
  // (31: escape to 6 more bits).
  static const int32_t kRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
  size_t bit = 0;
  auto read = [&](unsigned n) -> int64_t {
    int64_t v = 0;
    for (unsigned i = 0; i < n; ++i, ++bit) {
      if (bit / 8 >= asc.size()) return -1;
      v = (v << 1) | ((asc[bit / 8] >> (7 - bit % 8)) & 1);
    }
    return v;
  };
  int64_t aot = read(5);
  if (aot == 31) aot = 32 + read(6);
  int64_t index = read(4);
  int64_t rate = index == 15 ? read(24) : (index >= 0 && index < 13 ? kRates[index] : -1);
  int64_t config = read(4);
  if (aot <= 0 || rate <= 0 || config < 0) return false;
  sample_rate = int32_t(rate);
  // channelConfiguration 1-6 are that many channels, 7 is 7.1 (8); 0 is given by a program
  // config element, left to the format's channel count.
  channels = config == 7 ? 8 : int32_t(config);
  return true;
}

namespace {

// The decoders that are AOSP's own, or null.
using CreateDecoder = std::unique_ptr<Decoder> (*)(const CodecConfig&);
CreateDecoder own_decoder(const std::string& mime) {
  if (mime == "audio/flac") return &create_flac_decoder;
  if (mime == "audio/mpeg") return &create_mp3_decoder;
  if (mime == "audio/opus") return &create_opus_decoder;
  if (mime == "audio/raw") return &create_raw_decoder;
  if (mime == "audio/vorbis") return &create_vorbis_decoder;
  if (mime == "video/av01") return &create_dav1d_decoder;
  if (mime == "video/3gpp" || mime == "video/mp4v-es") return &create_mpeg4_decoder;
  if (mime == "video/hevc") return &create_hevc_decoder;
  if (mime == "video/x-vnd.on2.vp8" || mime == "video/x-vnd.on2.vp9") return &create_vpx_decoder;
  return nullptr;
}

std::unique_ptr<Decoder> start(CreateDecoder create, const CodecConfig& config, std::string* error) {
  auto decoder = create(config);
  if (!decoder && error) *error = "le décodeur de " + config.mime + " ne démarre pas";
  return decoder;
}

// The bits of a parameter set, its emulation prevention bytes (00 00 03) taken out.
class BitReader {
 public:
  explicit BitReader(std::span<const uint8_t> nal) {
    int zeros = 0;
    for (uint8_t b : nal) {
      if (zeros >= 2 && b == 3) {
        zeros = 0;
        continue;
      }
      zeros = b == 0 ? zeros + 1 : 0;
      bytes_.push_back(b);
    }
  }
  bool past_end() const { return past_end_; }
  uint32_t bits(unsigned n) {
    uint32_t v = 0;
    for (; n > 0; --n, ++at_) {
      if (at_ / 8 >= bytes_.size()) {
        past_end_ = true;
        return 0;
      }
      v = v << 1 | ((bytes_[at_ / 8] >> (7 - at_ % 8)) & 1u);
    }
    return v;
  }
  bool flag() { return bits(1) != 0; }
  uint32_t ue() {  // ue(v)
    unsigned zeros = 0;
    while (!flag()) {
      if (past_end_ || ++zeros > 31) {
        past_end_ = true;
        return 0;
      }
    }
    return (1u << zeros) - 1 + bits(zeros);
  }
  int32_t se() {  // se(v)
    const uint32_t k = ue();
    return k & 1 ? int32_t(k / 2 + 1) : -int32_t(k / 2);
  }

 private:
  std::vector<uint8_t> bytes_;
  size_t at_ = 0;
  bool past_end_ = false;
};

void skip_scaling_list(BitReader& r, int size) {
  int last = 8, next = 8;
  for (int i = 0; i < size && !r.past_end(); ++i) {
    if (next != 0) next = (last + r.se() + 256) % 256;
    if (next != 0) last = next;
  }
}

// The colour description of a sequence parameter set (the bytes after its NAL header).
void read_sps_colors(std::span<const uint8_t> sps, OutputFormat& format) {
  format.color_standard = format.color_range = format.color_transfer = 0;
  BitReader r(sps);
  const uint32_t profile = r.bits(8);
  r.bits(16);  // constraint flags, level_idc
  r.ue();      // seq_parameter_set_id
  static constexpr uint32_t kWithChroma[] = {100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135};
  if (std::find(std::begin(kWithChroma), std::end(kWithChroma), profile) != std::end(kWithChroma)) {
    const uint32_t chroma_format = r.ue();
    if (chroma_format == 3) r.flag();  // separate_colour_plane_flag
    r.ue(), r.ue();                    // bit depths
    r.flag();                          // qpprime_y_zero_transform_bypass_flag
    if (r.flag()) {
      for (int i = 0; i < (chroma_format != 3 ? 8 : 12); ++i) {
        if (r.flag()) skip_scaling_list(r, i < 6 ? 16 : 64);
      }
    }
  }
  r.ue();  // log2_max_frame_num_minus4
  if (const uint32_t order = r.ue(); order == 0) {
    r.ue();
  } else if (order == 1) {
    r.flag();
    r.se(), r.se();
    for (uint32_t n = std::min(r.ue(), 255u); n > 0 && !r.past_end(); --n) r.se();
  }
  r.ue();                    // max_num_ref_frames
  r.flag();                  // gaps_in_frame_num_value_allowed_flag
  r.ue(), r.ue();            // picture size
  if (!r.flag()) r.flag();   // frame_mbs_only_flag, mb_adaptive_frame_field_flag
  r.flag();                  // direct_8x8_inference_flag
  if (r.flag()) r.ue(), r.ue(), r.ue(), r.ue();  // cropping
  if (!r.flag()) return;     // vui_parameters_present_flag
  if (r.flag() && r.bits(8) == 255) r.bits(32);  // sample aspect ratio (Extended_SAR)
  if (r.flag()) r.flag();                        // overscan
  if (!r.flag()) return;                         // video_signal_type_present_flag
  r.bits(3);                                     // video_format
  const bool full = r.flag();
  uint32_t primaries = 2, transfer = 2, matrix = 2;  // unspecified (ISO 23091-2)
  if (r.flag()) primaries = r.bits(8), transfer = r.bits(8), matrix = r.bits(8);
  if (r.past_end()) return;
  format.color_range = full ? 1 : 2;
  // The matrix decides, as it is what turns the samples into colours; the primaries tell the two
  // BT.601 apart, and stand in for a matrix that is not given.
  if (matrix == 1 || (matrix == 2 && primaries == 1)) {
    format.color_standard = 1;  // BT.709
  } else if (matrix == 5 || matrix == 6 || (matrix == 2 && primaries >= 5 && primaries <= 7)) {
    format.color_standard = primaries == 5 || (primaries == 2 && matrix == 5) ? 2 : 4;  // BT.601, 625 or 525 lines
  } else if (matrix == 9 || matrix == 10 || (matrix == 2 && primaries == 9)) {
    format.color_standard = 6;  // BT.2020
  }
  switch (transfer) {
    case 1: case 6: case 14: case 15: format.color_transfer = 3; break;  // SDR video (SMPTE 170M)
    case 8: format.color_transfer = 1; break;                             // linear
    case 13: format.color_transfer = 2; break;                            // sRGB
    case 16: format.color_transfer = 6; break;                            // ST 2084
    case 18: format.color_transfer = 7; break;                            // HLG
    default: break;
  }
}

}  // namespace

bool parse_h264_colors(std::span<const uint8_t> unit, OutputFormat& format) {
  bool found = false;
  for (size_t at = 0; at + 3 < unit.size();) {
    if (unit[at] != 0 || unit[at + 1] != 0 || unit[at + 2] != 1) {
      ++at;
      continue;
    }
    const size_t nal = at + 3;
    const int type = unit[nal] & 0x1F;
    if (type >= 1 && type <= 5) break;  // the picture itself
    size_t end = nal + 1;
    while (end < unit.size() && !(end + 2 < unit.size() && unit[end] == 0 && unit[end + 1] == 0 && unit[end + 2] <= 1)) ++end;
    if (type == 7) {
      read_sps_colors(unit.subspan(nal + 1, end - nal - 1), format);
      found = true;
    }
    at = end;
  }
  return found;
}

#ifdef _WIN32
namespace {

template <typename T>
class Com {
 public:
  Com() = default;
  Com(const Com&) = delete;
  Com& operator=(const Com&) = delete;
  ~Com() { reset(); }
  void reset() {
    if (p_) p_->Release();
    p_ = nullptr;
  }
  T** out() {
    reset();
    return &p_;
  }
  T* get() const { return p_; }
  T* operator->() const { return p_; }
  explicit operator bool() const { return p_ != nullptr; }
  // Takes over a reference the caller owns.
  void adopt(T* p) {
    reset();
    p_ = p;
  }

 private:
  T* p_ = nullptr;
};

std::string hresult(HRESULT hr) {
  char text[16];
  std::snprintf(text, sizeof text, "0x%08lX", static_cast<unsigned long>(hr));
  return text;
}

// mfplat.dll's entry points, loaded once: linking against it would keep the program from
// starting where Media Foundation is absent.
struct MfApi {
  bool ok = false;
  std::string error;
  decltype(&::MFTEnumEx) enum_ex = nullptr;
  decltype(&::MFCreateMediaType) create_media_type = nullptr;
  decltype(&::MFCreateSample) create_sample = nullptr;
  decltype(&::MFCreateMemoryBuffer) create_memory_buffer = nullptr;
};

template <typename F>
F proc(HMODULE module, const char* name) {
  return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(module, name)));
}

const MfApi& mf() {
  static const MfApi api = [] {
    MfApi a;
    // AA_NO_MEDIA_FOUNDATION=1: as on a Windows without it (the CI's Windows Server), to check
    // that the tests skip there.
    if (const char* off = std::getenv("AA_NO_MEDIA_FOUNDATION"); off && *off && std::strcmp(off, "0") != 0) {
      a.error = "Media Foundation désactivée (AA_NO_MEDIA_FOUNDATION)";
      return a;
    }
    HMODULE dll = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) {
      a.error = "Media Foundation absente (mfplat.dll introuvable)";
      return a;
    }
    auto startup = proc<decltype(&::MFStartup)>(dll, "MFStartup");
    a.enum_ex = proc<decltype(&::MFTEnumEx)>(dll, "MFTEnumEx");
    a.create_media_type = proc<decltype(&::MFCreateMediaType)>(dll, "MFCreateMediaType");
    a.create_sample = proc<decltype(&::MFCreateSample)>(dll, "MFCreateSample");
    a.create_memory_buffer = proc<decltype(&::MFCreateMemoryBuffer)>(dll, "MFCreateMemoryBuffer");
    if (!startup || !a.enum_ex || !a.create_media_type || !a.create_sample || !a.create_memory_buffer) {
      a.error = "Media Foundation incomplète (fonctions de mfplat.dll absentes)";
      return a;
    }
    // The transforms are free-threaded COM objects used from any thread of the process (the
    // codec's natives run on the application's threads): the multithreaded apartment is kept
    // alive for them, which also puts the threads without COM in it.
    CO_MTA_USAGE_COOKIE cookie = nullptr;
    HRESULT hr = CoIncrementMTAUsage(&cookie);
    if (FAILED(hr)) {
      a.error = "apartement COM multithread indisponible : HRESULT " + hresult(hr);
      return a;
    }
    hr = startup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
      a.error = "MFStartup a échoué : HRESULT " + hresult(hr);
      return a;
    }
    a.ok = true;  // never shut down: decoders may live until the process ends
    return a;
  }();
  return api;
}

struct DecoderKind {
  GUID category;
  GUID major;
  GUID subtype;
};

bool kind_of(const std::string& mime, DecoderKind& kind) {
  if (mime == "audio/mp4a-latm") {
    kind = {MFT_CATEGORY_AUDIO_DECODER, MFMediaType_Audio, MFAudioFormat_AAC};
    return true;
  }
  if (mime == "video/avc") {
    kind = {MFT_CATEGORY_VIDEO_DECODER, MFMediaType_Video, MFVideoFormat_H264};
    return true;
  }
  return false;
}

// The first synchronous, local decoder MFTEnumEx lists for the input type (the Microsoft AAC
// or H.264 decoder: no hardware transform, whose output would be in video memory).
bool create_transform(const std::string& mime, Com<IMFTransform>& out, std::string* error) {
  const MfApi& api = mf();
  if (!api.ok) {
    if (error) *error = api.error;
    return false;
  }
  DecoderKind kind;
  if (!kind_of(mime, kind)) {
    if (error) *error = "aucun décodeur pour " + mime;
    return false;
  }
  MFT_REGISTER_TYPE_INFO input{kind.major, kind.subtype};
  IMFActivate** activates = nullptr;
  UINT32 count = 0;
  HRESULT hr = api.enum_ex(kind.category, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                           &input, nullptr, &activates, &count);
  if (FAILED(hr) || count == 0) {
    if (activates) CoTaskMemFree(activates);
    if (error) *error = FAILED(hr) ? "MFTEnumEx a échoué : HRESULT " + hresult(hr) : "aucune transformation Media Foundation pour " + mime;
    return false;
  }
  hr = E_FAIL;
  for (UINT32 i = 0; i < count; ++i) {
    if (FAILED(hr) && !out) hr = activates[i]->ActivateObject(IID_PPV_ARGS(out.out()));
    activates[i]->Release();
  }
  CoTaskMemFree(activates);
  if (FAILED(hr) || !out) {
    if (error) *error = "ActivateObject a échoué : HRESULT " + hresult(hr);
    return false;
  }
  return true;
}

class MfDecoder final : public Decoder {
 public:
  explicit MfDecoder(const CodecConfig& config) : config_(config), video_(config.mime == "video/avc") {
    if (video_) {
      csd_ = config.csd0;
      csd_.insert(csd_.end(), config.csd1.begin(), config.csd1.end());
    } else {
      csd_ = config.csd0;
      int32_t rate = 0, channels = 0;
      if (!csd_.empty() && parse_audio_specific_config(csd_, rate, channels)) {
        if (config_.sample_rate <= 0) config_.sample_rate = rate;
        if (config_.channels <= 0) config_.channels = channels;
      }
      gapless_.emplace(config.encoder_delay, config.encoder_padding, config_.sample_rate, config_.channels);
    }
    format_ = initial_format();
  }

  ~MfDecoder() override {
    if (streaming_) {
      mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
      mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    }
  }

  bool init(std::string* error) { return create_transform(config_.mime, mft_, error); }

  OutputFormat initial_format() const override {
    OutputFormat f;
    f.audio = !video_;
    if (video_) {
      f.width = config_.width;
      f.height = config_.height;
      f.stride = config_.width;
      f.slice_height = config_.height;
      f.color_format = output_color();
    } else {
      f.sample_rate = config_.sample_rate;
      f.channels = config_.channels;
      f.encoder_delay = config_.encoder_delay;
      f.encoder_padding = config_.encoder_padding;
    }
    return f;
  }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    if (flags & kFlagCodecConfig) {
      if (video_) {
        if (!pending_csd_) csd_.clear();
        csd_.insert(csd_.end(), data.begin(), data.end());
        pending_csd_ = true;
        send_csd_ = true;
      } else {
        csd_.assign(data.begin(), data.end());
        int32_t rate = 0, channels = 0;
        if (parse_audio_specific_config(csd_, rate, channels)) {
          config_.sample_rate = rate;
          if (channels > 0) config_.channels = channels;
        }
        // A new configuration: the input type is set again before the next access unit.
        stop_streaming();
      }
      return true;
    }
    pending_csd_ = false;
    if (!data.empty()) {
      if (!streaming_ && !start_streaming(error)) return false;
      std::vector<uint8_t> unit;
      std::span<const uint8_t> payload = data;
      if (video_ && send_csd_ && !csd_.empty()) {
        // The parameter sets go in band, before the first access unit (and again after a flush).
        unit.reserve(csd_.size() + data.size());
        unit.insert(unit.end(), csd_.begin(), csd_.end());
        unit.insert(unit.end(), data.begin(), data.end());
        payload = unit;
      }
      send_csd_ = false;
      if (video_) parse_h264_colors(payload, colors_);
      last_pts_us_ = pts_us;
      Com<IMFSample> sample;
      if (!make_sample(payload, pts_us, sample, error)) return false;
      HRESULT hr = mft_->ProcessInput(0, sample.get(), 0);
      if (hr == MF_E_NOTACCEPTING) {
        if (!drain(out, error)) return false;
        hr = mft_->ProcessInput(0, sample.get(), 0);
      }
      if (FAILED(hr)) {
        if (error) *error = "ProcessInput a échoué : HRESULT " + hresult(hr);
        return false;
      }
      if (!drain(out, error)) return false;
    }
    if (flags & kFlagEndOfStream) {
      if (streaming_) {
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        mft_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        if (!drain(out, error)) return false;
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
      }
      DecodedBuffer end;
      end.eos = true;
      end.pts_us = data.empty() ? last_pts_us_ : pts_us;
      out.push_back(std::move(end));
    }
    return true;
  }

  void flush() override {
    if (streaming_) mft_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    if (gapless_) gapless_->clear();
    send_csd_ = true;
    pending_csd_ = false;
  }

 private:
  int32_t output_color() const {
    // C2SoftAvcDec's planar YUV 4:2:0 unless the application asked for the semi-planar layout
    // (which Media Foundation produces as NV12); the flexible format keeps the planar layout.
    if (config_.color_format == kColorYUV420SemiPlanar) return kColorYUV420SemiPlanar;
    if (config_.color_format == kColorYUV420Flexible) return kColorYUV420Flexible;
    return kColorYUV420Planar;
  }

  void stop_streaming() {
    if (!streaming_) return;
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    streaming_ = false;
  }

  bool fail(std::string* error, const char* what, HRESULT hr) {
    if (error) *error = std::string(what) + " : HRESULT " + hresult(hr);
    return false;
  }

  bool start_streaming(std::string* error) {
    const MfApi& api = mf();
    Com<IMFMediaType> type;
    HRESULT hr = api.create_media_type(type.out());
    if (FAILED(hr)) return fail(error, "MFCreateMediaType a échoué", hr);
    if (video_) {
      type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
      type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
      if (config_.width > 0 && config_.height > 0) {
        type->SetUINT64(MF_MT_FRAME_SIZE, (UINT64(UINT32(config_.width)) << 32) | UINT32(config_.height));
      }
      type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive);
    } else {
      if (config_.sample_rate <= 0 || config_.channels <= 0) {
        if (error) *error = "AAC sans configuration (csd-0, ou is-adts) : fréquence et canaux inconnus";
        return false;
      }
      if (!config_.adts && csd_.empty()) {
        if (error) *error = "AAC brut sans AudioSpecificConfig (csd-0)";
        return false;
      }
      type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
      type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
      type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, UINT32(config_.sample_rate));
      type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, UINT32(config_.channels));
      type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
      type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, config_.adts ? 1 : 0);
      // HEAACWAVEINFO after its WAVEFORMATEX: wPayloadType, wAudioProfileLevelIndication (0xFE:
      // not given), wStructType, two reserved fields; then the AudioSpecificConfig (raw payload).
      std::vector<uint8_t> user(12, 0);
      user[0] = config_.adts ? 1 : 0;
      user[2] = 0xFE;
      if (!config_.adts) user.insert(user.end(), csd_.begin(), csd_.end());
      type->SetBlob(MF_MT_USER_DATA, user.data(), UINT32(user.size()));
    }
    hr = mft_->SetInputType(0, type.get(), 0);
    if (FAILED(hr)) return fail(error, "SetInputType a échoué", hr);
    if (!select_output(error)) return false;
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    streaming_ = true;
    return true;
  }

  // The output type: 16-bit PCM, or NV12; then its geometry (after a stream change too).
  bool select_output(std::string* error) {
    for (DWORD i = 0;; ++i) {
      Com<IMFMediaType> type;
      HRESULT hr = mft_->GetOutputAvailableType(0, i, type.out());
      if (hr == MF_E_NO_MORE_TYPES) break;
      if (FAILED(hr)) return fail(error, "GetOutputAvailableType a échoué", hr);
      GUID subtype{};
      if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype))) continue;
      if (video_) {
        if (!IsEqualGUID(subtype, MFVideoFormat_NV12)) continue;
      } else {
        UINT32 bits = 0;
        if (!IsEqualGUID(subtype, MFAudioFormat_PCM) || FAILED(type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits)) ||
            bits != 16) {
          continue;
        }
      }
      hr = mft_->SetOutputType(0, type.get(), 0);
      if (FAILED(hr)) return fail(error, "SetOutputType a échoué", hr);
      read_output_geometry(type.get());
      return true;
    }
    if (error) *error = video_ ? "le décodeur H.264 ne produit pas de NV12" : "le décodeur AAC ne produit pas de PCM 16 bits";
    return false;
  }

  void read_output_geometry(IMFMediaType* type) {
    if (!video_) {
      UINT32 rate = 0, channels = 0;
      if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate))) out_rate_ = int32_t(rate);
      if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels))) out_channels_ = int32_t(channels);
      return;
    }
    UINT64 size = 0;
    if (SUCCEEDED(type->GetUINT64(MF_MT_FRAME_SIZE, &size))) {
      frame_w_ = int32_t(size >> 32);
      frame_h_ = int32_t(size & 0xFFFFFFFF);
    }
    UINT32 stride = 0;
    pitch_ = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? int32_t(stride) : frame_w_;
    // The visible area: the minimum display aperture (the SPS's cropping), else the geometric
    // one, else the whole frame.
    MFVideoArea area{};
    UINT32 got = 0;
    if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof area, &got)) ||
        SUCCEEDED(type->GetBlob(MF_MT_GEOMETRIC_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof area, &got))) {
      crop_x_ = area.OffsetX.value;
      crop_y_ = area.OffsetY.value;
      crop_w_ = int32_t(area.Area.cx);
      crop_h_ = int32_t(area.Area.cy);
    } else {
      crop_x_ = crop_y_ = 0;
      crop_w_ = frame_w_;
      crop_h_ = frame_h_;
    }
    crop_x_ = std::clamp(crop_x_, 0, std::max(0, frame_w_ - 1)) & ~1;
    crop_y_ = std::clamp(crop_y_, 0, std::max(0, frame_h_ - 1)) & ~1;
    crop_w_ = std::clamp(crop_w_, 0, frame_w_ - crop_x_);
    crop_h_ = std::clamp(crop_h_, 0, frame_h_ - crop_y_);
  }

  bool make_sample(std::span<const uint8_t> data, int64_t pts_us, Com<IMFSample>& sample, std::string* error) {
    const MfApi& api = mf();
    Com<IMFMediaBuffer> buffer;
    HRESULT hr = api.create_sample(sample.out());
    if (FAILED(hr)) return fail(error, "MFCreateSample a échoué", hr);
    hr = api.create_memory_buffer(DWORD(std::max<size_t>(data.size(), 1)), buffer.out());
    if (FAILED(hr)) return fail(error, "MFCreateMemoryBuffer a échoué", hr);
    BYTE* bytes = nullptr;
    hr = buffer->Lock(&bytes, nullptr, nullptr);
    if (FAILED(hr)) return fail(error, "IMFMediaBuffer::Lock a échoué", hr);
    if (!data.empty()) std::memcpy(bytes, data.data(), data.size());
    buffer->Unlock();
    buffer->SetCurrentLength(DWORD(data.size()));
    sample->AddBuffer(buffer.get());
    sample->SetSampleTime(LONGLONG(pts_us) * 10);  // 100 ns units
    return true;
  }

  // Every output the transform has ready.
  bool drain(std::deque<DecodedBuffer>& out, std::string* error) {
    const MfApi& api = mf();
    for (int guard = 0; guard < 4096; ++guard) {
      MFT_OUTPUT_STREAM_INFO info{};
      HRESULT hr = mft_->GetOutputStreamInfo(0, &info);
      if (FAILED(hr)) return fail(error, "GetOutputStreamInfo a échoué", hr);
      bool provided = info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES);
      Com<IMFSample> sample;
      if (!provided) {
        DWORD size = info.cbSize;
        if (size == 0) size = video_ ? DWORD(std::max(1, frame_w_ * frame_h_ * 3 / 2)) : DWORD(1 << 16);
        Com<IMFMediaBuffer> buffer;
        if (FAILED(hr = api.create_sample(sample.out())) || FAILED(hr = api.create_memory_buffer(size, buffer.out()))) {
          return fail(error, "allocation de l'échantillon de sortie", hr);
        }
        sample->AddBuffer(buffer.get());
      }
      MFT_OUTPUT_DATA_BUFFER output{};
      output.dwStreamID = 0;
      output.pSample = sample.get();
      DWORD status = 0;
      hr = mft_->ProcessOutput(0, 1, &output, &status);
      if (output.pEvents) output.pEvents->Release();
      if (provided && output.pSample) sample.adopt(output.pSample);
      if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return true;
      if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
        if (!select_output(error)) return false;
        continue;
      }
      if (FAILED(hr)) return fail(error, "ProcessOutput a échoué", hr);
      if (sample && !emit(sample.get(), out, error)) return false;
    }
    if (error) *error = "ProcessOutput ne s'arrête pas";
    return false;
  }

  bool emit(IMFSample* sample, std::deque<DecodedBuffer>& out, std::string* error) {
    DecodedBuffer frame;
    LONGLONG time = 0;
    frame.pts_us = SUCCEEDED(sample->GetSampleTime(&time)) ? int64_t(time / 10) : last_pts_us_;
    Com<IMFMediaBuffer> buffer;
    HRESULT hr = sample->ConvertToContiguousBuffer(buffer.out());
    if (FAILED(hr)) return fail(error, "ConvertToContiguousBuffer a échoué", hr);
    OutputFormat format = format_;
    if (video_) {
      Com<IMF2DBuffer> planes;
      BYTE* scan0 = nullptr;
      LONG pitch = 0;
      BYTE* bytes = nullptr;
      DWORD length = 0;
      bool locked2d = SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(planes.out()))) &&
                      SUCCEEDED(planes->Lock2D(&scan0, &pitch));
      if (!locked2d) {
        hr = buffer->Lock(&bytes, nullptr, &length);
        if (FAILED(hr)) return fail(error, "IMFMediaBuffer::Lock a échoué", hr);
        scan0 = bytes;
        pitch = pitch_ > 0 ? pitch_ : frame_w_;
      }
      // NV12: the luma plane, then the interleaved chroma plane after frame_h_ rows.
      int64_t needed = int64_t(pitch) * frame_h_ * 3 / 2;
      bool fits = pitch >= frame_w_ && frame_w_ > 0 && frame_h_ > 0 && (locked2d || int64_t(length) >= needed);
      if (fits) copy_picture(scan0, pitch, frame.data);
      if (locked2d) {
        planes->Unlock2D();
      } else {
        buffer->Unlock();
      }
      if (!fits) {
        if (error) *error = "image décodée de taille inattendue";
        return false;
      }
      format.width = crop_w_;
      format.height = crop_h_;
      format.stride = crop_w_;
      format.slice_height = crop_h_;
      format.color_format = output_color();
      format.color_standard = colors_.color_standard;
      format.color_range = colors_.color_range;
      format.color_transfer = colors_.color_transfer;
    } else {
      BYTE* bytes = nullptr;
      DWORD length = 0;
      hr = buffer->Lock(&bytes, nullptr, &length);
      if (FAILED(hr)) return fail(error, "IMFMediaBuffer::Lock a échoué", hr);
      frame.data.assign(bytes, bytes + length);
      buffer->Unlock();
      format.sample_rate = out_rate_ > 0 ? out_rate_ : config_.sample_rate;
      format.channels = out_channels_ > 0 ? out_channels_ : config_.channels;
    }
    if (!format_reported_ || !(format == format_)) {
      format_ = format;
      format_reported_ = true;
      DecodedBuffer change;
      change.format_change = true;
      change.format = format;
      out.push_back(std::move(change));
    }
    if (frame.data.empty()) return true;
    if (gapless_) {
      gapless_->set_format(format.sample_rate, format.channels);
      gapless_->submit(frame.data);  // what it empties still goes out, as on a phone
    }
    out.push_back(std::move(frame));
    return true;
  }

  // The visible area of an NV12 picture, as I420 or as NV12, rows packed.
  void copy_picture(const BYTE* scan0, LONG pitch, std::vector<uint8_t>& out) const {
    const int32_t w = crop_w_, h = crop_h_, cw = (w + 1) / 2, ch = (h + 1) / 2;
    out.resize(size_t(w) * h + size_t(cw) * ch * 2);
    uint8_t* dst = out.data();
    for (int32_t y = 0; y < h; ++y) {
      std::memcpy(dst + size_t(y) * w, scan0 + int64_t(crop_y_ + y) * pitch + crop_x_, size_t(w));
    }
    const BYTE* chroma = scan0 + int64_t(pitch) * frame_h_;
    uint8_t* u = dst + size_t(w) * h;
    if (output_color() == kColorYUV420SemiPlanar) {
      for (int32_t y = 0; y < ch; ++y) {
        std::memcpy(u + size_t(y) * cw * 2, chroma + int64_t(crop_y_ / 2 + y) * pitch + crop_x_, size_t(cw) * 2);
      }
      return;
    }
    uint8_t* v = u + size_t(cw) * ch;
    for (int32_t y = 0; y < ch; ++y) {
      const BYTE* row = chroma + int64_t(crop_y_ / 2 + y) * pitch + crop_x_;
      for (int32_t x = 0; x < cw; ++x) {
        u[size_t(y) * cw + size_t(x)] = row[2 * x];
        v[size_t(y) * cw + size_t(x)] = row[2 * x + 1];
      }
    }
  }

  CodecConfig config_;
  bool video_;
  Com<IMFTransform> mft_;
  bool streaming_ = false;
  std::vector<uint8_t> csd_;
  bool send_csd_ = true;
  bool pending_csd_ = false;  // the codec config buffers queued so far belong together
  OutputFormat format_;
  OutputFormat colors_;  // only its colours: those of the last sequence parameter set
  bool format_reported_ = false;
  std::optional<Gapless> gapless_;  // audio
  int64_t last_pts_us_ = 0;
  int32_t out_rate_ = 0, out_channels_ = 0;
  int32_t frame_w_ = 0, frame_h_ = 0, pitch_ = 0;
  int32_t crop_x_ = 0, crop_y_ = 0, crop_w_ = 0, crop_h_ = 0;
};

}  // namespace

bool decoder_available(const std::string& mime, std::string* why) {
  if (own_decoder(mime)) return true;
  static std::mutex lock;
  static std::map<std::string, std::pair<bool, std::string>> cache;
  std::lock_guard<std::mutex> guard(lock);
  auto it = cache.find(mime);
  if (it == cache.end()) {
    Com<IMFTransform> transform;
    std::string error;
    bool ok = create_transform(mime, transform, &error);
    it = cache.emplace(mime, std::make_pair(ok, error)).first;
  }
  if (why) *why = it->second.second;
  return it->second.first;
}

std::unique_ptr<Decoder> Decoder::create(const CodecConfig& config, std::string* error) {
  if (const auto create_own = own_decoder(config.mime)) return start(create_own, config, error);
  auto decoder = std::make_unique<MfDecoder>(config);
  if (!decoder->init(error)) return nullptr;
  return decoder;
}

#else  // !_WIN32

bool decoder_available(const std::string& mime, std::string* why) {
  if (own_decoder(mime)) return true;
  if (why) *why = "pas de Media Foundation hors de Windows";
  return false;
}

std::unique_ptr<Decoder> Decoder::create(const CodecConfig& config, std::string* error) {
  if (const auto create_own = own_decoder(config.mime)) return start(create_own, config, error);
  if (error) *error = "pas de Media Foundation hors de Windows";
  return nullptr;
}

#endif

}  // namespace aa::bridge::media
