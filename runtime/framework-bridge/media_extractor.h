#pragma once
// The containers behind android.media.MediaExtractor (framework_media_extractor.cpp) and the AAC
// files of MediaPlayer: what libstagefright's MPEG4Extractor (MP4, M4A, 3GP, MOV), AACExtractor
// (ADTS), MP3Extractor, AMRExtractor, OggExtractor, WAVExtractor, FLACExtractor and MatroskaExtractor
// give NuMediaExtractor at android-17.0.0_r1, and NuMediaExtractor's choice of the next sample among the selected tracks.
//
// - MP4: the moov's tracks (tkhd, edts/elst, mdhd, stsd, stts, ctts, stsc, stsz/stz2, stco/co64,
//   stss), in file order, with MPEG4Extractor's format keys as convertMetaDataToMessage turns
//   them into a MediaFormat: avc1 (csd-0 and csd-1 split from the avcC, each parameter set after
//   a start code; profile and level), hvc1/hev1 (csd-0 from the hvcC; profile and level),
//   av01, vp09 and mp4v (csd-0 from the av1C, the vpcC or the esds), s263 (profile and level from the d263), mp4a
//   (AAC: the esds's AudioSpecificConfig as csd-0, its sample rate and channels; MP3 by its
//   object type), samr and sawb (AMR, always mono at 8000 and 16000 Hz), durations in µs, the elst's start shift and initial empty edit, and for audio
//   encoder-delay and encoder-padding (iTunes' iTunSMPB comment gives them too). H.264 and HEVC
//   samples come out in Annex B (each length-prefixed NAL unit after 00 00 00 01), the others as
//   stored; sync flags from stss.
//   Seeking follows SampleTable::findSampleAtTime and findSyncSampleNear. Fragmented files (moof,
//   sidx): see media_fragments.h.
// - ADTS: the frames without their header, 1024 samples each, as AACExtractor reads them.
// - MP3: see media_mp3.h. AMR: see media_amr.h. Ogg (Vorbis, Opus): see media_ogg.h. WAV: see media_wav.h. FLAC: see
//   media_flac.h. Matroska and WebM: see media_matroska.h.
//
// Not done: encrypted tracks (encv, enca, CENC), Vorbis in MP4,
// the program_config_element of an AudioSpecificConfig without channel configuration, timed
// text and metadata tracks' own keys, sample entries other than avc1, hvc1, hev1, av01, vp09, mp4v,
// s263, mp4a, samr and sawb (mime application/octet-stream, samples as stored, where MPEG4Extractor also knows
// Opus, fLaC, apv1, vvc1...), what MPEG-2's first picture says of its profile, HEVC's HDR
// keys and its range extensions profiles, and the other extractors (MPEG-2 TS). The file's own tags: see
// media_mp4_tags.h, media_id3.h and media_vorbis.h.
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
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
  // Its bytes, when they are not `size` ones in a row at `offset` (Ogg, WAV, fragments, FLAC, Matroska).
  std::shared_ptr<const std::vector<uint8_t>> bytes;
};

class Mp3Stream;  // media_mp3.h
class OggStream;  // media_ogg.h
class WavStream;  // media_wav.h
class AmrStream;  // media_amr.h
class FragmentStream;  // media_fragments.h
class FlacStream;  // media_flac.h
class MatroskaStream;  // media_matroska.h

// Where the reading of an AMR file stands (AMRSource's members): the next frame, and its time.
struct AmrCursor {
  uint64_t offset = 0;
  int64_t time_us = 0;
};

// Where the reading of an MP3 track stands (MP3Source).
struct Mp3Cursor {
  int64_t position = 0;  // in the source
  int64_t time_us = 0;   // of the frame there
  int64_t basis_us = 0;  // the time of the last seek, and the samples read since
  int64_t samples = 0;
};

// The header of an Ogg page.
struct OggPage {
  uint64_t granule = 0;
  uint32_t number = 0;
  uint8_t flags = 0;  // 1: goes on with a packet, 2: the first of the stream, 4: the last
  uint8_t segments = 0;
  std::array<uint8_t, 255> lace{};
};

// Where the reading of an Ogg file stands (MyOggExtractor's members).
struct OggCursor {
  OggPage page;
  int64_t offset = 0;  // of the page
  int64_t page_size = 0;
  size_t next_lace = 0;
  bool first_in_page = true;
  uint64_t page_samples = 0;
  uint64_t previous_granule = 0;
  int32_t previous_block = -1;  // Vorbis: the last packet's block size, and the position behind it
  uint64_t previous_position = 0;
  uint64_t granule = 0;  // Opus: the next packet's
  int64_t start_granule = -1;
};

// The last frame a FLAC decoder gave (libFLAC's last_frame).
struct FlacFrame;
struct FlacLast {
  bool set = false;
  uint64_t first = 0;  // the number of its first sample
  uint32_t block = 0, sample_rate = 0, channels = 0, bits = 0;
  void keep(const FlacFrame& frame);
  // Whether libFLAC puts silence between that frame and this one.
  bool misses(const FlacFrame& next) const;
};

// Where the reading of a FLAC file stands: libFLAC's stream decoder, and the bytes read around there.
struct FlacCursor {
  enum class State { kSearch, kEndOfStream, kDead };  // kDead: ABORTED or SEEK_ERROR, for good
  State state = State::kSearch;
  uint64_t offset = 0;   // the next byte to read
  uint64_t samples = 0;  // samples_decoded: up to the end of the last frame since the last search, or 0
  FlacLast last;
  uint32_t channels = 0, bits = 0;  // of the last frame ever
  uint64_t window_offset = 0;
  std::vector<uint8_t> window;
};

// Where the reading of a fragmented MP4's track stands (MPEG4Source's members).
struct FragmentCursor {
  struct Entry {
    uint64_t offset;
    uint32_t size, duration;
    int32_t composition;
  };
  uint64_t moof = 0;  // the fragment's; its samples of the track, and the next one to read
  std::optional<uint64_t> next_moof;
  std::vector<Entry> samples;
  size_t index = 0;
  uint32_t time = 0;  // of that sample, in the media timescale
  // The last tfhd: its track, and what it says when that is this one.
  std::optional<uint32_t> parsed_track;
  uint32_t tfhd_flags = 0, default_duration = 0, default_size = 0, default_flags = 0;
  uint64_t base = 0, data = 0;  // of the offsets; where the last trun's samples end
};

// Where the reading of a Matroska track stands (BlockIterator's and MatroskaSource's members).
struct MatroskaCursor {
  struct Frame {
    uint64_t offset = 0;
    uint32_t size = 0;
  };
  struct Block {
    uint64_t track = 0;
    int64_t time_us = 0;
    bool key = false;
    std::vector<Frame> frames;
  };
  struct Position {
    uint64_t cluster = 0;          // its offset; 0: before the first one
    uint64_t at = 0, end = 0;      // the next element in it, and where it ends at the latest
    bool open_ended = false;       // of unknown size
    std::optional<uint64_t> time;  // its Timestamp
    bool over = false;
    uint64_t loaded = 0;           // the last cluster libwebm would know of
  };
  Position position;
  std::optional<Block> next;  // the block a seek led to
  Block block;                // the one being given out, and its next frame
  size_t frame = 0;
  // MP3: what is left of a frame of the file, the time of the next one of MP3, and what they look like.
  std::vector<uint8_t> bytes;
  size_t used = 0;
  int64_t mp3_time_us = 0;
  uint32_t mp3_header = 0;
};

struct Track {
  std::string mime;
  Format format;                 // getTrackFormat
  bool format_valid = true;      // false: convertMetaDataToMessage fails (getTrackFormat throws)
  std::vector<Sample> samples;   // in decoding order; none for MP3, Ogg, WAV, AMR files, FLAC, Matroska and fragments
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
  std::shared_ptr<const OggStream> ogg;  // Ogg: likewise
  std::shared_ptr<const WavStream> wav;  // WAV: likewise
  std::shared_ptr<const AmrStream> amr;  // AMR files: likewise
  std::shared_ptr<const FragmentStream> fragments;  // fragmented MP4: likewise
  std::shared_ptr<const FlacStream> flac;  // FLAC: likewise
  std::shared_ptr<const MatroskaStream> matroska;  // Matroska: likewise
};

struct Container {
  Format format;  // getFileFormat: its mime (video/mp4, audio/mp4, audio/aac-adts, audio/mpeg, audio/ogg, audio/x-wav, audio/flac,
                  // audio/amr, audio/amr-wb,
                  // video/x-matroska, video/webm)
  // The rest of the file's metadata, Ogg's comments (title, artist, albumart, loop...), MP4's duration:
  // NuMediaExtractor::getFileFormat leaves it out, and so does MediaExtractor.
  Format metadata;
  std::string extractor;  // AOSP's name for the one that took the source
  std::vector<Track> tracks;
  // GenericSource's mDurationUs: the longest of the file's and its tracks', -1 when none is known.
  int64_t duration_us() const;
};

// The samples of no byte a track may have: a file can declare millions of them in a few bytes (a phone
// goes through them all). An MP4's table is cut there, and MediaPlayer's decoding ends there.
constexpr uint32_t kMaxEmptySamples = 1 << 20;

// Parses an MP4, ADTS, MP3, AMR, Ogg, WAV, FLAC or Matroska source. False with the reason (French) when no extractor takes it or
// it is broken (MediaExtractorFactory finds none: "Failed to instantiate extractor.").
bool open_container(ByteSource& source, Container& out, std::string* error);

// A sample's bytes as the extractor hands them over (Annex B for H.264 and HEVC). False on a
// read error.
bool read_sample(ByteSource& source, const Track& track, const Sample& sample, std::vector<uint8_t>& out);

// ((long double)ticks * 1000000) / timescale, as an int64_t.
int64_t ticks_to_us(int64_t ticks, uint32_t timescale);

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
  // False for an index out of range, or a track that cannot start: the first fragment cannot be read, a
  // Matroska one has no frame of MP3 or no size of its NAL units;
  // a selected track starts again from its beginning.
  bool select_track(size_t index);
  bool unselect_track(size_t index);
  // Every selected track to the sample `mode` picks for `time_us`.
  void seek_to(int64_t time_us, SeekMode mode);
  // The next sample, the track it belongs to; kEndOfStream when none is left, kError when a
  // selected track failed (an ADTS seek out of range, as AACSource reports it).
  Status current(size_t* track, const Sample** sample);
  // Drops the next sample (NuMediaExtractor::advance).
  Status advance();

  // For MediaMetadataRetriever: kKeyThumbnailTime of a video track, the time of a picture that says something (the
  // largest of the first sync samples); a quarter of the way in a fragmented file.
  int64_t thumbnail_us(size_t track);
  // ReadOptions::SEEK_CLOSEST, to a time in us, and SEEK_FRAME_INDEX, to the number of a picture in the order
  // shown, of the only track selected: to the sync sample its decoding starts from. `wanted_us`: when that
  // picture is shown (kKeyTargetTime), or -1: the first one decoded is meant. False when there is none.
  bool seek_to_frame(int64_t target, bool by_index, int64_t* wanted_us);

 private:
  struct Selected {
    size_t track = 0;
    size_t position = 0;   // next sample to read, in decoding order
    bool has_head = false;
    size_t head = 0;
    Mp3Cursor cursor;      // MP3: instead of the position
    int64_t wav_position = 0;  // WAV: likewise
    AmrCursor amr;         // AMR files: likewise
    FragmentCursor fragment;   // fragmented MP4: likewise
    FlacCursor flac;       // FLAC: likewise
    MatroskaCursor matroska;   // Matroska: likewise
    Sample frame;          // all of these: instead of the head
    Status final = Status::kOk;
  };
  void fetch(Selected& s, bool seek, int64_t time_us, SeekMode mode);
  const Sample& head(const Selected& s) const;
  // fetchAllTrackSamples: the index in selected_ of the next sample, or -1 with *status.
  int64_t fetch_all(bool seek, int64_t time_us, SeekMode mode, Status* status);

  std::shared_ptr<ByteSource> source_;
  Container container_;
  std::vector<Selected> selected_;
  OggCursor ogg_;  // the file's, not the selection's: a track selected again goes on from there
};

}  // namespace aa::bridge::media
