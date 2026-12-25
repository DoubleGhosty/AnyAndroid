#pragma once
// The containers behind android.media.MediaExtractor (framework_media_extractor.cpp) and the AAC
// files of MediaPlayer: what libstagefright's MPEG4Extractor (MP4, M4A, 3GP, MOV), AACExtractor
// (ADTS) and MP3Extractor give NuMediaExtractor at android-17.0.0_r1, and NuMediaExtractor's choice
// of the next sample among the selected tracks.
//
// - MP4: the moov's tracks (tkhd, edts/elst, mdhd, stsd, stts, ctts, stsc, stsz/stz2, stco/co64,
//   stss), in file order, with MPEG4Extractor's format keys as convertMetaDataToMessage turns
//   them into a MediaFormat: avc1 (csd-0 and csd-1 split from the avcC, each parameter set after
//   a start code; profile and level), hvc1/hev1 (csd-0 from the hvcC; profile and level), mp4a
//   (AAC: the esds's AudioSpecificConfig as csd-0, its sample rate and channels; MP3 by its
//   object type), durations in µs, the elst's start shift and initial empty edit, and for audio
//   encoder-delay and encoder-padding. H.264 and HEVC samples come out in Annex B (each
//   length-prefixed NAL unit after 00 00 00 01), the others as stored; sync flags from stss.
//   Seeking follows SampleTable::findSampleAtTime and findSyncSampleNear.
// - ADTS: the frames without their header, 1024 samples each, as AACExtractor reads them.
// - MP3: see media_mp3.h.
//
// Not done: fragmented MP4 (moof, sidx), encrypted tracks (encv, enca, CENC), Vorbis in MP4,
// the program_config_element of an AudioSpecificConfig without channel configuration, timed
// text and metadata tracks' own keys, sample entries other than avc1, hvc1, hev1 and mp4a (mime
// application/octet-stream, samples as stored, where MPEG4Extractor also knows mp4v, s263, samr,
// sawb, Opus, fLaC, av01, vp09...), the colr box's color keys, HEVC's HDR
// keys and its range extensions profiles, iTunes metadata (udta/meta), and the other
// extractors (Ogg, WAV, FLAC, Matroska, MPEG-2 TS).
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace aa::bridge::media {

// Random access to the bytes of a source (a file, a descriptor's range, a copy).
class ByteSource {
 public:
  virtual ~ByteSource() = default;
  virtual uint64_t size() = 0;
  // Up to out.size() bytes at `offset`, fewer at the end; 0 past the end or on an error.
  virtual size_t read_at(uint64_t offset, std::span<uint8_t> out) = 0;
};

class MemorySource : public ByteSource {
 public:
  explicit MemorySource(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
  uint64_t size() override { return bytes_.size(); }
  size_t read_at(uint64_t offset, std::span<uint8_t> out) override;

 private:
  std::vector<uint8_t> bytes_;
};

// A value of a MediaFormat key (the AMessage types convertMetaDataToMessage uses).
struct FormatValue {
  enum class Type { kInt32, kInt64, kString, kBuffer };
  Type type = Type::kInt32;
  int64_t number = 0;
  std::string text;
  std::vector<uint8_t> bytes;
};

struct FormatEntry {
  std::string key;
  FormatValue value;
};

// A MediaFormat's keys, each once.
class Format {
 public:
  void set_int32(const std::string& key, int32_t v);
  void set_int64(const std::string& key, int64_t v);
  void set_string(const std::string& key, std::string v);
  void set_buffer(const std::string& key, std::vector<uint8_t> v);
  const FormatValue* find(const std::string& key) const;
  const std::vector<FormatEntry>& entries() const { return entries_; }

 private:
  FormatValue& slot(const std::string& key);
  std::vector<FormatEntry> entries_;
};

struct Sample {
  uint64_t offset = 0;
  uint32_t size = 0;
  int64_t time_us = 0;  // presentation time (kKeyTime)
  bool sync = true;
};

class Mp3Stream;  // media_mp3.h

// Where the reading of an MP3 track stands (MP3Source).
struct Mp3Cursor {
  int64_t position = 0;  // in the source
  int64_t time_us = 0;   // of the frame there
  int64_t basis_us = 0;  // the time of the last seek, and the samples read since
  int64_t samples = 0;
};

struct Track {
  std::string mime;
  Format format;                 // getTrackFormat
  bool format_valid = true;      // false: convertMetaDataToMessage fails (getTrackFormat throws)
  std::vector<Sample> samples;   // in decoding order; none for MP3, read as it goes
  uint32_t nal_length_size = 0;  // H.264, HEVC: length-prefixed NAL units to convert; 0: as stored
  // Seeking. MP4: the samples by composition time (SampleTable's mSampleTimeEntries), in the
  // media timescale, and the sync samples (none: every sample is one); the elst's shifts.
  bool adts = false;
  int64_t frame_duration_us = 0;  // ADTS
  uint32_t timescale = 0;
  struct TimeEntry {
    uint64_t composition_time;
    uint32_t sample;
  };
  std::vector<TimeEntry> by_time;
  bool has_sync_table = false;
  std::vector<uint32_t> sync_samples;  // 0-based, increasing
  std::vector<uint64_t> decode_times;  // by sample, in the media timescale
  uint64_t elst_shift_start_ticks = 0;
  uint64_t elst_initial_empty_edit_ticks = 0;  // in the media timescale
  bool audio = false;
  std::shared_ptr<const Mp3Stream> mp3;  // MP3: finds the samples
};

struct Container {
  Format format;  // getFileFormat: its mime (video/mp4, audio/mp4, audio/aac-adts, audio/mpeg)
  std::vector<Track> tracks;
};

// Parses an MP4, ADTS or MP3 source. False with the reason (French) when no extractor takes it or
// it is broken (MediaExtractorFactory finds none: "Failed to instantiate extractor.").
bool open_container(ByteSource& source, Container& out, std::string* error);

// A sample's bytes as the extractor hands them over (Annex B for H.264 and HEVC). False on a
// read error.
bool read_sample(ByteSource& source, const Track& track, const Sample& sample, std::vector<uint8_t>& out);

// MediaExtractor.SEEK_TO_*.
enum class SeekMode { kPreviousSync = 0, kNextSync = 1, kClosestSync = 2 };

// NuMediaExtractor over a container: the selected tracks in selection order, each with its next
// sample or its final status; the next sample is the earliest of them (the first selected on a
// tie).
class Extractor {
 public:
  enum class Status { kOk, kEndOfStream, kError };

  Extractor(std::shared_ptr<ByteSource> source, Container container);
  const Container& container() const { return container_; }
  ByteSource& source() { return *source_; }
  size_t track_count() const { return container_.tracks.size(); }
  // False for an index out of range; a selected track starts again from its beginning.
  bool select_track(size_t index);
  bool unselect_track(size_t index);
  // Every selected track to the sample `mode` picks for `time_us`.
  void seek_to(int64_t time_us, SeekMode mode);
  // The next sample, the track it belongs to; kEndOfStream when none is left, kError when a
  // selected track failed (an ADTS seek out of range, as AACSource reports it).
  Status current(size_t* track, const Sample** sample);
  // Drops the next sample (NuMediaExtractor::advance).
  Status advance();

 private:
  struct Selected {
    size_t track = 0;
    size_t position = 0;   // next sample to read, in decoding order
    bool has_head = false;
    size_t head = 0;
    Mp3Cursor cursor;      // MP3: instead of the position and the head
    Sample frame;
    Status final = Status::kOk;
  };
  void fetch(Selected& s, bool seek, int64_t time_us, SeekMode mode);
  const Sample& head(const Selected& s) const;
  // fetchAllTrackSamples: the index in selected_ of the next sample, or -1 with *status.
  int64_t fetch_all(bool seek, int64_t time_us, SeekMode mode, Status* status);

  std::shared_ptr<ByteSource> source_;
  Container container_;
  std::vector<Selected> selected_;
};

}  // namespace aa::bridge::media
