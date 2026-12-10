// WAV and Ogg Vorbis decoding for MediaPlayer: see media_decoder.h.
#include "framework-bridge/media_decoder.h"

#include <algorithm>
#include <cmath>
#include <cstring>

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

}  // namespace

bool decode(std::span<const uint8_t> file, DecodedAudio& out, std::string* error) {
  out = DecodedAudio{};
  if (file.size() >= 12 && std::memcmp(file.data(), "RIFF", 4) == 0 && std::memcmp(file.data() + 8, "WAVE", 4) == 0) {
    return decode_wav(file, out, error);
  }
  if (file.size() >= 4 && std::memcmp(file.data(), "OggS", 4) == 0) return decode_vorbis(file, out, error);
  if (file.size() >= 3 && (std::memcmp(file.data(), "ID3", 3) == 0 || (file[0] == 0xFF && (file[1] & 0xE0) == 0xE0))) {
    *error = "MP3 non pris en charge";
  } else {
    *error = "format de fichier audio non reconnu";
  }
  return false;
}

}  // namespace aa::bridge::media
