#pragma once
// The writer behind android.media.MediaMuxer (framework_media_muxer.cpp) and AMediaMuxer: libstagefright's MediaMuxer
// and MPEG4Writer at android-17.0.0_r1, for encoded samples that come one by one (a video cut, joined or remuxed).
//
// - The file: ftyp (mp42), a `free` box where the moov goes when it is small enough (the file then plays while it
//   downloads), the mdat with its 64-bit size, the moov at the end otherwise. moov: mvhd, udta (the place), meta
//   (com.android.version), one trak per track with the edit list MPEG4Writer makes for a late start or for pictures
//   out of order.
// - Tracks: H.264 and HEVC (samples in Annex B, written with their lengths), AV1, MPEG-4 Visual, H.263, AAC, AMR, and
//   application/* metadata. The codec's configuration comes from the format (csd-0, csd-1) or from a sample of
//   configuration; a video track starts at its first key frame; a track without either is malformed, and stop fails.
// - Decoding times are made up from the presentation times, as MediaMuxer does.
//
// Not done: WebM and Ogg files, HEIF pictures (image/* tracks), Dolby Vision, APV, HDR boxes (mdcv, clli),
// time-lapse-fps, appending to a file.
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

// Where the file goes.
class MuxerSink {
 public:
  virtual ~MuxerSink() = default;
  virtual bool write_at(uint64_t offset, std::span<const uint8_t> data) = 0;
};

class Muxer {
 public:
  // MediaMuxer.OutputFormat, and the flags of MediaCodec.BufferInfo.
  enum OutputFormat : int32_t { kMpeg4 = 0, kWebm = 1, kThreeGpp = 2, kHeif = 3, kOgg = 4 };
  enum Flags : uint32_t { kSyncFrame = 1, kCodecConfig = 2, kEndOfStream = 4, kMuxerData = 16 };

  // Null for a format there is no writer for. `release`: ro.build.version.release, written in the file.
  static std::unique_ptr<Muxer> create(int32_t format, std::unique_ptr<MuxerSink> sink, std::string release);
  virtual ~Muxer() = default;

  // The track's index, negative when it is refused. Tracks, orientation and place are set before start.
  virtual int64_t add_track(const Format& format) = 0;
  virtual bool set_orientation(int32_t degrees) = 0;
  virtual bool set_location(int32_t latitude_x10000, int32_t longitude_x10000) = 0;
  virtual bool start() = 0;
  virtual bool write_sample(size_t track, std::span<const uint8_t> data, int64_t time_us, uint32_t flags) = 0;
  // Finishes the file; false when a track is malformed or a write failed.
  virtual bool stop() = 0;
  // -1 and null once stopped.
  virtual int64_t track_count() const = 0;
  virtual const Format* track_format(size_t track) const = 0;
};

}  // namespace aa::bridge::media
