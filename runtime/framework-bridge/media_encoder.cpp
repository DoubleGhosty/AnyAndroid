// The list of the encoders behind MediaCodec, and those of Media Foundation (media_encoder.h).
#include "framework-bridge/media_encoder.h"

#include "framework-bridge/media_amr.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include "framework-bridge/media_foundation.h"

#include <codecapi.h>
#include <strmif.h>
#endif

namespace aa::bridge::media {

const std::vector<CodecDescription>& encoder_descriptions() {
  // The names and aliases of media_codecs_google_c2_audio.xml and media_codecs_google_c2_video.xml.
  static const std::vector<CodecDescription> list = {
      {"c2.android.aac.encoder", "OMX.google.aac.encoder", "audio/mp4a-latm"},
      {"c2.android.amrnb.encoder", "OMX.google.amrnb.encoder", "audio/3gpp"},
      {"c2.android.avc.encoder", "OMX.google.h264.encoder", "video/avc"},
      {"c2.android.hevc.encoder", nullptr, "video/hevc"},
  };
  return list;
}

bool is_encoder(const CodecDescription& codec) {
  const auto& list = encoder_descriptions();
  return std::any_of(list.begin(), list.end(), [&](const CodecDescription& d) { return &d == &codec; });
}

Format encoded_format(const OutputFormat& f) {
  Format out;
  out.set_string("mime", f.encoded_mime);
  if (f.audio) {
    out.set_int32("sample-rate", f.sample_rate);
    out.set_int32("channel-count", f.channels);
    if (f.encoded_mime == "audio/mp4a-latm") out.set_int32("profile", 2);  // AACObjectLC
  } else {
    out.set_int32("width", f.width);
    out.set_int32("height", f.height);
    out.set_int32("frame-rate", int32_t(f.frame_rate + 0.5f));
    if (f.profile) out.set_int32("profile", f.profile);
    if (f.level) out.set_int32("level", f.level);
    if (f.color_standard) out.set_int32("color-standard", f.color_standard);
    if (f.color_range) out.set_int32("color-range", f.color_range);
    if (f.color_transfer) out.set_int32("color-transfer", f.color_transfer);
  }
  out.set_int32("bitrate", f.bitrate);
  out.set_int32("max-bitrate", f.bitrate);
  if (f.encoded_mime != "audio/3gpp") out.set_int32("bitrate-mode", f.bitrate_mode);  // C2SoftAmrNbEnc has none
  if (!f.csd0.empty()) out.set_buffer("csd-0", f.csd0);
  if (!f.csd1.empty()) out.set_buffer("csd-1", f.csd1);
  return out;
}

Format raw_format(const EncoderConfig& c) {
  Format out;
  if (c.mime.rfind("audio/", 0) == 0) {
    out.set_string("mime", "audio/raw");
    out.set_int32("sample-rate", c.sample_rate);
    out.set_int32("channel-count", c.channels);
    out.set_int32("pcm-encoding", c.pcm_encoding);
    out.set_int32("max-input-size", encoder_input_size(c));
    return out;
  }
  out.set_string("mime", "video/raw");
  out.set_int32("width", c.width);
  out.set_int32("height", c.height);
  out.set_int32("stride", c.width);
  out.set_int32("slice-height", c.height);
  out.set_int32("color-format", c.color_format ? c.color_format : kColorYUV420Planar);
  out.set_int32("frame-rate", int32_t(c.frame_rate + 0.5f));
  if (c.color_standard) out.set_int32("color-standard", c.color_standard);
  if (c.color_range) out.set_int32("color-range", c.color_range);
  if (c.color_transfer) out.set_int32("color-transfer", c.color_transfer);
  return out;
}

std::optional<EncoderConfig> encoder_config(const std::string& mime, const EncoderRequest& request, std::string* why) {
  const auto missing = [&](std::string_view key) {
    if (request.has(key)) return false;
    if (why) *why = "« " + std::string(key) + " » manque, qu'un encodeur demande";
    return true;
  };
  const auto refused = [&](const std::string& what) -> std::optional<EncoderConfig> {
    if (why) *why = what;
    return std::nullopt;
  };
  EncoderConfig c;
  c.mime = mime;
  c.bitrate = std::max(request.int32("bitrate"), 0);
  if (request.has("bitrate-mode")) c.bitrate_mode = request.int32("bitrate-mode");
  if (mime.rfind("audio/", 0) == 0) {
    if (missing("sample-rate") || missing("channel-count") || missing("bitrate")) return std::nullopt;
    c.sample_rate = request.int32("sample-rate");
    c.channels = request.int32("channel-count");
    if (request.has("pcm-encoding")) c.pcm_encoding = request.int32("pcm-encoding");
    if (c.pcm_encoding < 2 || c.pcm_encoding > 4) return refused("échantillons PCM de codage " + std::to_string(c.pcm_encoding));
    if (mime != "audio/mp4a-latm") return c;
    // AACObjectLC (2) or none: C2SoftAacEnc has the others, this encoder does not.
    const int32_t profile = request.has("aac-profile") ? request.int32("aac-profile") : request.has("profile") ? request.int32("profile") : 0;
    if (profile != 0 && profile != 2) return refused("profil AAC " + std::to_string(profile) + " : l'encodeur n'a qu'AAC LC");
    return c;
  }
  if (missing("width") || missing("height")) return std::nullopt;
  if (c.bitrate_mode == kBitrateModeCq) {
    if (missing("quality")) return std::nullopt;
    c.bitrate_mode = kBitrateModeVbr;  // a mode the component does not have changes nothing
  } else if (missing("bitrate")) {
    return std::nullopt;
  }
  if (missing("i-frame-interval") || missing("frame-rate")) return std::nullopt;
  if (request.int32("prepend-sps-pps-to-idr-frames") != 0) return refused("en-têtes devant chaque image clé");
  c.width = request.int32("width");
  c.height = request.int32("height");
  c.color_format = request.int32("color-format");
  static constexpr int32_t kColors[] = {0, kColorYUV420Planar, kColorYUV420PackedPlanar, kColorYUV420SemiPlanar, kColorYUV420PackedSemiPlanar,
                                        kColorYUV420Flexible, kColorSurface};
  if (std::find(std::begin(kColors), std::end(kColors), c.color_format) == std::end(kColors)) {
    return refused("format de couleur " + std::to_string(c.color_format));
  }
  c.frame_rate = float(request.number("frame-rate"));
  c.key_interval_s = float(request.number("i-frame-interval"));
  c.profile = request.int32("profile");
  c.color_standard = request.int32("color-standard");
  c.color_range = request.int32("color-range");
  c.color_transfer = request.int32("color-transfer");
  return c;
}

int32_t encoder_input_size(const EncoderConfig& config) {
  if (config.mime.rfind("audio/", 0) == 0) {
    // CCodecBufferChannel converts the samples: its buffers are as much larger.
    if (config.mime == "audio/3gpp") return 8192 * (config.pcm_encoding == 4 ? 2 : 1);
    return 1024 * (config.pcm_encoding == 4 ? 4 : 2) * std::clamp(config.channels, 1, 8);
  }
  const int64_t w = std::clamp(config.width, 0, 8192), h = std::clamp(config.height, 0, 8192);
  return int32_t(w * h + (w + 1) / 2 * ((h + 1) / 2) * 2);
}

void append_pcm16(std::vector<uint8_t>& pcm, std::span<const uint8_t> data, int32_t pcm_encoding) {
  if (pcm_encoding == 2) {
    pcm.insert(pcm.end(), data.begin(), data.end());
    return;
  }
  const size_t size = pcm_encoding == 4 ? 4 : 1;
  for (size_t i = 0; i + size <= data.size(); i += size) {
    int32_t v = 0;
    if (size == 1) {
      v = (int32_t(data[i]) - 128) * 256;
    } else {
      float f;
      std::memcpy(&f, &data[i], 4);
      v = std::isnan(f) ? 0 : int32_t(std::lround(std::clamp(f, -1.0f, 1.0f) * 32768.0f));
      v = std::min(v, 32767);
    }
    pcm.push_back(uint8_t(v & 0xFF));
    pcm.push_back(uint8_t((v >> 8) & 0xFF));
  }
}

#ifdef _WIN32
namespace {

// The HEVC extension's encoder leaves the MMX registers in use on the thread that called it, which breaks
// every x87 computation after it (long double, printf's %f): they are given back after each call.
struct GiveBackMmx {
  GiveBackMmx() = default;
  GiveBackMmx(const GiveBackMmx&) = delete;
  GiveBackMmx& operator=(const GiveBackMmx&) = delete;
  ~GiveBackMmx() {
#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
    __asm__ volatile("emms");
#endif
  }
};

bool fail(std::string* error, const char* what, HRESULT hr) {
  if (error) *error = std::string(what) + " : HRESULT " + hresult(hr);
  return false;
}

bool create_transform(const std::string& mime, Com<IMFTransform>& out, std::string* error) {
  const MfApi& api = mf();
  if (!api.ok) {
    if (error) *error = api.error;
    return false;
  }
  const bool audio = mime == "audio/mp4a-latm";
  MFT_REGISTER_TYPE_INFO output{audio ? MFMediaType_Audio : MFMediaType_Video, MFVideoFormat_H264};
  if (audio) output.guidSubtype = MFAudioFormat_AAC;
  if (mime == "video/hevc") output.guidSubtype = MFVideoFormat_HEVC;
  IMFActivate** activates = nullptr;
  UINT32 count = 0;
  // Synchronous ones only: a graphics card's encoder is asynchronous, and works in video memory.
  HRESULT hr = api.enum_ex(audio ? MFT_CATEGORY_AUDIO_ENCODER : MFT_CATEGORY_VIDEO_ENCODER,
                           MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &output,
                           &activates, &count);
  if (FAILED(hr) || count == 0) {
    if (activates) CoTaskMemFree(activates);
    if (FAILED(hr)) return fail(error, "MFTEnumEx a échoué", hr);
    if (error) *error = "aucun encodeur Media Foundation pour " + mime;
    return false;
  }
  hr = E_FAIL;
  for (UINT32 i = 0; i < count; ++i) {
    if (FAILED(hr) && !out) hr = activates[i]->ActivateObject(IID_PPV_ARGS(out.out()));
    activates[i]->Release();
  }
  CoTaskMemFree(activates);
  if (FAILED(hr) || !out) return fail(error, "ActivateObject a échoué", hr);
  return true;
}

// One transform that takes a sample and gives the encoded ones.
class Session {
 public:
  struct Unit {
    std::vector<uint8_t> bytes;
    bool clean_point = false;
  };

  ~Session() { close(); }

  bool open(const std::string& mime, std::string* error) {
    close();
    return create_transform(mime, mft_, error);
  }
  void close() {
    const GiveBackMmx give_back;  // an encoder let go in the middle of its work ends here
    if (streaming_) {
      mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
      mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    }
    streaming_ = false;
    mft_.reset();
  }
  void begin() {
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    streaming_ = true;
  }
  bool streaming() const { return streaming_; }
  IMFTransform* get() const { return mft_.get(); }

  // `fill` writes the `size` bytes of the sample.
  template <typename Fill>
  bool encode(size_t size, int64_t time_100ns, int64_t duration_100ns, const Fill& fill, std::vector<Unit>& out,
              std::string* error) {
    const MfApi& api = mf();
    Com<IMFSample> sample;
    Com<IMFMediaBuffer> buffer;
    HRESULT hr = api.create_sample(sample.out());
    if (FAILED(hr)) return fail(error, "MFCreateSample a échoué", hr);
    hr = api.create_memory_buffer(DWORD(size), buffer.out());
    if (FAILED(hr)) return fail(error, "MFCreateMemoryBuffer a échoué", hr);
    BYTE* bytes = nullptr;
    hr = buffer->Lock(&bytes, nullptr, nullptr);
    if (FAILED(hr)) return fail(error, "IMFMediaBuffer::Lock a échoué", hr);
    fill(bytes);
    buffer->Unlock();
    buffer->SetCurrentLength(DWORD(size));
    sample->AddBuffer(buffer.get());
    sample->SetSampleTime(time_100ns);
    sample->SetSampleDuration(duration_100ns);
    hr = mft_->ProcessInput(0, sample.get(), 0);
    if (hr == MF_E_NOTACCEPTING) {
      if (!drain(out, error)) return false;
      hr = mft_->ProcessInput(0, sample.get(), 0);
    }
    if (FAILED(hr)) return fail(error, "ProcessInput a échoué", hr);
    return drain(out, error);
  }

  // What the encoder still holds; it then takes nothing more until it is opened again.
  bool finish(std::vector<Unit>& out, std::string* error) {
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    mft_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    return drain(out, error);
  }

 private:
  bool drain(std::vector<Unit>& out, std::string* error) {
    const MfApi& api = mf();
    for (int guard = 0; guard < 4096; ++guard) {
      MFT_OUTPUT_STREAM_INFO info{};
      HRESULT hr = mft_->GetOutputStreamInfo(0, &info);
      if (FAILED(hr)) return fail(error, "GetOutputStreamInfo a échoué", hr);
      const bool provided = info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES);
      Com<IMFSample> sample;
      if (!provided) {
        Com<IMFMediaBuffer> buffer;
        if (FAILED(hr = api.create_sample(sample.out())) ||
            FAILED(hr = api.create_memory_buffer(info.cbSize ? info.cbSize : DWORD(1 << 20), buffer.out()))) {
          return fail(error, "allocation de l'échantillon de sortie", hr);
        }
        sample->AddBuffer(buffer.get());
      }
      MFT_OUTPUT_DATA_BUFFER output{};
      output.pSample = sample.get();
      DWORD status = 0;
      hr = mft_->ProcessOutput(0, 1, &output, &status);
      if (output.pEvents) output.pEvents->Release();
      if (provided && output.pSample) sample.adopt(output.pSample);
      if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return true;
      if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
        Com<IMFMediaType> type;
        if (FAILED(hr = mft_->GetOutputAvailableType(0, 0, type.out())) || FAILED(hr = mft_->SetOutputType(0, type.get(), 0))) {
          return fail(error, "changement de format de l'encodeur", hr);
        }
        continue;
      }
      if (FAILED(hr)) return fail(error, "ProcessOutput a échoué", hr);
      if (!sample) continue;
      Com<IMFMediaBuffer> buffer;
      if (FAILED(hr = sample->ConvertToContiguousBuffer(buffer.out()))) return fail(error, "ConvertToContiguousBuffer a échoué", hr);
      BYTE* bytes = nullptr;
      DWORD length = 0;
      if (FAILED(hr = buffer->Lock(&bytes, nullptr, &length))) return fail(error, "IMFMediaBuffer::Lock a échoué", hr);
      Unit unit;
      unit.bytes.assign(bytes, bytes + length);
      buffer->Unlock();
      UINT32 clean = 0;
      unit.clean_point = SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &clean)) && clean;
      if (!unit.bytes.empty()) out.push_back(std::move(unit));
    }
    if (error) *error = "ProcessOutput ne s'arrête pas";
    return false;
  }

  Com<IMFTransform> mft_;
  bool streaming_ = false;
};

// --- AAC --------------------------------------------------------------------------------------------

constexpr int32_t kAacFrame = 1024;
// C2SoftAacEnc's delay (FDK's DELAY_AAC: a block, and its block switching's look-ahead of 576 samples). This
// encoder has none, and so spoils the first block, which a decoder has nothing to overlap with (measured:
// some 500 samples lost): the same silence before the sound gives a phone's delay, and the whole sound.
constexpr int32_t kAacDelay = kAacFrame + 576;

struct AacType {
  int32_t rate = 0, channels = 0, bitrate = 0;
};

// An output type of the encoder that is AAC LC in raw access units; false for the others (HE-AAC, ADTS).
bool read_aac_type(IMFMediaType* type, AacType& out) {
  UINT32 rate = 0, channels = 0, bytes = 0, payload = 0, level = 0;
  if (FAILED(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) || FAILED(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) ||
      FAILED(type->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &bytes))) {
    return false;
  }
  if (SUCCEEDED(type->GetUINT32(MF_MT_AAC_PAYLOAD_TYPE, &payload)) && payload != 0) return false;
  // audioProfileLevelIndication (ISO 14496-3 table 1.14): 0x28 to 0x2B is the AAC Profile.
  if (SUCCEEDED(type->GetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, &level)) && (level < 0x28 || level > 0x2B)) return false;
  out = {int32_t(rate), int32_t(channels), int32_t(bytes * 8)};
  return true;
}

// The type for `rate` and `channels` whose bitrate is the nearest to `bitrate`.
bool find_aac_type(IMFTransform* mft, int32_t rate, int32_t channels, int32_t bitrate, Com<IMFMediaType>& best) {
  int64_t distance = INT64_MAX;
  for (DWORD i = 0; i < 4096; ++i) {
    Com<IMFMediaType> type;
    if (FAILED(mft->GetOutputAvailableType(0, i, type.out()))) break;
    AacType t;
    if (!read_aac_type(type.get(), t) || t.rate != rate || t.channels != channels) continue;
    const int64_t d = std::llabs(int64_t(t.bitrate) - bitrate);
    if (d >= distance) continue;
    distance = d;
    type->AddRef();
    best.adopt(type.get());
  }
  return bool(best);
}

class AacEncoder final : public Encoder {
 public:
  explicit AacEncoder(const EncoderConfig& config) : config_(config) {
    if (config_.bitrate <= 0) config_.bitrate = 64000;
    config_.bitrate = std::clamp(config_.bitrate, 8000, 960000);  // C2SoftAacEnc's range
  }

  bool init(std::string* error) { return open(error); }

  OutputFormat initial_format() const override {
    OutputFormat f;
    f.encoded_mime = config_.mime;
    f.sample_rate = config_.sample_rate;
    f.channels = config_.channels;
    f.bitrate = config_.bitrate;
    f.bitrate_mode = config_.bitrate_mode;
    return f;
  }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    const GiveBackMmx give_back;
    if (flags & kFlagCodecConfig) return true;
    const bool eos = flags & kFlagEndOfStream;
    if (!session_.streaming() && !open(error)) return false;
    if (!described_) describe(pts_us, out);
    // C2SoftAacEnc::process: an input before the end of the last one is moved there; one after it by more
    // than kTimestampToleranceUs starts the count of samples again.
    if (last_end_us_ && pts_us < *last_end_us_) pts_us = *last_end_us_;
    if (!data.empty() || eos) {
      if (first_ || pts_us - last_end_us_.value_or(pts_us) > 5) {
        samples_ = 0;
        anchor_us_ = pts_us;
        first_ = false;
      }
      last_end_us_ = pts_us + int64_t(data.size() / sample_size()) * 1000000 / config_.channels / config_.sample_rate;
    }
    fed_ = fed_ || !data.empty();
    append_pcm16(pcm_, data, config_.pcm_encoding);
    const size_t frame = size_t(kAacFrame) * 2 * size_t(config_.channels);
    std::vector<Session::Unit> units;
    size_t at = 0;
    bool ok = true;
    for (; ok && pcm_.size() - at >= frame; at += frame) ok = encode(pcm_.data() + at, frame, units, error);
    pcm_.erase(pcm_.begin(), pcm_.begin() + std::ptrdiff_t(at));
    if (ok && eos) {
      if (fed_) {
        if (!pcm_.empty()) {
          pcm_.resize(frame, 0);
          ok = encode(pcm_.data(), frame, units, error);
        }
        ok = ok && session_.finish(units, error);
      }
      pcm_.clear();
      session_.close();  // it takes nothing after its end: the next input starts anew
    }
    for (Session::Unit& unit : units) {
      DecodedBuffer b;
      b.pts_us = anchor_us_ + samples_ * 1000000 / config_.sample_rate;
      samples_ += kAacFrame;
      b.data = std::move(unit.bytes);
      out.push_back(std::move(b));
    }
    if (!ok) return false;
    if (eos) {
      if (units.empty()) {
        DecodedBuffer end;
        end.pts_us = pts_us;
        out.push_back(std::move(end));
      }
      out.back().eos = true;
      first_ = true;
      last_end_us_.reset();
    }
    return true;
  }

  void flush() override {
    const GiveBackMmx give_back;
    session_.close();
    pcm_.clear();
    described_ = false;
    first_ = true;
    last_end_us_.reset();
  }

  void request_key_frame() override {}
  void set_bitrate(int32_t) override {}  // "video-bitrate" is not an audio encoder's

 private:
  size_t sample_size() const { return config_.pcm_encoding == 4 ? 4 : config_.pcm_encoding == 3 ? 1 : 2; }

  bool open(std::string* error) {
    const GiveBackMmx give_back;
    if (!session_.open(config_.mime, error)) return false;
    Com<IMFMediaType> output;
    if (!find_aac_type(session_.get(), config_.sample_rate, config_.channels, config_.bitrate, output)) {
      if (error) {
        *error = "l'encodeur AAC ne prend pas " + std::to_string(config_.sample_rate) + " Hz avec " +
                 std::to_string(config_.channels) + " canaux";
      }
      return false;
    }
    Com<IMFMediaType> input;
    HRESULT hr = mf().create_media_type(input.out());
    if (FAILED(hr)) return fail(error, "MFCreateMediaType a échoué", hr);
    const UINT32 block = UINT32(config_.channels) * 2;
    input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    input->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    input->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, UINT32(config_.sample_rate));
    input->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, UINT32(config_.channels));
    input->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    input->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, block);
    input->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, UINT32(config_.sample_rate) * block);
    if (FAILED(hr = session_.get()->SetInputType(0, input.get(), 0))) return fail(error, "SetInputType a échoué", hr);
    if (FAILED(hr = session_.get()->SetOutputType(0, output.get(), 0))) return fail(error, "SetOutputType a échoué", hr);
    // HEAACWAVEINFO after its WAVEFORMATEX (12 bytes), then the AudioSpecificConfig.
    Com<IMFMediaType> current;
    std::array<UINT8, 256> user{};
    UINT32 length = 0;
    if (FAILED(hr = session_.get()->GetOutputCurrentType(0, current.out())) ||
        FAILED(hr = current->GetBlob(MF_MT_USER_DATA, user.data(), UINT32(user.size()), &length)) || length < 14) {
      return fail(error, "AudioSpecificConfig de l'encodeur illisible", hr);
    }
    asc_.assign(user.begin() + 12, user.begin() + length);
    session_.begin();
    frames_in_ = 0;
    fed_ = false;
    pcm_.assign(size_t(kAacDelay) * 2 * size_t(config_.channels), 0);
    return true;
  }

  void describe(int64_t pts_us, std::deque<DecodedBuffer>& out) {
    described_ = true;
    DecodedBuffer format;
    format.format_change = true;
    format.format = initial_format();
    format.format.csd0 = asc_;
    out.push_back(std::move(format));
    DecodedBuffer csd;
    csd.data = asc_;
    csd.pts_us = pts_us;
    csd.flags = kFlagCodecConfig;
    out.push_back(std::move(csd));
  }

  bool encode(const uint8_t* pcm, size_t size, std::vector<Session::Unit>& units, std::string* error) {
    const int64_t time = frames_in_ * kAacFrame * 10000000 / config_.sample_rate;
    ++frames_in_;
    return session_.encode(size, time, int64_t(kAacFrame) * 10000000 / config_.sample_rate,
                           [&](BYTE* to) { std::memcpy(to, pcm, size); }, units, error);
  }

  EncoderConfig config_;
  Session session_;
  std::vector<uint8_t> asc_;
  std::vector<uint8_t> pcm_;  // less than an access unit
  bool described_ = false;
  bool fed_ = false;          // the session has had a sound
  int64_t frames_in_ = 0;  // of the session
  // The times of C2SoftAacEnc.
  bool first_ = true;
  int64_t anchor_us_ = 0;
  int64_t samples_ = 0;  // encoded since the anchor
  std::optional<int64_t> last_end_us_;
};

// --- H.264 and HEVC ---------------------------------------------------------------------------------

// Splits an Annex B stream: the NAL units without their start codes.
std::vector<std::span<const uint8_t>> nal_units(std::span<const uint8_t> s) {
  std::vector<std::span<const uint8_t>> units;
  size_t start = SIZE_MAX;
  const auto add = [&](size_t end) {
    if (start == SIZE_MAX) return;
    while (end > start && s[end - 1] == 0) --end;  // trailing_zero_8bits, and a 4-byte start code's first
    if (end > start) units.push_back(s.subspan(start, end - start));
  };
  for (size_t i = 0; i + 2 < s.size();) {
    if (s[i] == 0 && s[i + 1] == 0 && s[i + 2] == 1) {
      add(i);
      start = i += 3;
    } else {
      ++i;
    }
  }
  add(s.size());
  return units;
}

void append_nal(std::vector<uint8_t>& to, std::span<const uint8_t> nal) {
  static constexpr uint8_t kStart[] = {0, 0, 0, 1};
  to.insert(to.end(), std::begin(kStart), std::end(kStart));
  to.insert(to.end(), nal.begin(), nal.end());
}

// Where the byte `index` of a NAL unit is, emulation prevention bytes (00 00 03) not counted; its size past its end.
size_t nal_position(std::span<const uint8_t> nal, size_t index) {
  int zeros = 0;
  for (size_t i = 0; i < nal.size(); ++i) {
    if (zeros >= 2 && nal[i] == 3) {
      zeros = 0;
      continue;
    }
    zeros = nal[i] == 0 ? zeros + 1 : 0;
    if (index-- == 0) return i;
  }
  return nal.size();
}

uint8_t nal_byte(std::span<const uint8_t> nal, size_t index) {
  const size_t at = nal_position(nal, index);
  return at < nal.size() ? nal[at] : 0;
}

// general_level_idc in HEVC's VPS and SPS: the twelfth byte of profile_tier_level, which six bytes (three in
// the SPS) come before.
size_t hevc_level_index(bool vps) { return vps ? 17 : 14; }

// CodecProfileLevel's constants for a sequence parameter set.
void read_profile(bool hevc, std::span<const uint8_t> sps, OutputFormat& format) {
  if (hevc) {
    static constexpr std::pair<int, int32_t> kLevels[] = {{30, 0x1},    {60, 0x4},     {63, 0x10},    {90, 0x40},   {93, 0x100},
                                                          {120, 0x400}, {123, 0x1000}, {150, 0x4000}, {153, 0x10000}};
    const int level = nal_byte(sps, hevc_level_index(false));
    format.profile = (nal_byte(sps, 3) & 0x1F) == 2 ? 2 : 1;  // Main10, Main
    format.level = 0;
    for (const auto& [idc, constant] : kLevels) {
      if (level == idc) format.level = constant;
    }
    return;
  }
  static constexpr std::pair<int, int32_t> kLevels[] = {{10, 0x1},   {11, 0x4},    {12, 0x8},    {13, 0x10},   {20, 0x20},
                                                        {21, 0x40},  {22, 0x80},   {30, 0x100},  {31, 0x200},  {32, 0x400},
                                                        {40, 0x800}, {41, 0x1000}, {42, 0x2000}, {50, 0x4000}, {51, 0x8000}};
  const int profile = nal_byte(sps, 1), constraints = nal_byte(sps, 2), level = nal_byte(sps, 3);
  format.profile = profile == 66 ? (constraints & 0x40 ? 0x10000 : 1) : profile == 77 ? 2 : profile == 100 ? 8 : 0;
  format.level = 0;
  for (const auto& [idc, constant] : kLevels) {
    if (level == idc) format.level = constant;
  }
}

HRESULT set_value(ICodecAPI* api, const GUID& key, UINT32 value) {
  VARIANT v;
  VariantInit(&v);
  v.vt = VT_UI4;
  v.ulVal = value;
  return api->SetValue(&key, &v);
}

HRESULT set_flag(ICodecAPI* api, const GUID& key, bool value) {
  VARIANT v;
  VariantInit(&v);
  v.vt = VT_BOOL;
  v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
  return api->SetValue(&key, &v);
}

// IID_ICodecAPI, which is in no library this program links with.
constexpr GUID kCodecApi = {0x901db4c7, 0x31ce, 0x41a2, {0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda}};

constexpr int32_t kMinPicture = 34;  // measured: these encoders refuse 32 x 32

class VideoEncoder final : public Encoder {
 public:
  explicit VideoEncoder(const EncoderConfig& config) : config_(config), hevc_(config.mime == "video/hevc") {
    if (config_.bitrate <= 0) config_.bitrate = 64000;
    config_.bitrate = std::max(config_.bitrate, 4096);  // C2SoftAvcEnc::BitrateSetter
    if (!(config_.frame_rate > 0)) config_.frame_rate = 1;
  }

  bool init(std::string* error) {
    const EncoderLimits& limits = encoder_limits(config_.mime);
    const int32_t w = config_.width, h = config_.height;
    if (w < limits.min_width || w > limits.max_width || h < limits.min_height || h > limits.max_height || (w | h) & 1) {
      if (error) *error = "image de " + std::to_string(w) + " x " + std::to_string(h) + " hors des tailles de l'encodeur";
      return false;
    }
    return open(error);
  }

  OutputFormat initial_format() const override {
    OutputFormat f;
    f.audio = false;
    f.encoded_mime = config_.mime;
    f.width = config_.width;
    f.height = config_.height;
    f.bitrate = config_.bitrate;
    f.bitrate_mode = config_.bitrate_mode;
    f.frame_rate = config_.frame_rate;
    f.color_standard = config_.color_standard;
    f.color_range = config_.color_range;
    f.color_transfer = config_.color_transfer;
    return f;
  }

  bool queue(std::span<const uint8_t> data, int64_t pts_us, uint32_t flags, std::deque<DecodedBuffer>& out,
             std::string* error) override {
    const GiveBackMmx give_back;
    if (flags & kFlagCodecConfig) return true;
    const size_t before = out.size();
    if (!data.empty()) {
      std::vector<Session::Unit> units;
      if (reopen_) {
        // The pictures of the session before come out first (there are none: one comes out for each in).
        if (session_.streaming() && !session_.finish(units, error)) return false;
        if (!deliver(units, out, error)) return false;
        units.clear();
      }
      if ((reopen_ || !session_.streaming()) && !open(error)) return false;
      times_.push_back(pts_us);
      if (key_wanted_) {
        if (codec_) set_value(codec_.get(), CODECAPI_AVEncVideoForceKeyFrame, 1);
        key_wanted_ = false;
      }
      // The encoder's clock must go forward, whatever the application's does.
      const int64_t period = std::max<int64_t>(1, std::llround(10000000.0 / double(config_.frame_rate)));
      int64_t time = std::clamp<int64_t>(pts_us, 0, INT64_MAX / 20) * 10;
      if (time <= last_time_) time = last_time_ + 1;
      last_time_ = time;
      const size_t size = size_t(encoder_input_size(config_));
      if (!session_.encode(size, time, period, [&](BYTE* to) { copy_picture(data, to); }, units, error)) return false;
      if (!deliver(units, out, error)) return false;
    }
    if (flags & kFlagEndOfStream) {
      std::vector<Session::Unit> units;
      if (session_.streaming()) {
        if (!session_.finish(units, error) || !deliver(units, out, error)) return false;
        session_.close();
      }
      // On the last picture when it came with the end; otherwise alone.
      if (out.size() == before || data.empty()) {
        DecodedBuffer end;
        end.pts_us = pts_us;
        out.push_back(std::move(end));
      }
      out.back().eos = true;
    }
    return true;
  }

  void flush() override {
    const GiveBackMmx give_back;
    // The next picture is then a key frame, which a decoder flushed too can start from.
    session_.close();
    times_.clear();
    last_time_ = -1;
  }

  void request_key_frame() override { key_wanted_ = true; }
  void take_nv12() override { config_.color_format = kColorYUV420SemiPlanar; }

  void set_bitrate(int32_t bits_per_second) override {
    const GiveBackMmx give_back;
    bits_per_second = std::max(bits_per_second, 4096);
    if (bits_per_second == config_.bitrate) return;
    config_.bitrate = bits_per_second;
    // The HEVC encoder accepts a new rate and keeps the old one (measured): it starts again, on a key frame.
    if (hevc_ || !codec_ || FAILED(set_value(codec_.get(), CODECAPI_AVEncCommonMeanBitRate, UINT32(bits_per_second)))) {
      reopen_ = true;
    } else {
      set_value(codec_.get(), CODECAPI_AVEncCommonMaxBitRate, peak());
    }
  }

 private:
  UINT32 peak() const { return UINT32(std::min<int64_t>(int64_t(config_.bitrate) * 3 / 2, INT32_MAX)); }

  void describe_picture(IMFMediaType* type) const {
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    type->SetUINT64(MF_MT_FRAME_SIZE, (UINT64(UINT32(config_.width)) << 32) | UINT32(config_.height));
    const double rate = std::clamp(double(config_.frame_rate), 0.001, 1000.0);
    type->SetUINT64(MF_MT_FRAME_RATE, (UINT64(UINT32(std::llround(rate * 1000))) << 32) | 1000u);
    type->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, (UINT64(1) << 32) | 1u);
    // What the application says of its colours goes into the stream (video_signal_type).
    if (config_.color_range) type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, config_.color_range == 1 ? MFNominalRange_0_255 : MFNominalRange_16_235);
    switch (config_.color_standard) {
      case 1:
        type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        break;
      case 2:
        type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601);
        type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT470_2_SysBG);
        break;
      case 4:
        type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601);
        type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_SMPTE170M);
        break;
      default: break;
    }
    if (config_.color_transfer == 3) type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
  }

  bool open(std::string* error) {
    reopen_ = false;
    codec_.reset();
    if (!session_.open(config_.mime, error)) return false;
    IMFTransform* mft = session_.get();
    if (SUCCEEDED(mft->QueryInterface(kCodecApi, reinterpret_cast<void**>(codec_.out())))) {
      set_value(codec_.get(), CODECAPI_AVEncCommonRateControlMode,
                config_.bitrate_mode == kBitrateModeCbr ? eAVEncCommonRateControlMode_CBR : eAVEncCommonRateControlMode_PeakConstrainedVBR);
      set_value(codec_.get(), CODECAPI_AVEncCommonMeanBitRate, UINT32(config_.bitrate));
      if (config_.bitrate_mode != kBitrateModeCbr) set_value(codec_.get(), CODECAPI_AVEncCommonMaxBitRate, peak());
      if (!hevc_) set_value(codec_.get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0);
      set_value(codec_.get(), CODECAPI_AVEncMPVGOPSize, key_period());
      set_flag(codec_.get(), CODECAPI_AVLowLatencyMode, true);
    }
    const MfApi& api = mf();
    Com<IMFMediaType> output, input;
    HRESULT hr;
    if (FAILED(hr = api.create_media_type(output.out())) || FAILED(hr = api.create_media_type(input.out()))) {
      return fail(error, "MFCreateMediaType a échoué", hr);
    }
    describe_picture(output.get());
    output->SetGUID(MF_MT_SUBTYPE, hevc_ ? MFVideoFormat_HEVC : MFVideoFormat_H264);
    output->SetUINT32(MF_MT_AVG_BITRATE, UINT32(config_.bitrate));
    // Main for H.264 only when it is asked for, as C2SoftAvcEnc; its other profiles are Baseline.
    output->SetUINT32(MF_MT_MPEG2_PROFILE, hevc_ ? 1u : config_.profile == 2 ? 77u : 66u);
    if (hevc_) output->SetUINT32(MF_MT_MPEG2_LEVEL, hevc_level());
    if (FAILED(hr = mft->SetOutputType(0, output.get(), 0))) return fail(error, "SetOutputType a échoué", hr);
    describe_picture(input.get());
    input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    if (FAILED(hr = mft->SetInputType(0, input.get(), 0))) return fail(error, "SetInputType a échoué", hr);
    session_.begin();
    return true;
  }

  // The lowest level_idc that the pictures and the rate fit in (ISO 23008-2 tables A.8 and A.9, main tier).
  UINT32 hevc_level() const {
    struct Limit {
      UINT32 idc;
      double samples, samples_per_second, bitrate;
    };
    static constexpr Limit kLimits[] = {{30, 36864, 552960, 128e3},      {60, 122880, 3686400, 1500e3},     {63, 245760, 7372800, 3000e3},
                                        {90, 552960, 16588800, 6000e3},  {93, 983040, 33177600, 10000e3},   {120, 2228224, 66846720, 12000e3},
                                        {123, 2228224, 133693440, 20000e3}};
    const double samples = double(config_.width) * config_.height;
    for (const Limit& l : kLimits) {
      if (samples <= l.samples && samples * double(config_.frame_rate) <= l.samples_per_second && config_.bitrate <= l.bitrate) return l.idc;
    }
    return 150;
  }

  // C2SoftAvcEnc::getSyncFramePeriod_l, in pictures.
  UINT32 key_period() const {
    if (config_.key_interval_s < 0) return 1u << 30;  // only the first
    const double period = double(config_.key_interval_s) * double(config_.frame_rate);
    return UINT32(std::clamp(period + 0.5, 1.0, double(1u << 30)));
  }

  // The application's picture (I420 or NV12, rows packed) as the encoder's NV12.
  void copy_picture(std::span<const uint8_t> from, BYTE* to) const {
    const size_t luma = size_t(config_.width) * size_t(config_.height), size = luma * 3 / 2;
    const bool nv12 = semi_planar(config_.color_format);
    if (nv12 || from.size() < size) {
      // A buffer that is not a whole picture: black for the rest.
      const size_t have = std::min(from.size(), nv12 ? size : luma);
      std::memcpy(to, from.data(), have);
      if (have < luma) std::memset(to + have, 16, luma - have);
      if (have < size) std::memset(to + std::max(have, luma), 128, size - std::max(have, luma));
      return;
    }
    std::memcpy(to, from.data(), luma);
    const uint8_t* u = from.data() + luma;
    const uint8_t* v = u + luma / 4;
    BYTE* uv = to + luma;
    for (size_t i = 0; i < luma / 4; ++i) uv[2 * i] = u[i], uv[2 * i + 1] = v[i];
  }

  bool parameter_set(std::span<const uint8_t> nal) const {
    if (hevc_) return ((nal[0] >> 1) & 0x3F) >= 32 && ((nal[0] >> 1) & 0x3F) <= 34;
    return (nal[0] & 0x1F) == 7 || (nal[0] & 0x1F) == 8;
  }
  bool delimiter(std::span<const uint8_t> nal) const { return hevc_ ? ((nal[0] >> 1) & 0x3F) == 35 : (nal[0] & 0x1F) == 9; }

  // The HEVC extension writes a tenth of the level asked for (6 for 60), which is no level: the right one
  // instead, in the VPS and the SPS (a set with its 4-byte start code).
  void correct_level(std::vector<uint8_t>& set) const {
    const int type = (set[4] >> 1) & 0x3F;
    if (type != 32 && type != 33) return;
    const size_t at = 4 + nal_position(std::span<const uint8_t>(set).subspan(4), hevc_level_index(type == 32));
    if (at < set.size() && set[at] < 30) set[at] = uint8_t(hevc_level());
  }

  bool deliver(std::vector<Session::Unit>& units, std::deque<DecodedBuffer>& out, std::string* error) {
    for (Session::Unit& unit : units) {
      DecodedBuffer b;
      if (!times_.empty()) {
        b.pts_us = times_.front();
        times_.pop_front();
      }
      bool key = unit.clean_point;
      std::vector<uint8_t> sets;
      std::vector<std::vector<uint8_t>> each;
      size_t sps = 0;
      b.data.reserve(unit.bytes.size());
      for (const auto nal : nal_units(unit.bytes)) {
        if (delimiter(nal)) continue;
        if (parameter_set(nal)) {
          std::vector<uint8_t>& set = each.emplace_back();
          append_nal(set, nal);
          if (hevc_) correct_level(set);
          sets.insert(sets.end(), set.begin(), set.end());
          if ((hevc_ ? ((nal[0] >> 1) & 0x3F) == 33 : (nal[0] & 0x1F) == 7)) sps = each.size() - 1;
          continue;
        }
        if (!hevc_ && (nal[0] & 0x1F) == 5) key = true;
        append_nal(b.data, nal);
      }
      if (!sets.empty() && sets != sets_) {
        if (!sets_.empty()) {
          // A set that changes in the stream (a new rate's) stays with its picture.
          b.data.insert(b.data.begin(), sets.begin(), sets.end());
        } else {
          DecodedBuffer format;
          format.format_change = true;
          format.format = initial_format();
          read_profile(hevc_, std::span<const uint8_t>(each[sps]).subspan(4), format.format);
          if (hevc_) {
            format.format.csd0 = sets;
          } else {
            format.format.csd0 = each.front();
            if (each.size() > 1) format.format.csd1 = each[1];
          }
          out.push_back(std::move(format));
          DecodedBuffer csd;
          csd.data = sets;
          csd.pts_us = b.pts_us;
          csd.flags = kFlagCodecConfig;
          out.push_back(std::move(csd));
        }
        sets_ = std::move(sets);
      }
      if (sets_.empty()) {
        if (error) *error = "l'encodeur ne donne pas ses jeux de paramètres";
        return false;
      }
      b.flags = key ? kFlagKeyFrame : 0;
      out.push_back(std::move(b));
    }
    return true;
  }

  EncoderConfig config_;
  bool hevc_;
  Session session_;
  Com<ICodecAPI> codec_;
  std::vector<uint8_t> sets_;  // the parameter sets last given
  std::deque<int64_t> times_;  // of the pictures in the encoder: they come out in order
  int64_t last_time_ = -1;
  bool key_wanted_ = false;
  bool reopen_ = false;
};

EncoderLimits read_aac_limits() {
  EncoderLimits limits;
  Com<IMFTransform> mft;
  if (!create_transform("audio/mp4a-latm", mft, nullptr)) return limits;
  const auto add = [](std::vector<int32_t>& to, int32_t value) {
    if (std::find(to.begin(), to.end(), value) == to.end()) to.push_back(value);
  };
  // C2SoftAacEnc's rates and channels, those of them this encoder has.
  static constexpr int32_t kRates[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000};
  limits.min_bitrate = INT_MAX;
  for (DWORD i = 0; i < 4096; ++i) {
    Com<IMFMediaType> type;
    if (FAILED(mft->GetOutputAvailableType(0, i, type.out()))) break;
    AacType t;
    if (!read_aac_type(type.get(), t) || t.channels > 6 || std::find(std::begin(kRates), std::end(kRates), t.rate) == std::end(kRates)) continue;
    add(limits.sample_rates, t.rate);
    add(limits.channel_counts, t.channels);
    limits.min_bitrate = std::min(limits.min_bitrate, t.bitrate);
    limits.max_bitrate = std::max(limits.max_bitrate, t.bitrate);
  }
  std::sort(limits.sample_rates.begin(), limits.sample_rates.end());
  std::sort(limits.channel_counts.begin(), limits.channel_counts.end());
  return limits;
}

// Whether a short encoding gives something: a listed encoder may not start (a missing licence, no GPU).
bool try_encoder(const std::string& mime, std::string* error) {
  EncoderConfig config;
  config.mime = mime;
  std::vector<uint8_t> input;
  if (mime == "audio/mp4a-latm") {
    const EncoderLimits& limits = encoder_limits(mime);
    if (limits.sample_rates.empty()) {
      if (error) *error = mf().ok ? "aucun format AAC LC" : mf().error;
      return false;
    }
    config.sample_rate = limits.sample_rates.back();
    config.channels = limits.channel_counts.front();
    config.bitrate = 64000;
  } else {
    config.width = config.height = 64;
    config.bitrate = 64000;
    config.frame_rate = 10;
  }
  input.assign(size_t(encoder_input_size(config)), 0);
  const auto encoder = Encoder::create(config, error);
  std::deque<DecodedBuffer> out;
  if (!encoder || !encoder->queue(input, 0, kFlagEndOfStream, out, error)) return false;
  const bool gave = std::any_of(out.begin(), out.end(), [](const DecodedBuffer& b) { return !b.data.empty() && !(b.flags & kFlagCodecConfig); });
  if (!gave && error) *error = "l'encodeur ne donne rien";
  return gave;
}

}  // namespace

const EncoderLimits& encoder_limits(const std::string& mime) {
  static const EncoderLimits none;
  if (mime == "audio/3gpp") return amr_encoder_limits();
  if (mime == "audio/mp4a-latm") {
    static const EncoderLimits aac = read_aac_limits();
    return aac;
  }
  // media_codecs_google_c2_video.xml's, from the smallest picture these encoders take.
  static const EncoderLimits avc{{}, {}, 1, 12000000, kMinPicture, 2048, kMinPicture, 2048};
  static const EncoderLimits hevc{{}, {}, 1, 10000000, kMinPicture, 512, kMinPicture, 512};
  return mime == "video/avc" ? avc : mime == "video/hevc" ? hevc : none;
}

bool encoder_available(const std::string& mime, std::string* why) {
  if (mime == "audio/3gpp") return true;
  static std::mutex lock;
  static std::map<std::string, std::pair<bool, std::string>> cache;
  std::lock_guard<std::mutex> guard(lock);
  auto it = cache.find(mime);
  if (it == cache.end()) {
    std::string error;
    const bool ok = try_encoder(mime, &error);
    it = cache.emplace(mime, std::make_pair(ok, error)).first;
  }
  if (why) *why = it->second.second;
  return it->second.first;
}

std::unique_ptr<Encoder> Encoder::create(const EncoderConfig& config, std::string* error) {
  if (config.mime == "audio/3gpp") return create_amr_encoder(config, error);
  if (config.mime == "audio/mp4a-latm") {
    auto encoder = std::make_unique<AacEncoder>(config);
    if (encoder->init(error)) return encoder;
  } else if (config.mime == "video/avc" || config.mime == "video/hevc") {
    const GiveBackMmx give_back;
    auto encoder = std::make_unique<VideoEncoder>(config);
    if (encoder->init(error)) return encoder;
  } else if (error) {
    *error = "aucun encodeur pour " + config.mime;
  }
  return nullptr;
}

#else  // !_WIN32

const EncoderLimits& encoder_limits(const std::string& mime) {
  static const EncoderLimits none;
  return mime == "audio/3gpp" ? amr_encoder_limits() : none;
}

bool encoder_available(const std::string& mime, std::string* why) {
  if (mime == "audio/3gpp") return true;
  if (why) *why = "pas de Media Foundation hors de Windows";
  return false;
}

std::unique_ptr<Encoder> Encoder::create(const EncoderConfig& config, std::string* error) {
  if (config.mime == "audio/3gpp") return create_amr_encoder(config, error);
  if (error) *error = "pas de Media Foundation hors de Windows";
  return nullptr;
}

#endif

}  // namespace aa::bridge::media
