#pragma once
// The audio decoding MediaPlayer needs (what NuPlayer's extractors and software codecs do on a
// phone), whole files at a time: WAV (WAVExtractor: PCM 8, 16, 24 and 32 bits, 32-bit float), Ogg
// Vorbis (OggExtractor, then C2SoftVorbisDec on AOSP's Tremolo, libvorbisidec) and MP3
// (MP3Extractor's framing: ID3v2 skipped, Layer III frames, the Xing/Info frame left out; then
// C2SoftMp3Dec on PacketVideo's decoder, libstagefright_mp3dec: frames without their main data
// play as silence, the decoder's 529 samples of delay trimmed at the start and added as silence
// at the end). The result is interleaved 16-bit PCM, as they hand it to the audio sink. Not done:
// the encoder delay and padding of a LAME tag.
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
