#pragma once
// The audio decoding MediaPlayer and SoundPool need (what NuPlayer's extractors and software codecs do
// on a phone), whole files at a time: WAV (WAVExtractor: PCM 8, 16, 24 and 32 bits, 32-bit float), Ogg
// Vorbis (OggExtractor, then C2SoftVorbisDec on AOSP's Tremolo, libvorbisidec); and by the extractors
// of media_extractor.h, then MediaCodec's decoders (media_codec_mf.h), as NuPlayer does: MP3 (media_mp3.h),
// Opus in Ogg (media_opus.h), AAC in MP4/M4A or ADTS (with Media Foundation; an MP4's first audio track) and FLAC (FLACExtractor
// decodes it: media_flac.h). MP3 and AAC lose the encoder's delay and padding that a LAME tag, an
// iTunSMPB comment or an edit list gives. The result is interleaved 16-bit PCM, as they hand it to the
// audio sink. A decoder that fails on the way leaves what is before: a phone plays it, then says
// MEDIA_ERROR, which is not said here.
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace aa::bridge::media {

struct DecodedAudio {
  uint32_t sample_rate = 0;
  uint32_t channels = 0;
  std::vector<int16_t> pcm;  // interleaved, frames * channels samples
  std::string mime;          // "audio/raw" for WAV and FLAC, "audio/vorbis", "audio/opus", "audio/mpeg", "audio/mp4a-latm"
  std::optional<int64_t> duration_us;  // Container::duration_us (-1: the file does not say); not looked at for all
  size_t frames() const { return channels ? pcm.size() / channels : 0; }
};

// The decoded audio, or false with the reason (French) in *error for a container or codec that
// is not handled (FLAC in Ogg..., AAC without Media Foundation: ERROR_UNSUPPORTED for MediaPlayer).
bool decode(std::span<const uint8_t> file, DecodedAudio& out, std::string* error);

}  // namespace aa::bridge::media
