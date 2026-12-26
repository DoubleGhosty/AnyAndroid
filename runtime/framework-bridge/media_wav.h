#pragma once
// WAV for MediaExtractor (media_extractor.h): WAVExtractor of AOSP at android-17.0.0_r1
// (media/module/extractors/wav/WAVExtractor.cpp), PCM of 8, 16, 24 and 32 bits and 32-bit float,
// plain or WAVE_FORMAT_EXTENSIBLE. The samples come out as 16-bit PCM, 32 KiB of the file at a time,
// whatever it holds: it keeps float for the media server alone (shouldExtractorOutputFloat).
//
// As there: a chunk larger than what the header leaves refuses the file, chunks of an odd size have
// no padding, `data` is as long as it says even if the file ends before, and a seek goes to
// the very frame whatever its mode.
//
// Refused here, where AOSP opens them: A-law, mu-law and MS-GSM, which have no decoder in this
// project. c2.android.raw.decoder, for these samples, is at the end.
#include <cstdint>
#include <memory>
#include <string>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

// WAVSource, but for where it stands: a position in `data`, zero at first.
class WavStream {
 public:
  enum class Status { kOk, kEndOfStream, kError };

  // The frames at `position`, which moves past them, or first where `seek_us` leads (negative: no
  // seek).
  Status read(ByteSource& source, int64_t& position, int64_t seek_us, Sample& sample) const;

 private:
  friend bool open_wav(ByteSource& source, Container& out, std::string* error);

  bool read_format(ByteSource& source, uint64_t offset, std::string* error);

  uint16_t format_ = 0;  // kPcm, kFloat...
  uint16_t channels_ = 0;
  uint16_t bits_ = 0;
  uint32_t rate_ = 0;
  uint32_t mask_ = 0;
  uint64_t offset_ = 0;  // of the data
  uint32_t size_ = 0;
};

// Whether a file that starts with these twelve bytes is WAVExtractor's.
bool is_wav(const uint8_t* head);

// WAVExtractor::init. False with the reason (French) when it finds no track.
bool open_wav(ByteSource& source, Container& out, std::string* error);

// c2.android.raw.decoder (media/codec2/components/raw/C2SoftRawDec.cpp): the buffers as they come, in
// the format's "pcm-encoding".
std::unique_ptr<Decoder> create_raw_decoder(const CodecConfig& config);

}  // namespace aa::bridge::media
