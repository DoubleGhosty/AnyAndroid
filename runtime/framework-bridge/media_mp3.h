#pragma once
// MP3 for MediaExtractor (media_extractor.h) and MediaCodec (media_codec_mf.h), after AOSP's sources
// at android-17.0.0_r1.
//
// - The extractor is MP3Extractor's (media/module/extractors/mp3: MP3Extractor.cpp, XINGSeeker.cpp,
//   VBRISeeker.cpp; ID3.cpp for the iTunSMPB comment; GetMPEGAudioFrameSize of avc_utils.cpp). The
//   frames are found as they are read: opening a file reads its beginning only, and there is no table
//   of samples (Track::samples stays empty). A seek goes where the Xing or VBRI table says, else
//   where the bit rate says; MP3Source looks at none of the three seek modes.
// - The decoder is C2SoftMp3Dec (media/codec2/components/mp3) on libstagefright_mp3dec, then the
//   SkipCutBuffer CCodec puts behind an audio decoder whose format has encoder-delay or
//   encoder-padding. It does not need Media Foundation.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

// What the header of an MPEG audio frame says (GetMPEGAudioFrameSize).
struct MpegAudioFrame {
  uint32_t size = 0;  // in bytes, its header included
  uint32_t sample_rate = 0;
  uint32_t channels = 0;
  uint32_t bitrate = 0;  // kbit/s
  uint32_t samples = 0;  // per channel
  uint32_t layer = 0;    // 1 to 3
};

// False when `header` (big endian) starts no frame, or one of "free" bit rate.
bool parse_mpeg_audio_header(uint32_t header, MpegAudioFrame& frame);

// An MP3 track: MP3Source, but for where it stands (Mp3Cursor).
class Mp3Stream {
 public:
  enum class Status { kOk, kEndOfStream, kError };

  Mp3Cursor start() const;
  // The frame at `cursor`, which moves past it, or first where `seek_us` leads (negative: no seek).
  Status read(ByteSource& source, Mp3Cursor& cursor, int64_t seek_us, Sample& sample) const;

 private:
  friend bool open_mp3(ByteSource& source, Container& out, std::string* error);

  enum class Table { kNone, kXing, kVbri };

  bool read_xing(ByteSource& source, int64_t frame_position);
  bool read_vbri(ByteSource& source, int64_t position);
  bool duration(int64_t& us) const;
  bool offset_for_time(int64_t& time_us, int64_t& position) const;

  int64_t first_frame_ = 0;
  uint32_t header_ = 0;  // every frame's, but for the bits kMask leaves out
  int32_t bitrate_ = 0;  // bit/s

  Table table_ = Table::kNone;
  int64_t table_duration_us_ = -1;
  int64_t table_base_ = 0;  // where the table's first entry starts
  int32_t encoder_delay_ = 0, encoder_padding_ = 0;
  int32_t xing_bytes_ = 0;
  std::vector<uint8_t> xing_toc_;  // 99 entries, or none
  std::vector<uint32_t> vbri_segments_;
};

// MP3Extractor's sniffing and constructor. False with the reason (French) when it does not take the
// source. A stream lost right after its Xing or VBRI frame gives a container without a track or a
// type, as there.
bool open_mp3(ByteSource& source, Container& out, std::string* error);

// c2.android.mp3.decoder.
std::unique_ptr<Decoder> create_mp3_decoder(const CodecConfig& config);

}  // namespace aa::bridge::media
