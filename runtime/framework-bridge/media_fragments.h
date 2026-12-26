#pragma once
// Fragmented MP4 for MediaExtractor (media_extractor.h): what MPEG4Extractor and MPEG4Source make of
// moof boxes at android-17.0.0_r1 (media/module/extractors/mp4/MPEG4Extractor.cpp: init, parseChunk,
// parseTrackFragmentHeader, parseTrackFragmentRun, fragmentedRead). A file is fragmented when a moof
// comes before the first mdat; its samples are then those of the moofs alone, one fragment read at
// a time.
//
// As there, whatever ISO 14496-12 says:
// - tfdt is not looked at: the time of a sample is the sum of the durations before it, from zero, or
//   from the segment a seek went to; it wraps at 32 bits of the media's timescale;
// - of a trex only the default duration counts; a size or flags come from the tfhd or the trun, and
//   the defaults a tfhd gave hold until another gives new ones;
// - a trun without data offset goes on where the former one ended, from 0 for the first of a traf;
// - the first sample of a fragment, and no other, is a sync sample, whatever the flags say;
// - seekTo goes to a segment of the sidx, and to the start of the file without one;
// - a fragment without a sample of the track ends its stream; one that cannot be read, or a sample
//   the file ends in, is an error, after which only a seek goes on.
//
// Not done: encrypted tracks (senc, saiz, saio and the pssh boxes).
#include <cstdint>
#include <optional>
#include <vector>

#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

// A reference of a sidx.
struct Segment {
  uint32_t size = 0;
  uint32_t duration_us = 0;
};

// MPEG4Extractor::parseSegmentIndex: the references of a sidx's body, added to `segments`, and their
// whole duration; false when it is malformed.
bool parse_sidx(std::span<const uint8_t> body, std::vector<Segment>& segments, uint64_t* duration_us);

// MPEG4Source over fragments, but for where it stands (FragmentCursor).
class FragmentStream {
 public:
  enum class Status { kOk, kEndOfStream, kError };

  uint32_t track_id = 0;
  uint32_t timescale = 1;
  uint32_t nal_length_size = 0;  // 0: samples as stored
  uint32_t max_input_size = 0;   // the format's: a larger sample is an error
  std::optional<uint32_t> default_duration;  // the trex's
  uint64_t first_moof = 0;
  uint64_t elst_shift_start_ticks = 0, elst_initial_empty_edit_ticks = 0;
  std::vector<Segment> segments;

  // MPEG4Source::init: the first fragment; false when it cannot be read (getTrack finds no track).
  bool start(ByteSource& source, FragmentCursor& cursor) const;
  // The next sample, or the first one where `seek_us` leads (negative: no seek).
  Status read(ByteSource& source, FragmentCursor& cursor, int64_t seek_us, SeekMode mode, Sample& sample) const;

 private:
  bool parse(ByteSource& source, FragmentCursor& c, uint64_t& offset, int depth) const;
  bool parse_tfhd(ByteSource& source, FragmentCursor& c, uint64_t offset, uint64_t size) const;
  bool parse_trun(ByteSource& source, FragmentCursor& c, uint64_t offset, uint64_t size) const;
  bool seek(ByteSource& source, FragmentCursor& c, int64_t time_us, SeekMode mode) const;
};

}  // namespace aa::bridge::media
