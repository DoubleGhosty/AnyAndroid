#pragma once
// FLAC, for MediaExtractor, MediaCodec and MediaPlayer: a decoder written here from RFC 9639 (frames
// of every blocking strategy; constant, verbatim, fixed and linear predictor subframes; Rice
// partitions of both kinds with their escapes; wasted bits; left/side, side/right and mid/side;
// CRC-8 and CRC-16; streams of 4 to 32 bits), behind what AOSP makes of it at android-17.0.0_r1:
// - FLACExtractor (media/module/extractors/flac/FLACExtractor.cpp) decodes the file itself: its track is
//   audio/raw, 16 bits a sample whatever the file has (it keeps float for the media server alone),
//   a frame at a time, and a seek leads to the very sample whatever its mode;
// - c2.android.flac.decoder (media/codec2/components/flac/C2SoftFlacDec.cpp over
//   media/module/codecs/flac/dec/FLACDecoder.cpp) takes the frames an application has: "fLaC" and the
//   metadata blocks first, in csd-0 or the first buffer, then a frame a buffer; 16-bit or float.
// Both take 8, 16, 24 and 32 bits alone, and refuse a frame that is not what STREAMINFO says.
//
// Of a broken file, both do what libFLAC 1.5 does behind them (its stream_decoder.c: read_frame_,
// frame_sync_, process_single, seek_to_absolute_sample_). A frame that is wrong (a CRC, a reserved
// value, samples that do not fit) is no frame, and the next one is looked for right behind its sync
// code. When that one shows that samples are missing since the last frame given, libFLAC writes
// silence first; but both writeCallback take one block a call and refuse the second. So:
// - the extractor's track ends with the last good frame before the hole, for good: the decoder is
//   ABORTED, and a seek fails too, until the track is selected again. Damage before the first frame,
//   or behind one of less than 16 samples (the rest of a frame a seek led into may be one), is only
//   skipped. A seek that finds no frame with its sample is the end for good as well (SEEK_ERROR).
// - the codec gives an empty buffer for a unit without a whole frame, and for every one after it
//   until flush (END_OF_STREAM); a unit cut within a frame's header, or one behind missing samples,
//   is an error.
// Left out: more than twenty reserved frames in a row, which end a seek at a time that depends on
// libFLAC's read buffer; that buffer also makes the codec look for a frame of more than 8 KiB from
// elsewhere than behind its sync code.
// Neither checks the MD5 of the sound; flac_md5_matches does.
//
// Not done: FLAC in Ogg, in MP4 (fLaC) and in Matroska.
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

// The STREAMINFO block (RFC 9639, 8.2).
struct FlacInfo {
  uint32_t min_block = 0, max_block = 0;  // samples of a channel
  uint32_t min_frame = 0, max_frame = 0;  // bytes, 0: unknown
  uint32_t sample_rate = 0;
  uint32_t channels = 0;
  uint32_t bits = 0;
  uint64_t total = 0;  // 0: unknown
  std::array<uint8_t, 16> md5{};
};
// Its 34 bytes.
FlacInfo parse_flac_info(const uint8_t* block);

struct FlacFrame {
  uint64_t offset = 0;  // in the file
  uint32_t size = 0;    // bytes; those looked at when there is no frame
  uint32_t resume = 0;  // when there is none, how many bytes on the next one is looked for
  uint32_t block = 0;
  uint32_t sample_rate = 0;
  uint32_t channels = 0;  // 0 when there was not even a header
  uint32_t bits = 0;
  uint64_t first = 0;  // the number of its first sample
  std::vector<int32_t> samples;  // a channel after another
};
// kCut: the data ends before the frame; kCutHeader: before the end of its header.
enum class FlacResult { kFrame, kNoFrame, kCut, kCutHeader };

// Where a sync code is in `data` from `from` on, or its first byte at the very end; data.size() when
// there is none.
size_t next_flac_sync(std::span<const uint8_t> data, size_t from);
// The frame that starts with `data`; kNoFrame when none does, or it is wrong. An `info` of zeros is a
// STREAMINFO that is not known.
FlacResult decode_flac_frame(std::span<const uint8_t> data, const FlacInfo& info, FlacFrame& frame);

// What both check of a frame: a block no longer than STREAMINFO's longest, and its rate, channels and
// bits.
bool flac_frame_fits(const FlacFrame& frame, const FlacInfo& info);
// 8, 16, 24 or 32 bits.
bool flac_bits_allowed(uint32_t bits);
// copyTo16Signed and copyToFloat: the channels interleaved, little-endian.
std::vector<uint8_t> flac_pcm(const FlacFrame& frame, bool as_float);

// FLACParser and FLACSource, but for where they stand (FlacCursor).
class FlacStream {
 public:
  enum class Status { kOk, kEndOfStream };

  // The next frame, or from the sample at `seek_us` on (negative: no seek).
  Status read(ByteSource& source, FlacCursor& cursor, int64_t seek_us, Sample& sample) const;
  // The same as decoded; false at the end.
  bool next(ByteSource& source, FlacCursor& cursor, FlacFrame& frame) const;
  const FlacInfo& info() const { return info_; }

 private:
  friend bool open_flac(ByteSource& source, uint64_t offset, Container& out, std::string* error);

  // process_single: the next frame from the cursor on; false at the end. `effort` grows with what
  // was looked at for nothing: a hostile file is left there.
  bool next(ByteSource& source, FlacCursor& cursor, uint64_t& effort, FlacFrame& frame) const;
  // seek_to_absolute_sample_: the frame `target` is in, or the end for good.
  bool seek(ByteSource& source, FlacCursor& cursor, uint64_t target, FlacFrame& frame) const;

  struct SeekPoint {
    uint64_t sample = 0, offset = 0;  // from the first frame on
    uint32_t samples = 0;
  };
  std::vector<SeekPoint> seek_table_;
  FlacInfo info_;
  uint64_t first_frame_ = 0;  // its offset
};

// SniffFLAC, behind the ID3v2 tags: whether these eight bytes start a FLAC file.
bool is_flac(const uint8_t* head);

// FLACExtractor over the file at `offset`. False with the reason (French) when it finds no track.
bool open_flac(ByteSource& source, uint64_t offset, Container& out, std::string* error);

// Whether the sound of an open file is the one its STREAMINFO tells the MD5 of; nothing when it
// tells none.
std::optional<bool> flac_md5_matches(ByteSource& source, const Track& track);

// c2.android.flac.decoder.
std::unique_ptr<Decoder> create_flac_decoder(const CodecConfig& config);

}  // namespace aa::bridge::media
