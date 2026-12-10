#pragma once
// The audio decoding MediaPlayer needs (what NuPlayer's extractors and software codecs do on a
// phone), whole files at a time: WAV (WAVExtractor: PCM 8, 16, 24 and 32 bits, 32-bit float) and
// Ogg Vorbis (OggExtractor, then C2SoftVorbisDec on AOSP's Tremolo, libvorbisidec). The result is
// interleaved 16-bit PCM, as both hand it to the audio sink.
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace aa::bridge::media {

struct DecodedAudio {
  uint32_t sample_rate = 0;
  uint32_t channels = 0;
  std::vector<int16_t> pcm;  // interleaved, frames * channels samples
  std::string mime;          // "audio/raw" for WAV, "audio/vorbis"
  size_t frames() const { return channels ? pcm.size() / channels : 0; }
};

// The decoded audio, or false with the reason (French) in *error for a container or codec that
// is not handled (MP3, AAC, Opus, FLAC... : ERROR_UNSUPPORTED for MediaPlayer).
bool decode(std::span<const uint8_t> file, DecodedAudio& out, std::string* error);

}  // namespace aa::bridge::media
