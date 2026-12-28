#pragma once
// Matroska and WebM for MediaExtractor (media_extractor.h): MatroskaExtractor of AOSP at
// android-17.0.0_r1 (media/module/extractors/mkv/MatroskaExtractor.cpp). The EBML under it, which AOSP
// leaves to libwebm's mkvparser, is read here from RFC 8794 (EBML) and RFC 9559 (Matroska).
//
// - The tracks, in the file's order: AVC, HEVC, MPEG-4, VP8, VP9, AV1, MPEG-1 and 2, and what
//   V_MS/VFW/FOURCC names; AAC, Vorbis, Opus, MP3, MP2, FLAC, integer PCM and A_MS/ACM's. Whether there is
//   a decoder does not matter; another codec's track is left out. The CodecPrivate becomes csd-0 to
//   csd-2, or, when it is missing, the first frame does (AVC, VP9, MPEG-2, MPEG-4). Sizes, display
//   sizes, the Colour element's aspects and HDR10 static metadata, the language, and one duration for
//   all, the Segment's.
// - The blocks (SimpleBlock, BlockGroup), their laces (Xiph, fixed size, EBML: every frame has the time
//   of its block), header stripping (the other compressions are not undone, as there), Segment and Clusters
//   of unknown size.
// - H.264 and HEVC in Annex B, where a NAL unit of no byte or cut short is an error; MP3 cut into its
//   frames, with times counted from the last seek; big-endian PCM of 16 bits turned around; behind a
//   Vorbis packet, the samples left up to the duration.
// - seekTo: its mode makes no difference. With a SeekHead and Cues, a video track starts at the last cue
//   before the time, or at the first one; a sound track at its first block from the time on, looked for
//   from the first video track's cue. Without them, or for a file of sound alone, from the last cluster
//   that starts before the time: the first block from that time on, a key one for video.
//   SeekPreRoll (Opus) only moves that starting point back.
//
// Two oddities of MatroskaExtractor are kept: without cues, a seek that ends on the first block of its
// cluster gives that block twice; and a track is over when a thousand blocks and clusters in a row hold
// nothing of it (libwebm's parsing on the way makes it fewer there).
//
// Of a broken file, all that is known is that AOSP goes by libwebm's errors, which this does not
// reproduce: an EBML header that is broken is not Matroska, a broken Info or Tracks element gives a file
// without tracks, and a track ends at the first element of a cluster that is broken or cut short.
//
// Not done: encrypted tracks (their crypto-key is given, their blocks come out as stored, signal byte
// included); the colors of HEVC's own SPS; color aspects outside MediaFormat's and ColorUtils' tables (sent
// by AOSP as extended or vendor values); thumbnail-time, which MediaExtractor does not ask for.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

// --- EBML (RFC 8794) ------------------------------------------------------------------------------

struct EbmlElement {
  uint32_t id = 0;  // with its marker
  uint64_t body = 0, size = 0;
  bool unknown = false;  // the size
  uint64_t end() const { return body + size; }
};
constexpr size_t kMaxEbmlHeader = 12;
// A variable-size integer (section 4) at the start of `data`: its length, 0 when it is cut or longer
// than 8 bytes. `value` is without the marker; all ones: `reserved`.
size_t read_vint(std::span<const uint8_t> data, uint64_t& value, bool* reserved = nullptr);
// The header of the element at `at`, of which at least that must be before `limit`. False when there is
// none; its body may go past the limit.
bool read_ebml_element(ByteSource& source, uint64_t at, uint64_t limit, EbmlElement& e);

// The children of an element in memory.
class EbmlChildren {
 public:
  explicit EbmlChildren(std::span<const uint8_t> data) : data_(data) {}
  // The next one; false at the end, or when it does not fit (broken()).
  bool next();
  bool broken() const { return broken_; }
  uint32_t id() const { return id_; }
  std::span<const uint8_t> body() const { return body_; }
  // Its value; an empty one is `otherwise`. One of a wrong size makes the whole broken.
  uint64_t number(uint64_t otherwise = 0);
  double real(double otherwise = 0);
  std::string text() const;  // up to its first zero

 private:
  std::span<const uint8_t> data_, body_;
  size_t at_ = 0;
  uint32_t id_ = 0;
  bool broken_ = false;
};

// --- Matroska (RFC 9559) --------------------------------------------------------------------------

struct MatroskaCue {
  uint64_t index = 0;  // of the CuePoint; one has a position a track
  uint64_t time = 0;   // in the Segment's ticks
  uint64_t track = 0;
  uint64_t cluster = 0;  // from the Segment's data on
  uint64_t block = 1;    // its number in the cluster, from 1
};

// What the tracks of a file share.
struct MatroskaSegment {
  uint64_t body = 0, end = 0;
  uint64_t first_cluster = 0;  // where the search for it starts
  uint64_t ns_per_tick = 1000000;
  bool seek_head = false, has_cues = false;
  std::vector<MatroskaCue> cues;
  std::vector<uint64_t> video_tracks;  // their numbers
  int64_t seek_preroll_ns = 0;         // of the last Opus track, for all: mSeekPreRollNs

  int64_t to_ns(int64_t ticks) const;
  int64_t to_us(int64_t ticks) const;
};

// MatroskaSource over a BlockIterator, but for where they stand (MatroskaCursor).
class MatroskaStream {
 public:
  enum class Kind { kOther, kLengthPrefixed, kMp3, kVorbis, kBigEndian16 };
  enum class Status { kOk, kEndOfStream, kError };

  // MatroskaSource::start, from the beginning; false when it fails.
  bool start(ByteSource& source, MatroskaCursor& cursor) const;
  // The next sample, or first where `seek_us` leads (negative: no seek).
  Status read(ByteSource& source, MatroskaCursor& cursor, int64_t seek_us, Sample& sample) const;
  // At most `most` bytes of the first frame, as stored; empty when there is none.
  std::vector<uint8_t> first_frame(ByteSource& source, size_t most) const;
  // MatroskaExtractor::findThumbnails: the time of the largest of the first twenty key blocks, of those of the
  // first twenty seconds once there is one.
  int64_t thumbnail_us(ByteSource& source) const;

  std::shared_ptr<const MatroskaSegment> segment;
  uint64_t number = 0;
  bool video = false;
  Kind kind = Kind::kOther;
  int nal_length_size = -1;     // kLengthPrefixed; -1: not known
  std::vector<uint8_t> header;  // stripped from the frames
  int32_t sample_rate = 0;      // kVorbis
  int64_t duration_us = 0;

 private:
  bool next_block(ByteSource& source, MatroskaCursor::Position& p, MatroskaCursor::Block& block) const;
  void seek(ByteSource& source, MatroskaCursor& c, int64_t time_us) const;
  void seek_without_cues(ByteSource& source, MatroskaCursor& c, int64_t time_us) const;
  const MatroskaCue* find_cue(int64_t time_ns) const;
  bool next_frame(ByteSource& source, MatroskaCursor& c, MatroskaCursor::Frame& frame) const;
  bool load(ByteSource& source, const MatroskaCursor::Frame& frame, std::vector<uint8_t>& bytes) const;
  Status read_mp3(ByteSource& source, MatroskaCursor& c, bool sought, Sample& sample) const;
};

// MatroskaExtractor's sniffing and constructor. False with the reason (French) when the source does not
// start with an EBML header.
bool open_matroska(ByteSource& source, Container& out, std::string* error);

}  // namespace aa::bridge::media
