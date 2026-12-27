// The audio decoding of MediaPlayer and SoundPool: see media_decoder.h.
#include "framework-bridge/media_decoder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_extractor.h"

#include <ivorbisfile.h>

namespace aa::bridge::media {

namespace {

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

// WAVExtractor: the "fmt " and "data" chunks of a RIFF/WAVE file; WAVE_FORMAT_PCM (1),
// WAVE_FORMAT_IEEE_FLOAT (3) and WAVE_FORMAT_EXTENSIBLE (0xFFFE) with one of those subformats.
bool decode_wav(std::span<const uint8_t> f, DecodedAudio& out, std::string* error) {
  uint16_t format = 0, channels = 0, bits = 0;
  uint32_t rate = 0;
  const uint8_t* data = nullptr;
  size_t data_size = 0;
  size_t at = 12;
  while (at + 8 <= f.size()) {
    uint32_t size = le32(&f[at + 4]);
    const uint8_t* body = &f[at + 8];
    size_t avail = std::min<size_t>(size, f.size() - at - 8);
    if (std::memcmp(&f[at], "fmt ", 4) == 0 && avail >= 16) {
      format = le16(body);
      channels = le16(body + 2);
      rate = le32(body + 4);
      bits = le16(body + 14);
      if (format == 0xFFFE && avail >= 26) format = le16(body + 24);  // the subformat's GUID starts with it
    } else if (std::memcmp(&f[at], "data", 4) == 0) {
      data = body;
      data_size = avail;
      break;
    }
    at += 8 + size + (size & 1);
  }
  if (!data || channels == 0 || rate == 0) {
    *error = "fichier WAV sans bloc « fmt » ou « data »";
    return false;
  }
  bool pcm = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
  bool fl = format == 3 && bits == 32;
  if (!pcm && !fl) {
    *error = "codage WAV non pris en charge (format " + std::to_string(format) + ", " + std::to_string(bits) + " bits)";
    return false;
  }
  size_t bytes = bits / 8;
  size_t samples = data_size / bytes;
  samples -= samples % channels;
  out.pcm.resize(samples);
  for (size_t i = 0; i < samples; i++) {
    const uint8_t* s = data + i * bytes;
    int32_t v;
    if (fl) {
      float x;
      std::memcpy(&x, s, 4);
      v = int32_t(std::lround(std::clamp(x, -1.0f, 1.0f) * 32767.0f));
    } else if (bits == 8) {
      v = (int32_t(s[0]) - 128) << 8;
    } else if (bits == 16) {
      v = int16_t(le16(s));
    } else if (bits == 24) {
      v = int32_t(uint32_t(s[0]) << 8 | uint32_t(s[1]) << 16 | uint32_t(s[2]) << 24) >> 16;
    } else {
      v = int32_t(le32(s)) >> 16;
    }
    out.pcm[i] = int16_t(v);
  }
  out.sample_rate = rate;
  out.channels = channels;
  out.mime = "audio/raw";
  return true;
}

// Tremolo reads the file from memory (ov_open_callbacks).
struct Memory {
  std::span<const uint8_t> data;
  size_t at = 0;
};

size_t mem_read(void* ptr, size_t size, size_t nmemb, void* source) {
  auto* m = static_cast<Memory*>(source);
  size_t want = size * nmemb;
  size_t n = std::min(want, m->data.size() - m->at);
  std::memcpy(ptr, m->data.data() + m->at, n);
  m->at += n;
  return size ? n / size : 0;
}

int mem_seek(void* source, ogg_int64_t offset, int whence) {
  auto* m = static_cast<Memory*>(source);
  int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? int64_t(m->at) : int64_t(m->data.size());
  int64_t to = base + offset;
  if (to < 0 || to > int64_t(m->data.size())) return -1;
  m->at = size_t(to);
  return 0;
}

int mem_close(void*) { return 0; }

long mem_tell(void* source) { return long(static_cast<Memory*>(source)->at); }

// C2SoftVorbisDec on libvorbisidec: the whole stream, as 16-bit PCM.
bool decode_vorbis(std::span<const uint8_t> f, DecodedAudio& out, std::string* error) {
  Memory m{f, 0};
  OggVorbis_File vf;
  ov_callbacks cb{mem_read, mem_seek, mem_close, mem_tell};
  if (ov_open_callbacks(&m, &vf, nullptr, 0, cb) != 0) {
    *error = "flux Ogg sans Vorbis ni Opus (FLAC… non pris en charge)";
    return false;
  }
  vorbis_info* info = ov_info(&vf, -1);
  if (!info || info->channels < 1 || info->rate <= 0) {
    ov_clear(&vf);
    *error = "en-tête Vorbis invalide";
    return false;
  }
  out.channels = uint32_t(info->channels);
  out.sample_rate = uint32_t(info->rate);
  ogg_int64_t total = ov_pcm_total(&vf, -1);
  if (total > 0) out.pcm.reserve(size_t(total) * out.channels);
  std::vector<char> buffer(16384);
  while (true) {
    int section = 0;
    long n = ov_read(&vf, buffer.data(), int(buffer.size()), &section);
    if (n == 0) break;          // end of stream
    if (n < 0) continue;        // OV_HOLE: a gap in the data, as libvorbisidec's users skip it
    size_t samples = size_t(n) / 2;
    size_t old = out.pcm.size();
    out.pcm.resize(old + samples);
    std::memcpy(out.pcm.data() + old, buffer.data(), samples * 2);
  }
  ov_clear(&vf);
  out.pcm.resize(out.pcm.size() - out.pcm.size() % out.channels);
  out.mime = "audio/vorbis";
  return true;
}

// --- The other files: the extractors of media_extractor.h, then the decoders of MediaCodec
// (media_codec_mf.h), as NuPlayer's GenericSource and its decoder do -------------------------------

constexpr size_t kMaxSamples = size_t(1) << 30;  // 2 GiB: more than three hours of a CD

bool decode_track(std::span<const uint8_t> f, DecodedAudio& out, std::string* error) {
  auto source = std::make_shared<MemorySource>(std::vector<uint8_t>(f.begin(), f.end()));
  Container container;
  if (!open_container(*source, container, error)) return false;
  // GenericSource: the first audio track.
  size_t index = 0;
  while (index < container.tracks.size() && container.tracks[index].mime.rfind("audio/", 0) != 0) ++index;
  if (index == container.tracks.size()) {
    *error = "aucune piste audio";
    return false;
  }
  out.duration_us = container.duration_us();
  Extractor extractor(source, std::move(container));
  const Track& track = extractor.container().tracks[index];
  const auto number = [&](const char* key) -> std::optional<int32_t> {
    const FormatValue* v = track.format.find(key);
    return v ? std::optional<int32_t>(int32_t(v->number)) : std::nullopt;
  };
  CodecConfig config;
  config.mime = track.mime;
  config.sample_rate = number("sample-rate").value_or(0);
  config.channels = number("channel-count").value_or(0);
  config.encoder_delay = number("encoder-delay");
  config.encoder_padding = number("encoder-padding");
  if (const FormatValue* csd = track.format.find("csd-0")) config.csd0 = csd->bytes;
  if (const FormatValue* csd = track.format.find("csd-1")) config.csd1 = csd->bytes;
  if (const FormatValue* csd = track.format.find("csd-2")) config.csd2 = csd->bytes;
  std::string why;
  auto decoder = Decoder::create(config, &why);
  if (!decoder) {
    *error = "pas de décodeur " + track.mime + " : " + why;
    return false;
  }
  if (!extractor.select_track(index)) {
    *error = "piste audio illisible";
    return false;
  }
  out.mime = track.mime;
  out.sample_rate = uint32_t(config.sample_rate);
  out.channels = uint32_t(config.channels);
  std::deque<DecodedBuffer> decoded;
  std::vector<uint8_t> bytes;
  uint32_t empty = 0;
  for (bool ended = false; !ended;) {
    const Sample* sample = nullptr;
    // A track that cannot be read further plays to there: NuPlayerDecoder takes any error for its end.
    ended = extractor.current(nullptr, &sample) != Extractor::Status::kOk || !read_sample(*source, track, *sample, bytes) ||
            (bytes.empty() && ++empty > kMaxEmptySamples);
    if (ended ? !decoder->queue({}, 0, kFlagEndOfStream, decoded, &why)
              : !decoder->queue(bytes, sample->time_us, 0, decoded, &why)) {
      *error = track.mime + " : " + why;
      // The sound a phone plays before it stops on the error.
      if (out.pcm.empty()) return false;
      ended = true;
    }
    for (const DecodedBuffer& b : decoded) {
      if (b.format_change) {
        out.sample_rate = uint32_t(b.format.sample_rate);
        out.channels = uint32_t(b.format.channels);
      } else if (b.data.size() >= 2) {
        const size_t at = out.pcm.size();
        // A few bytes of FLAC may stand for a second of silence.
        if (at > kMaxSamples) {
          *error = track.mime + " : son trop long";
          return false;
        }
        out.pcm.resize(at + b.data.size() / 2);
        std::memcpy(out.pcm.data() + at, b.data.data(), b.data.size() / 2 * 2);
      }
    }
    decoded.clear();
    extractor.advance();
  }
  if (out.channels == 0 || out.sample_rate == 0) {
    *error = track.mime + " : format de sortie inconnu";
    return false;
  }
  return true;
}

// An Ogg file whose first packet is an OpusHead.
bool starts_opus(std::span<const uint8_t> f) {
  constexpr size_t kPageHeader = 27;
  if (f.size() < kPageHeader || f.size() < kPageHeader + f[26] + 8) return false;
  return std::memcmp(f.data() + kPageHeader + f[26], "OpusHead", 8) == 0;
}

}  // namespace

bool decode(std::span<const uint8_t> file, DecodedAudio& out, std::string* error) {
  out = DecodedAudio{};
  if (file.size() >= 12 && std::memcmp(file.data(), "RIFF", 4) == 0 && std::memcmp(file.data() + 8, "WAVE", 4) == 0) {
    return decode_wav(file, out, error);
  }
  if (file.size() >= 4 && std::memcmp(file.data(), "OggS", 4) == 0 && !starts_opus(file)) return decode_vorbis(file, out, error);
  return decode_track(file, out, error);
}

}  // namespace aa::bridge::media
