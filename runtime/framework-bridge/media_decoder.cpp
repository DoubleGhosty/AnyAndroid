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
#include "framework-bridge/media_flac.h"

#include <ivorbisfile.h>
#include <pvmp3decoder_api.h>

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
    *error = "flux Ogg sans Vorbis (Opus, FLAC… non pris en charge)";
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

// --- MP3 (MP3Extractor's framing, C2SoftMp3Dec on libstagefright_mp3dec) ------------------------

// The length of the MPEG audio Layer III frame whose header starts at p (GetMPEGAudioFrameSize),
// with its sampling rate; 0 when it is not one.
size_t mp3_frame_size(const uint8_t* p, uint32_t* rate) {
  uint32_t h = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  if ((h & 0xffe00000u) != 0xffe00000u) return 0;
  uint32_t version = (h >> 19) & 3;  // 0: MPEG 2.5, 2: MPEG 2, 3: MPEG 1
  uint32_t layer = (h >> 17) & 3;    // 1: Layer III
  uint32_t bitrate_index = (h >> 12) & 0xf, rate_index = (h >> 10) & 3, padding = (h >> 9) & 1;
  if (version == 1 || layer != 1 || bitrate_index == 0 || bitrate_index == 15 || rate_index == 3) return 0;
  static const uint32_t kRates[3] = {44100, 48000, 32000};
  static const uint32_t kV1[15] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
  static const uint32_t kV2[15] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
  uint32_t sr = kRates[rate_index] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
  uint32_t kbps = version == 3 ? kV1[bitrate_index] : kV2[bitrate_index];
  *rate = sr;
  return (version == 3 ? 144000 : 72000) * kbps / sr + padding;
}

bool decode_mp3(std::span<const uint8_t> f, DecodedAudio& out, std::string* error) {
  size_t at = 0;
  // An ID3v2 tag first: its size (syncsafe) and its footer (MP3Extractor's resync).
  while (f.size() >= at + 10 && std::memcmp(f.data() + at, "ID3", 3) == 0) {
    size_t size = size_t(f[at + 6] & 0x7f) << 21 | size_t(f[at + 7] & 0x7f) << 14 | size_t(f[at + 8] & 0x7f) << 7 |
                  size_t(f[at + 9] & 0x7f);
    at += 10 + size + ((f[at + 5] & 0x10) ? 10 : 0);
  }
  std::vector<uint8_t> mem(pvmp3_decoderMemRequirements());
  tPVMP3DecoderExternal cfg{};
  cfg.equalizerType = flat;
  cfg.crcEnabled = false;
  pvmp3_InitDecoder(&cfg, mem.data());
  std::vector<int16_t> frame(4608);
  bool first = true;
  uint32_t rate = 0, channels = 0;
  while (at + 4 <= f.size()) {
    uint32_t frame_rate = 0;
    size_t size = mp3_frame_size(f.data() + at, &frame_rate);
    if (size == 0 || at + size > f.size()) {  // not a frame start: resynchronise on the next byte
      at++;
      continue;
    }
    if (first) {
      first = false;
      // A Xing or Info frame carries the stream's table, not audio (MP3Extractor's XINGSeeker).
      const uint8_t* body = f.data() + at;
      bool xing = false;
      for (size_t o : {size_t(13), size_t(21), size_t(36)}) {
        if (o + 4 <= size && (std::memcmp(body + o, "Xing", 4) == 0 || std::memcmp(body + o, "Info", 4) == 0)) xing = true;
      }
      if (xing) {
        at += size;
        continue;
      }
    }
    cfg.pInputBuffer = const_cast<uint8_t*>(f.data() + at);
    cfg.inputBufferCurrentLength = int32_t(f.size() - at);
    cfg.inputBufferMaxLength = 0;
    cfg.inputBufferUsedLength = 0;
    cfg.outputFrameSize = int32_t(frame.size());
    cfg.pOutputBuffer = frame.data();
    ERROR_CODE err = pvmp3_framedecoder(&cfg, mem.data());
    if (err != NO_DECODING_ERROR) {
      if (err != NO_ENOUGH_MAIN_DATA_ERROR && err != SIDE_INFO_ERROR) {
        if (out.pcm.empty()) {
          *error = "flux MP3 invalide (erreur " + std::to_string(int(err)) + ")";
          return false;
        }
        break;  // C2_CORRUPTED: the stream ends here
      }
      // Recoverable: the frame plays as silence (C2SoftMp3Dec).
      uint32_t samples = (cfg.version == 0 ? 1152u : 576u) * std::max<uint32_t>(channels, 1);
      out.pcm.insert(out.pcm.end(), samples, 0);
      at += size;
      continue;
    }
    rate = uint32_t(cfg.samplingRate);
    channels = uint32_t(cfg.num_channels);
    out.pcm.insert(out.pcm.end(), frame.begin(), frame.begin() + cfg.outputFrameSize);
    at += cfg.inputBufferUsedLength > 0 ? size_t(cfg.inputBufferUsedLength) : size;
  }
  if (rate == 0 || channels == 0) {
    *error = "aucune trame MP3 décodable";
    return false;
  }
  // kPVMP3DecoderDelay: 529 samples trimmed at the start, as many of silence added at the end.
  constexpr size_t kDelay = 529;
  size_t trim = std::min(out.pcm.size(), kDelay * channels);
  out.pcm.erase(out.pcm.begin(), out.pcm.begin() + long(trim));
  out.pcm.insert(out.pcm.end(), kDelay * channels, 0);
  out.pcm.resize(out.pcm.size() - out.pcm.size() % channels);
  out.sample_rate = rate;
  out.channels = channels;
  out.mime = "audio/mpeg";
  return true;
}


// --- The other files: the extractors of media_extractor.h, then the decoders of MediaCodec
// (media_codec_mf.h), as NuPlayer's GenericSource and its decoder do -------------------------------

constexpr size_t kMaxSamples = size_t(1) << 30;  // 2 GiB: more than three hours of a CD

bool decode_track(std::span<const uint8_t> f, DecodedAudio& out, std::string* error) {
  auto source = std::make_shared<MemorySource>(std::vector<uint8_t>(f.begin(), f.end()));
  Container container;
  if (!open_container(*source, container, error)) return false;
  // GenericSource: the first audio track; another kind of audio is not decoded here.
  size_t index = 0;
  while (index < container.tracks.size() && container.tracks[index].mime.rfind("audio/", 0) != 0) ++index;
  if (index == container.tracks.size()) {
    *error = "aucune piste audio";
    return false;
  }
  out.duration_us = container.duration_us();
  Extractor extractor(source, std::move(container));
  const Track& track = extractor.container().tracks[index];
  if (track.mime != "audio/mp4a-latm" && !track.flac) {
    *error = "piste audio " + track.mime + " non prise en charge";
    return false;
  }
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
      return false;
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

// SniffFLAC: behind the ID3v2 tags.
bool starts_flac(std::span<const uint8_t> f) {
  while (f.size() >= 10 && std::memcmp(f.data(), "ID3", 3) == 0) {
    const size_t size = 10 + (size_t(f[6] & 0x7F) << 21 | size_t(f[7] & 0x7F) << 14 | size_t(f[8] & 0x7F) << 7 | size_t(f[9] & 0x7F));
    f = f.subspan(std::min(size, f.size()));
  }
  return f.size() >= 10 && is_flac(f.data());
}

}  // namespace

bool decode(std::span<const uint8_t> file, DecodedAudio& out, std::string* error) {
  out = DecodedAudio{};
  if (file.size() >= 12 && std::memcmp(file.data(), "RIFF", 4) == 0 && std::memcmp(file.data() + 8, "WAVE", 4) == 0) {
    return decode_wav(file, out, error);
  }
  if (file.size() >= 4 && std::memcmp(file.data(), "OggS", 4) == 0) return decode_vorbis(file, out, error);
  // MP4 (M4A) by its first box, ADTS by its syncword (layer 0, which MP3 frames never have).
  static const char* const kBoxes[] = {"ftyp", "moov", "mdat", "free", "skip", "wide"};
  for (const char* box : kBoxes) {
    if (file.size() >= 8 && std::memcmp(file.data() + 4, box, 4) == 0) return decode_track(file, out, error);
  }
  if (starts_flac(file)) return decode_track(file, out, error);
  if (file.size() >= 2 && file[0] == 0xFF && (file[1] & 0xF6) == 0xF0) return decode_track(file, out, error);
  if (file.size() >= 4 && (std::memcmp(file.data(), "ID3", 3) == 0 || (file[0] == 0xFF && (file[1] & 0xE0) == 0xE0))) {
    return decode_mp3(file, out, error);
  } else {
    *error = "format de fichier audio non reconnu";
  }
  return false;
}

}  // namespace aa::bridge::media
