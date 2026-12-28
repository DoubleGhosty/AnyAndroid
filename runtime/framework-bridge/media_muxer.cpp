#include "framework-bridge/media_muxer.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "common/log.h"
#include "framework-bridge/media_csd.h"

namespace aa::bridge::media {

namespace {

using Bytes = std::vector<uint8_t>;

constexpr const char* kTag = "MPEG4Writer";
constexpr int64_t kMaxCttsOffsetTimeUs = 30 * 60 * 1000000LL;
constexpr int64_t kInterleaveDurationUs = 1000000;
constexpr int64_t kMaxMetadataSize = 0x4000000;
constexpr int32_t kMovieTimeScale = 10000;
constexpr int64_t kMinMoovBoxSize = 3 * 1024;

std::string lower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  }
  return s;
}

std::optional<int32_t> int_of(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  if (!v || v->type != FormatValue::Type::kInt32) return std::nullopt;
  return int32_t(v->number);
}
const Bytes* buffer_of(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  return v && v->type == FormatValue::Type::kBuffer ? &v->bytes : nullptr;
}

// --- Boxes ----------------------------------------------------------------------------------------

class Box {
 public:
  void u8(uint32_t v) { out_.push_back(uint8_t(v)); }
  void u16(uint32_t v) {
    u8(v >> 8);
    u8(v);
  }
  void u32(uint32_t v) {
    u16(v >> 16);
    u16(v);
  }
  void u64(uint64_t v) {
    u32(uint32_t(v >> 32));
    u32(uint32_t(v));
  }
  void bytes(std::span<const uint8_t> data) { out_.insert(out_.end(), data.begin(), data.end()); }
  void text(std::string_view s) { out_.insert(out_.end(), s.begin(), s.end()); }
  void c_string(std::string_view s) {
    text(s);
    u8(0);
  }
  void begin(const char* fourcc) {
    begins_.push_back(out_.size());
    u32(0);
    text(std::string_view(fourcc, 4));
  }
  void begin(uint32_t id) {
    begins_.push_back(out_.size());
    u32(0);
    u32(id);
  }
  void end() {
    const size_t at = begins_.back();
    begins_.pop_back();
    const auto size = uint32_t(out_.size() - at);
    for (int i = 0; i < 4; ++i) out_[at + size_t(i)] = uint8_t(size >> (24 - 8 * i));
  }
  const Bytes& data() const { return out_; }

 private:
  Bytes out_;
  std::vector<size_t> begins_;
};

uint32_t mpeg4_time() {
  // Seconds since 1904.
  constexpr uint32_t kDelta = uint32_t(66 * 365 + 17) * (24 * 60 * 60);
  const std::time_t now = std::time(nullptr);
  if (now < 0 || uint64_t(now) > UINT32_MAX - kDelta) return 0;
  return uint32_t(now) + kDelta;
}

// writeCompositionMatrix.
void write_matrix(Box& b, int32_t degrees) {
  uint32_t a = 0x10000, bb = 0, c = 0, d = 0x10000;
  if (degrees == 90) a = d = 0, bb = 0x10000, c = 0xffff0000;
  if (degrees == 180) a = d = 0xffff0000;
  if (degrees == 270) a = d = 0, bb = 0xffff0000, c = 0x10000;
  for (uint32_t v : {a, bb, 0u, c, d, 0u, 0u, 0u, 0x40000000u}) b.u32(v);
}

// --- Codec configurations -------------------------------------------------------------------------

constexpr std::array<uint8_t, 4> kStartCode = {0, 0, 0, 1};
bool starts_with_code(std::span<const uint8_t> data) {
  return data.size() >= 4 && std::equal(kStartCode.begin(), kStartCode.end(), data.begin());
}
// findNextNalStartCode: the next 00 00 00 01, the end without one.
size_t next_start_code(std::span<const uint8_t> data, size_t from) {
  const auto at = std::search(data.begin() + std::ptrdiff_t(std::min(from, data.size())), data.end(), kStartCode.begin(), kStartCode.end());
  return size_t(at - data.begin());
}

// The units of `data`, each after a 4-byte start code.
std::vector<std::span<const uint8_t>> units_of(std::span<const uint8_t> data) {
  std::vector<std::span<const uint8_t>> out;
  size_t at = 0;
  while (at + 4 <= data.size() && starts_with_code(data.subspan(at))) {
    const size_t end = next_start_code(data, at + 4);
    out.push_back(data.subspan(at + 4, end - at - 4));
    at = end;
  }
  return out;
}

void append_unit(Bytes& out, std::span<const uint8_t> unit) {
  out.push_back(uint8_t(unit.size() >> 8));
  out.push_back(uint8_t(unit.size()));
  out.insert(out.end(), unit.begin(), unit.end());
}

// reassembleAVCC: an avcC from the format's csd-0 (SPS) and csd-1 (PPS).
Bytes avcc_of(std::span<const uint8_t> csd0, std::span<const uint8_t> csd1) {
  Bytes out = {1, 0x64, 0, 0xd, 0xff, 0};
  const auto sequence = units_of(csd0), picture = units_of(csd1);
  if (!sequence.empty() && sequence[0].size() > 3) std::copy_n(sequence[0].begin() + 1, 3, out.begin() + 1);
  out[5] = uint8_t(0xe0 | sequence.size());
  for (const auto& unit : sequence) append_unit(out, unit);
  out.push_back(uint8_t(picture.size()));
  for (const auto& unit : picture) append_unit(out, unit);
  return out;
}

// makeAVCCodecSpecificData: the same from a sample of configuration, whose parameter sets must be sound.
std::optional<Bytes> avcc_from_sample(std::span<const uint8_t> data) {
  if (data.size() < 4) return std::nullopt;
  if (!starts_with_code(data)) return data.size() < 11 ? std::nullopt : std::optional(Bytes(data.begin(), data.end()));
  std::vector<std::span<const uint8_t>> sequence, picture;
  for (const auto& unit : units_of(data)) {
    if (unit.empty()) return std::nullopt;
    const int type = unit[0] & 0x1f;
    if (type == 7 && picture.empty() && unit.size() >= 4) {
      if (!sequence.empty() && !std::equal(unit.begin() + 1, unit.begin() + 4, sequence[0].begin() + 1)) return std::nullopt;
      sequence.push_back(unit);
    } else if (type == 8 && !sequence.empty()) {
      picture.push_back(unit);
    } else {
      return std::nullopt;  // another unit, or a PPS before its SPS
    }
  }
  if (sequence.empty() || sequence.size() > 0x1f || picture.empty() || picture.size() > 0xff) return std::nullopt;
  Bytes out = {1, sequence[0][1], sequence[0][2], sequence[0][3], 0xff, uint8_t(0xe0 | sequence.size())};
  for (const auto& unit : sequence) append_unit(out, unit);
  out.push_back(uint8_t(picture.size()));
  for (const auto& unit : picture) append_unit(out, unit);
  return out;
}

// NALBitReader: without the emulation prevention bytes.
Bytes without_emulation(std::span<const uint8_t> data) {
  Bytes out;
  int zeros = 0;
  for (uint8_t b : data) {
    if (zeros >= 2 && b == 3) {
      zeros = 0;
      continue;
    }
    zeros = b == 0 ? zeros + 1 : 0;
    out.push_back(b);
  }
  return out;
}

uint32_t exp_golomb(BitReader& r) {
  int zeros = 0;
  while (r.left() > 0 && r.get(1) == 0) ++zeros;
  return zeros > 31 ? 0 : (1u << zeros) - 1 + r.get(size_t(zeros));
}

// HevcParameterSets::makeHvcc, from units each after a start code; `strict` (a sample of configuration) wants the three
// kinds of parameter sets.
std::optional<Bytes> hvcc_of(std::span<const uint8_t> data, bool strict) {
  if (!starts_with_code(data)) return std::nullopt;
  std::map<int, std::vector<std::span<const uint8_t>>> sets;
  std::optional<std::array<uint8_t, 12>> profile;  // the general profile, tier and level: 96 bits
  std::optional<std::array<uint8_t, 3>> samples;   // chroma format, luma and chroma depths less 8
  for (const auto& unit : units_of(data)) {
    if (unit.empty()) return std::nullopt;
    const int type = (unit[0] >> 1) & 0x3f;
    if (type != 32 && type != 33 && type != 34 && type != 39 && type != 40) return std::nullopt;
    if (type <= 34 && unit.size() < 2) return std::nullopt;
    const Bytes raw = type <= 33 ? without_emulation(unit.subspan(2)) : Bytes{};
    BitReader r(raw);
    if (type == 32) {
      r.skip(32);
      if (r.left() < 96) return std::nullopt;
      profile.emplace();
      for (uint8_t& b : *profile) b = uint8_t(r.get(8));
    } else if (type == 33) {
      r.skip(4);
      const uint32_t layers = r.get(3);
      r.skip(1 + 96);
      if (layers > 0) {
        bool has_profile[8] = {}, has_level[8] = {};
        for (uint32_t i = 0; i < layers; ++i) {
          has_profile[i] = r.get(1) != 0;
          has_level[i] = r.get(1) != 0;
        }
        r.skip(2 * (8 - layers));
        for (uint32_t i = 0; i < layers; ++i) r.skip((has_profile[i] ? 88u : 0u) + (has_level[i] ? 8u : 0u));
      }
      exp_golomb(r);  // sps_seq_parameter_set_id
      const uint32_t chroma = exp_golomb(r);
      if (chroma == 3) r.skip(1);
      exp_golomb(r);  // width, height
      exp_golomb(r);
      if (r.get(1)) {
        for (int i = 0; i < 4; ++i) exp_golomb(r);  // the conformance window
      }
      const uint32_t luma_depth = exp_golomb(r), chroma_depth = exp_golomb(r);
      if (r.left() == 0) return std::nullopt;
      samples = {uint8_t(chroma), uint8_t(luma_depth), uint8_t(chroma_depth)};
    }
    sets[type].push_back(unit);
  }
  if (!profile || !samples || (strict && !sets.contains(34))) return std::nullopt;
  Bytes out = {1};
  out.insert(out.end(), profile->begin(), profile->end());
  const Bytes rest = {0xf0, 0, 0xfc, uint8_t(0xfc | (*samples)[0]), uint8_t(0xf8 | (*samples)[1]), uint8_t(0xf8 | (*samples)[2]),
                      0, 0, 3, uint8_t(sets.size())};
  out.insert(out.end(), rest.begin(), rest.end());
  for (const auto& [type, units] : sets) {
    out.push_back(uint8_t(type));  // array_completeness 0
    out.push_back(uint8_t(units.size() >> 8));
    out.push_back(uint8_t(units.size()));
    for (const auto& unit : units) append_unit(out, unit);
  }
  return out;
}

// --- The tracks -----------------------------------------------------------------------------------

const char* fourcc_of(const std::string& mime) {
  if (mime == "audio/3gpp") return "samr";
  if (mime == "audio/amr-wb") return "sawb";
  if (mime == "audio/mp4a-latm") return "mp4a";
  if (mime == "video/mp4v-es") return "mp4v";
  if (mime == "video/3gpp") return "s263";
  if (mime == "video/avc") return "avc1";
  if (mime == "video/hevc") return "hvc1";
  if (mime == "video/av01") return "av01";
  if (mime.rfind("application/", 0) == 0) return "mett";
  return nullptr;
}

struct Track {
  uint32_t id = 0;  // from 1
  Format format;
  std::string mime;  // in lower case
  const char* fourcc = nullptr;
  bool audio = false, video = false, avc = false, hevc = false;
  int32_t time_scale = 90000;
  int32_t rotation = 0;

  Bytes config;  // avcC, hvcC, av1C, or the esds' DecoderSpecificInfo
  bool got_config = false;
  bool malformed = false;
  bool stopped = false;  // takes no more samples

  // MPEG4Writer::Track::threadEntry's state.
  bool got_key_frame = false;
  int32_t frames = 0;
  int64_t start_us = -1;              // mStartTimestampUs
  int64_t first_offset_us = 0;        // mFirstSampleStartOffsetUs
  int64_t duration_us = 0;            // mTrackDurationUs
  int64_t last_decoding_us = -1;
  int64_t previous_paused_us = 0;
  int64_t last_us = 0, previous_us = 0;  // lastTimestampUs, previousSampleTimestampWithoutFudgeUs
  int64_t last_duration_us = 0, last_duration_ticks = 0;
  uint32_t stts_count = 1;
  int64_t ctts_ticks = 0, last_ctts_ticks = -1;
  uint32_t ctts_count = 0;
  int64_t min_ctts_us = 0, min_ctts_ticks = 0, max_ctts_ticks = 0;
  int64_t final_duration_us = -1, final_duration_ticks = -1;  // from the end of stream's time

  std::vector<uint32_t> sizes, sync;
  std::vector<uint64_t> chunks;
  std::vector<std::array<uint32_t, 3>> samples_per_chunk;
  std::vector<std::array<uint32_t, 2>> times, offsets;
  std::vector<Bytes> pending;  // the chunk being filled, of a file of several tracks
  int64_t chunk_us = 0;
  uint32_t chunk_count = 0;
  size_t last_chunk_samples = 0;

  bool prefixed() const { return avc || hevc; }
  int64_t ticks(int64_t us) const { return (us * time_scale + 500000) / 1000000; }
  bool reordered() const { return min_ctts_ticks != max_ctts_ticks; }
  int64_t min_ctts_offset_us() const { return reordered() ? min_ctts_us : kMaxCttsOffsetTimeUs; }
};

class Mp4Muxer : public Muxer {
 public:
  Mp4Muxer(std::unique_ptr<MuxerSink> sink, std::string release) : sink_(std::move(sink)), release_(std::move(release)) {}
  ~Mp4Muxer() override {
    if (state_ == State::kStarted) stop();
  }

  int64_t add_track(const Format& format) override {
    if (state_ != State::kInitialized) return refuse("addTrack() must be called after constructor and before start().");
    auto track = make_track(format);
    if (!track) return -1;
    track->id = uint32_t(tracks_.size() + 1);
    tracks_.push_back(std::move(*track));
    return int64_t(tracks_.size()) - 1;
  }

  bool set_orientation(int32_t degrees) override {
    if (state_ != State::kInitialized) return refuse("setOrientationHint() must be called before start().") > 0;
    if (degrees != 0 && degrees != 90 && degrees != 180 && degrees != 270) return refuse("setOrientationHint() get invalid degrees") > 0;
    rotation_ = degrees;
    return true;
  }

  bool set_location(int32_t latitude, int32_t longitude) override {
    if (state_ != State::kInitialized) return refuse("setLocation() must be called before start().") > 0;
    if (latitude < -900000 || latitude > 900000 || longitude < -1800000 || longitude > 1800000) return false;
    place_ = {latitude, longitude};
    return true;
  }

  bool start() override {
    if (state_ != State::kInitialized) return refuse("start() is called in invalid state") > 0;
    state_ = State::kStarted;
    Box head;
    head.begin("ftyp");
    head.text("mp42");
    head.u32(0);
    head.text("isommp42");
    if (std::any_of(tracks_.begin(), tracks_.end(), [](const Track& t) { return t.mime == "video/av01"; })) head.text("av01");
    head.end();
    free_at_ = head.data().size();
    // estimateMoovBoxSize, and the size of the metadata.
    free_size_ = kMinMoovBoxSize + 66;
    if (!release_.empty()) free_size_ += int64_t(sizeof kVersionKey + release_.size() + 32);
    if (place_) free_size_ += 30;
    head.u32(uint32_t(free_size_));
    head.text("free");
    head.bytes(Bytes(size_t(free_size_ - 8), '0'));
    mdat_at_ = head.data().size();
    head.u32(1);
    head.text("mdat????????");
    at_ = head.data().size();
    put(0, head.data());
    if (tracks_.empty()) {
      log::error(kTag, "No source added");
      return false;
    }
    for (Track& t : tracks_) t.rotation = t.video ? rotation_ : 0;
    running_ = !io_failed_;
    return running_;
  }

  bool write_sample(size_t index, std::span<const uint8_t> data, int64_t time_us, uint32_t flags) override {
    if (state_ != State::kStarted) return refuse("WriteSampleData() is called in invalid state") > 0;
    if (index >= tracks_.size()) return refuse("WriteSampleData() get an invalid index") > 0;
    Track& t = tracks_[index];
    if (!running_ || t.stopped || io_failed_) return refuse("pushBuffer called before start") > 0;
    take(t, data, time_us, flags);
    return true;  // what is wrong with a sample shows at the next one, and at stop
  }

  bool stop() override {
    if (state_ != State::kStarted) return refuse("stop() is called in invalid state") > 0;
    state_ = State::kStopped;
    if (!running_) return false;
    bool sound = true;
    for (Track& t : tracks_) {
      finish(t);
      sound = sound && !t.malformed;
    }
    Box size;
    size.u64(at_ - mdat_at_);
    put(mdat_at_ + 8, size.data());
    write_moov();
    return sound && !io_failed_;
  }

  int64_t track_count() const override { return state_ == State::kStopped ? -1 : int64_t(tracks_.size()); }
  const Format* track_format(size_t track) const override {
    return state_ == State::kStopped || track >= tracks_.size() ? nullptr : &tracks_[track].format;
  }

 private:
  enum class State { kInitialized, kStarted, kStopped };
  static constexpr char kVersionKey[] = "com.android.version";

  static int64_t refuse(const char* why) {
    log::error("MediaMuxer", why);
    return -1;
  }

  void put(uint64_t offset, std::span<const uint8_t> data) {
    if (!io_failed_ && !sink_->write_at(offset, data)) {
      io_failed_ = true;
      log::error(kTag, "write failed");
    }
  }

  // convertMessageToMetaData, addSource and the Track's constructor.
  static std::optional<Track> make_track(const Format& f) {
    const FormatValue* mime = f.find("mime");
    if (!mime || mime->type != FormatValue::Type::kString) return std::nullopt;
    Track t;
    t.format = f;
    t.mime = lower(mime->text);
    t.fourcc = fourcc_of(t.mime);
    t.audio = t.mime.rfind("audio/", 0) == 0;
    t.video = t.mime.rfind("video/", 0) == 0;
    t.avc = t.mime == "video/avc";
    t.hevc = t.mime == "video/hevc";
    if (t.video) {
      const auto width = int_of(f, "width"), height = int_of(f, "height");
      if (!width || !height || *width <= 0 || *height <= 0) return std::nullopt;
      for (const auto& [a, b] : {std::pair{"sar-width", "sar-height"}, {"display-width", "display-height"}}) {
        const auto x = int_of(f, a), y = int_of(f, b);
        if ((x || y) && (x.value_or(-1) <= 0 || y.value_or(-1) <= 0)) return std::nullopt;
      }
    } else if (t.audio) {
      const auto channels = int_of(f, "channel-count"), rate = int_of(f, "sample-rate");
      if (!channels || !rate || *rate <= 0 || *channels < 0) return std::nullopt;
      t.time_scale = *rate;
    }
    if (!t.fourcc) {
      log::error(kTag, "Unsupported mime '" + mime->text + "'");
      return std::nullopt;
    }
    if (const auto scale = int_of(f, "time-scale"); scale && *scale > 0) t.time_scale = *scale;

    const Bytes* csd0 = buffer_of(f, "csd-0");
    const Bytes* csd1 = buffer_of(f, "csd-1");
    if (csd0 && !csd0->empty()) {
      if (t.avc && csd1) t.config = avcc_of(*csd0, *csd1);
      if (t.hevc) t.config = hvcc_of(*csd0, false).value_or(Bytes{});
      if (t.mime == "video/av01" || t.mime == "video/mp4v-es" || t.mime == "audio/mp4a-latm") t.config = *csd0;
      t.got_config = !t.config.empty();
    }
    return t;
  }

  static void malform(Track& t) { t.malformed = t.stopped = true; }

  // threadEntry: one sample of the track.
  void take(Track& t, std::span<const uint8_t> data, int64_t time_us, uint32_t flags) {
    if (data.empty()) {
      if (!(flags & kEndOfStream)) return;
      if (time_us > 0) {
        t.final_duration_us = time_us - t.previous_us - t.previous_paused_us;
        if (t.final_duration_us >= 0) t.final_duration_ticks = t.ticks(t.final_duration_us);
      }
      t.stopped = true;
      return;
    }
    if (flags & kCodecConfig) {
      if (t.got_config && t.frames > 0) return;  // "ignoring additional CSD for video track after first frame"
      if ((t.avc || t.hevc) && !t.config.empty()) return malform(t);  // "Already have codec specific data"
      if (t.avc || t.hevc) {
        const auto config = t.avc ? avcc_from_sample(data)
                            : starts_with_code(data) ? hvcc_of(data, true)
                            : data.size() < 23 ? std::nullopt : std::optional(Bytes(data.begin(), data.end()));
        if (!config) return malform(t);
        t.config = *config;
      } else if (t.mime == "video/av01" || t.mime == "video/mp4v-es" || t.mime == "audio/mp4a-latm") {
        t.config.assign(data.begin(), data.end());
      }
      t.got_config = true;
      return;
    }
    if (!t.video && !t.audio && int64_t(data.size()) >= kMaxMetadataSize) return malform(t);
    if (flags & kMuxerData) {
      log::warn(kTag, "Ignoring bad muxer data block");  // Exif, for pictures only
      return;
    }
    ++t.frames;
    if (t.prefixed() && starts_with_code(data)) data = data.subspan(4);
    const auto size = uint32_t(data.size() + (t.prefixed() ? 4 : 0));
    const bool sync = (flags & kSyncFrame) != 0;
    if (t.video && !t.got_key_frame) {
      if (!sync) return;  // "Skip non-key frame"
      t.got_key_frame = true;
    }
    if (!time(t, time_us, size, sync)) return malform(t);

    Bytes copy = t.prefixed() ? with_lengths(data) : Bytes(data.begin(), data.end());
    if (tracks_.size() == 1) {
      if (t.chunks.empty()) t.chunks.push_back(at_);
      put(at_, copy);
      at_ += copy.size();
      return;
    }
    t.pending.push_back(std::move(copy));
    if (t.chunk_us == 0) {
      t.chunk_us = t.last_us;
    } else if (t.last_us - t.chunk_us > kInterleaveDurationUs) {
      ++t.chunk_count;
      if (t.chunk_count == 1 || t.last_chunk_samples != t.pending.size()) {
        t.last_chunk_samples = t.pending.size();
        t.samples_per_chunk.push_back({t.chunk_count, uint32_t(t.last_chunk_samples), 1});
      }
      write_chunk(t);
      t.chunk_us = t.last_us;
    }
  }

  // The sample's lines in the tables of times; false for times no file can hold.
  bool time(Track& t, int64_t time_us, uint32_t size, bool sync) {
    int64_t us = time_us + t.first_offset_us;
    const bool first = t.sizes.empty();
    if (first) {
      if (us < 0) {
        if (us == INT64_MIN) return false;
        t.first_offset_us = -us;
        us = 0;
      }
      if (start_us_ < 0 || start_us_ > us) start_us_ = us;
      t.start_us = t.previous_paused_us = us;
    }
    us -= t.previous_paused_us;
    if (us < 0) return false;
    if (t.video) {
      // The decoding time is the presentation time, made to grow.
      int64_t decoding = time_us - t.previous_paused_us;
      const int64_t step = std::max<int64_t>(100, (1000000 + t.time_scale - 1) / t.time_scale);
      decoding = t.last_decoding_us < 0 ? std::max<int64_t>(0, decoding) : std::max(t.last_decoding_us + step, decoding);
      t.last_decoding_us = decoding;
      const int64_t offset_us = us + kMaxCttsOffsetTimeUs - decoding;
      if (offset_us < 0) return false;
      us = decoding;
      t.ctts_ticks = t.ticks(offset_us);
      if (t.ctts_ticks > 0xffffffffLL) return false;
      if (first) {
        t.last_ctts_ticks = t.min_ctts_ticks = t.max_ctts_ticks = t.ctts_ticks;
        t.offsets.push_back({1, uint32_t(t.ctts_ticks)});
        t.ctts_count = 0;
      } else {
        if (t.ctts_ticks != t.last_ctts_ticks) {
          t.offsets.push_back({t.ctts_count, uint32_t(t.last_ctts_ticks)});
          t.last_ctts_ticks = t.ctts_ticks;
          t.ctts_count = 1;
        } else {
          ++t.ctts_count;
        }
        if (t.ctts_ticks > t.max_ctts_ticks) {
          t.max_ctts_ticks = t.ctts_ticks;
        } else if (t.ctts_ticks < t.min_ctts_ticks) {
          t.min_ctts_ticks = t.ctts_ticks;
          t.min_ctts_us = offset_us;
        }
      }
    }
    t.duration_us = std::max(t.duration_us, us);
    int64_t duration = t.ticks(us) - t.ticks(t.last_us);
    if (duration < 0) {
      log::error(kTag, "do not support out of order frames (timestamp: " + std::to_string(us) + " < last: " + std::to_string(t.last_us) + ")");
      return false;
    }
    t.previous_us = us;
    // A duration less than 0.1 ms from the last one is taken for it.
    if (t.last_duration_ticks && duration != t.last_duration_ticks) {
      const int64_t delta_us = ((t.last_duration_ticks - duration) * 1000000 + t.time_scale / 2) / t.time_scale;
      if (delta_us > -100 && delta_us < 100) {
        duration = t.last_duration_ticks;
        us += delta_us;
      }
    }
    t.sizes.push_back(size);
    if (t.sizes.size() > 2) {
      if (t.last_duration_ticks && duration != t.last_duration_ticks) {
        t.times.push_back({t.stts_count, uint32_t(t.last_duration_ticks)});
        t.stts_count = 1;
      } else {
        ++t.stts_count;
      }
    }
    t.last_duration_us = us - t.last_us;
    t.last_duration_ticks = duration;
    t.last_us = us;
    if (sync) t.sync.push_back(uint32_t(t.sizes.size()));
    return true;
  }

  // addMultipleLengthPrefixedSamples_l: each unit after its length instead of its start code. As there, a start code
  // counts for four bytes, so that a unit before one of three loses its last byte.
  static Bytes with_lengths(std::span<const uint8_t> data) {
    Bytes out;
    const auto unit = [&](std::span<const uint8_t> u) {
      for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(u.size() >> shift));
      out.insert(out.end(), u.begin(), u.end());
    };
    size_t begin = 0;
    for (size_t i = 0; i + 2 < data.size();) {
      if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
        const size_t next = i + 3;
        unit(data.subspan(begin, next - begin >= 4 ? next - begin - 4 : 0));
        begin = i = next;
      } else {
        ++i;
      }
    }
    unit(data.subspan(begin));
    return out;
  }

  void write_chunk(Track& t) {
    t.chunks.push_back(at_);
    for (const Bytes& sample : t.pending) {
      put(at_, sample);
      at_ += sample.size();
    }
    t.pending.clear();
  }

  // The end of threadEntry: the last lines of the tables.
  void finish(Track& t) {
    t.stopped = true;
    if (!t.sizes.empty()) {
      if (t.video && t.sync.empty()) t.malformed = true;
      // checkCodecSpecificData
      const bool wants_config = t.avc || t.hevc || t.mime == "video/av01" || t.mime == "video/mp4v-es" || t.mime == "audio/mp4a-latm";
      if (wants_config && t.config.empty()) {
        log::error(kTag, "Missing codec specific data");
        t.malformed = true;
      }
    }
    if (t.sizes.empty()) return;
    if (tracks_.size() == 1) {
      t.samples_per_chunk.push_back({1, uint32_t(t.sizes.size()), 1});
    } else if (!t.pending.empty()) {
      t.samples_per_chunk.push_back({++t.chunk_count, uint32_t(t.pending.size()), 1});
      write_chunk(t);
    }
    const auto entry = [&](uint32_t count, int64_t ticks) { t.times.push_back({count, uint32_t(ticks)}); };
    if (t.sizes.size() == 1) {
      if (t.final_duration_us < 0) t.last_duration_us = t.last_duration_ticks = 0;
      entry(t.stts_count, t.final_duration_us >= 0 ? t.final_duration_ticks : 0);
    } else if (t.final_duration_us >= 0) {
      entry(t.stts_count, t.last_duration_ticks);
      entry(1, t.final_duration_ticks);
    } else {
      entry(t.stts_count + 1, t.last_duration_ticks);  // the last sample lasts as long as the one before
    }
    if (t.video && t.ctts_count > 0) t.offsets.push_back({t.ctts_count, uint32_t(t.last_ctts_ticks)});
    t.duration_us += t.final_duration_us >= 0 ? t.final_duration_us : t.last_duration_us;
  }

  // --- moov ---

  int64_t start_offset_us(const Track& t) const { return t.start_us != -1 && t.start_us != start_us_ ? t.start_us - start_us_ : 0; }
  int64_t duration_us(const Track& t) const { return t.duration_us + start_offset_us(t) + frames_offset_us_; }
  static int64_t scaled(double us, int32_t scale) { return int64_t((us * scale + 5E5) / 1E6); }

  void write_moov() {
    int64_t duration = 0;
    for (const Track& t : tracks_) duration = std::max(duration, duration_us(t));
    const uint32_t now = mpeg4_time();
    Box b;
    b.begin("moov");
    b.begin("mvhd");
    b.u32(0);
    b.u32(now);
    b.u32(now);
    b.u32(uint32_t(kMovieTimeScale));
    b.u32(uint32_t(scaled(double(duration), kMovieTimeScale)));
    b.u32(0x10000);  // rate
    b.u16(0x100);    // volume
    b.u16(0);
    b.u32(0);
    b.u32(0);
    write_matrix(b, 0);
    for (int i = 0; i < 6; ++i) b.u32(0);
    b.u32(uint32_t(tracks_.size() + 1));
    b.end();
    if (place_) write_place(b);
    write_meta(b);
    // The movie starts sooner by the longest wait of pictures out of order.
    int64_t least = kMaxCttsOffsetTimeUs;
    for (const Track& t : tracks_) least = std::min(least, t.min_ctts_offset_us());
    frames_offset_us_ = least - kMaxCttsOffsetTimeUs;
    start_us_ += frames_offset_us_;
    for (const Track& t : tracks_) write_track(b, t, now);
    b.end();

    const auto size = int64_t(b.data().size());
    if (size + 8 > free_size_) {  // "The mp4 file will not be streamable."
      put(at_, b.data());
      return;
    }
    Box rest;
    rest.bytes(b.data());
    rest.u32(uint32_t(free_size_ - size));
    rest.text("free");
    put(free_at_, rest.data());
  }

  void write_place(Box& b) const {
    char text[40];
    const auto degrees = [](int32_t x) { return std::pair(std::abs(x) / 10000, std::abs(x) % 10000); };
    const auto [lat, lat_part] = degrees(place_->first);
    const auto [lon, lon_part] = degrees(place_->second);
    std::snprintf(text, sizeof text, "%c%02d.%04d%c%03d.%04d/", place_->first < 0 ? '-' : '+', lat, lat_part,
                  place_->second < 0 ? '-' : '+', lon, lon_part);
    b.begin("udta");
    b.begin("\xA9xyz");
    b.u32(0x001215c7);  // the text's length, and its language
    b.text(text);
    b.end();
    b.end();
  }

  void write_meta(Box& b) const {
    if (release_.empty()) return;
    const std::string_view key = kVersionKey;
    b.begin("meta");
    b.begin("hdlr");
    b.u32(0);
    b.u32(0);
    b.text("mdta");
    for (int i = 0; i < 3; ++i) b.u32(0);
    b.u8(0);
    b.end();
    b.begin("keys");
    b.u32(0);
    b.u32(1);
    b.u32(uint32_t(key.size() + 8));
    b.text("mdta");
    b.text(key);
    b.end();
    b.begin("ilst");
    b.begin(1u);
    b.begin("data");
    b.u32(1);  // UTF-8
    b.u32(0);
    b.text(release_);
    b.end();
    b.end();
    b.end();
    b.end();
  }

  void write_track(Box& b, const Track& t, uint32_t now) const {
    b.begin("trak");
    b.begin("tkhd");
    b.u32(7);
    b.u32(now);
    b.u32(now);
    b.u32(t.id);
    b.u32(0);
    b.u32(uint32_t(scaled(double(duration_us(t)), kMovieTimeScale)));
    b.u32(0);
    b.u32(0);
    b.u16(0);
    b.u16(0);
    b.u16(t.audio ? 0x100 : 0);
    b.u16(0);
    write_matrix(b, t.rotation);
    const auto shown = [&](const char* display, const char* coded) {
      return t.video ? uint32_t(int_of(t.format, display).value_or(int_of(t.format, coded).value_or(0))) << 16 : 0;
    };
    b.u32(shown("display-width", "width"));
    b.u32(shown("display-height", "height"));
    b.end();
    write_edits(b, t);
    b.begin("mdia");
    b.begin("mdhd");
    const int64_t duration = scaled(double(duration_us(t)), t.time_scale);
    if (duration > int64_t(UINT32_MAX)) {
      b.u32(1 << 24);
      b.u64(now);
      b.u64(now);
      b.u32(uint32_t(t.time_scale));
      b.u64(uint64_t(duration));
    } else {
      b.u32(0);
      b.u32(now);
      b.u32(now);
      b.u32(uint32_t(t.time_scale));
      b.u32(uint32_t(duration));
    }
    const FormatValue* language = t.format.find("language");
    uint32_t code = 0;
    if (language && language->text.size() > 2) {
      for (int i = 0; i < 3; ++i) code = code << 5 | (uint32_t(language->text[size_t(i)]) & 0x1f);
    }
    b.u16(code);
    b.u16(0);
    b.end();
    b.begin("hdlr");
    b.u32(0);
    b.u32(0);
    b.text(t.audio ? "soun" : t.video ? "vide" : "meta");
    for (int i = 0; i < 3; ++i) b.u32(0);
    b.c_string(t.audio ? "SoundHandle" : t.video ? "VideoHandle" : "MetadHandle");
    b.end();
    b.begin("minf");
    b.begin(t.audio ? "smhd" : t.video ? "vmhd" : "nmhd");
    b.u32(t.video ? 1 : 0);
    if (t.audio) b.u32(0);
    if (t.video) b.u64(0);
    b.end();
    b.begin("dinf");
    b.begin("dref");
    b.u32(0);
    b.u32(1);
    b.begin("url ");
    b.u32(1);
    b.end();
    b.end();
    b.end();
    write_tables(b, t);
    b.end();
    b.end();
    b.end();
  }

  // writeEdtsBox.
  void write_edits(Box& b, const Track& t) const {
    std::vector<std::array<uint32_t, 2>> edits;  // duration in the movie's scale, time in the track's (-1: nothing)
    const int64_t late = start_offset_us(t);
    const auto length = int64_t((double(t.duration_us) * kMovieTimeScale + 5E5) / 1E6);
    const auto edit = [&](int64_t duration, int64_t media) { edits.push_back({uint32_t(duration), uint32_t(media)}); };
    const int64_t first_ticks = scaled(double(t.first_offset_us), kMovieTimeScale);
    if (frames_offset_us_ == 0) {
      if (late > 0) {
        edit(scaled(double(late), kMovieTimeScale), -1);
        edit(length, 0);
      } else if (t.first_offset_us > 0 && length >= first_ticks) {
        edit(length - first_ticks, scaled(double(t.first_offset_us), t.time_scale));
      }
    } else if (late == -frames_offset_us_) {
      if (t.reordered()) {
        edit(length, scaled(double(late), t.time_scale));
      } else if (t.first_offset_us > 0) {
        edit(length - first_ticks, scaled(double(t.first_offset_us), t.time_scale));
      }
    } else if (late > -frames_offset_us_) {
      const int64_t own = t.reordered() ? t.min_ctts_offset_us() - kMaxCttsOffsetTimeUs : 0;
      const int64_t shift = late + frames_offset_us_ + own;
      const int64_t shift_ticks = scaled(double(shift), kMovieTimeScale);
      if (shift_ticks > 0) {
        edit(shift_ticks, -1);
        edit(length, 0);
      } else if (shift_ticks < 0) {
        edit(length, std::abs(int64_t((double(shift) * t.time_scale - 5E5) / 1E6)));
      }
    }
    if (edits.empty()) return;
    b.begin("edts");
    b.begin("elst");
    b.u32(0);
    b.u32(uint32_t(edits.size()));
    for (const auto& e : edits) {
      b.u32(e[0]);
      b.u32(e[1]);
      b.u32(0x10000);
    }
    b.end();
    b.end();
  }

  template <size_t N>
  static void write_table(Box& b, const char* name, const std::vector<std::array<uint32_t, N>>& lines) {
    b.begin(name);
    b.u32(0);
    b.u32(uint32_t(lines.size()));
    for (const auto& line : lines) {
      for (uint32_t v : line) b.u32(v);
    }
    b.end();
  }

  static void write_tables(Box& b, const Track& t) {
    b.begin("stbl");
    if (!t.sizes.empty() && !t.malformed) {
      b.begin("stsd");
      b.u32(0);
      b.u32(1);
      b.begin(t.fourcc);
      if (t.audio) {
        write_sound(b, t);
      } else if (t.video) {
        write_picture(b, t);
      } else {
        const FormatValue* mime = t.format.find("mime");
        b.c_string(mime->text);
        b.c_string(mime->text);
      }
      b.end();
      b.end();
      write_table(b, "stts", t.times);
      if (t.video && t.reordered()) {
        auto offsets = t.offsets;
        const int64_t delta = t.ticks(t.min_ctts_us);
        for (auto& line : offsets) line[1] = delta > int64_t(line[1]) ? 0 : uint32_t(line[1] - delta);
        write_table(b, "ctts", offsets);
      }
      if (t.video) {
        b.begin("stss");
        b.u32(0);
        b.u32(uint32_t(t.sync.size()));
        for (uint32_t v : t.sync) b.u32(v);
        b.end();
      }
      b.begin("stsz");
      b.u32(0);
      b.u32(0);
      b.u32(uint32_t(t.sizes.size()));
      for (uint32_t v : t.sizes) b.u32(v);
      b.end();
      write_table(b, "stsc", t.samples_per_chunk);
      b.begin("co64");
      b.u32(0);
      b.u32(uint32_t(t.chunks.size()));
      for (uint64_t v : t.chunks) b.u64(v);
      b.end();
    }
    b.end();
  }

  // generateEsdsSize: a length in groups of seven bits.
  static Bytes descriptor_length(size_t n) {
    Bytes out = {uint8_t(n & 0x7f)};
    while (n >>= 7) out.insert(out.begin(), uint8_t(0x80 | (n & 0x7f)));
    return out;
  }

  static void write_esds(Box& b, const Track& t) {
    const size_t n = t.config.size();
    const Bytes info = descriptor_length(n), decoder = descriptor_length(n + info.size() + 14),
                stream = descriptor_length(n + info.size() + decoder.size() + 21);
    b.begin("esds");
    b.u32(0);
    b.u8(3);
    b.bytes(stream);
    b.u16(0);
    b.u8(t.audio ? 0 : 0x1f);
    b.u8(4);
    b.bytes(decoder);
    b.bytes(t.audio ? Bytes{0x40, 0x15, 0x00, 0x03, 0x00} : Bytes{0x20, 0x11, 0x01, 0x77, 0x00});  // object, stream, buffer
    const int32_t bitrate = std::max(0, int_of(t.format, "bitrate").value_or(0)), most = int_of(t.format, "max-bitrate").value_or(0);
    b.u32(uint32_t(most > 0 && most >= bitrate ? most : 0));
    b.u32(uint32_t(bitrate));
    b.u8(5);
    b.bytes(info);
    b.bytes(t.config);
    b.bytes(Bytes{6, 1, 2});
    b.end();
  }

  static void write_sound(Box& b, const Track& t) {
    b.u32(0);
    b.u16(0);
    b.u16(1);
    b.u32(0);
    b.u32(0);
    b.u16(uint32_t(int_of(t.format, "channel-count").value_or(0)));
    b.u16(16);
    b.u16(0);
    b.u16(0);
    b.u32(uint32_t(int_of(t.format, "sample-rate").value_or(0)) << 16);
    if (t.mime == "audio/mp4a-latm") {
      write_esds(b, t);
    } else {
      b.begin("damr");
      b.c_string("   ");
      b.u8(0);
      b.u16(0x83ff);
      b.u8(0);
      b.u8(1);
      b.end();
    }
  }

  static void write_picture(Box& b, const Track& t) {
    b.u32(0);
    b.u16(0);
    b.u16(1);
    for (int i = 0; i < 4; ++i) b.u32(0);
    b.u16(uint32_t(int_of(t.format, "width").value_or(0)));
    b.u16(uint32_t(int_of(t.format, "height").value_or(0)));
    b.u32(0x480000);
    b.u32(0x480000);
    b.u32(0);
    b.u16(1);
    b.u8(0);
    b.text(std::string(31, ' '));
    b.u16(0x18);
    b.u16(0xffff);
    if (t.mime == "video/mp4v-es") {
      write_esds(b, t);
    } else if (t.mime == "video/3gpp") {
      b.begin("d263");
      b.u32(0);
      b.u8(0);
      b.u8(10);
      b.u8(0);
      b.end();
    } else {
      Bytes config = t.config;
      if (t.avc && config.size() > 4) config[4] = uint8_t(config[4] | 3);  // lengths of four bytes
      if (t.hevc && config.size() > 21) config[21] = uint8_t(config[21] | 3);
      b.begin(t.avc ? "avcC" : t.hevc ? "hvcC" : "av1C");
      b.bytes(config);
      b.end();
    }
    const int32_t sar_width = int_of(t.format, "sar-width").value_or(0), sar_height = int_of(t.format, "sar-height").value_or(0);
    if (sar_width > 0 && sar_height > 0) {
      b.begin("pasp");
      b.u32(uint32_t(sar_width));
      b.u32(uint32_t(sar_height));
      b.end();
    }
    write_colors(b, t);
  }

  // writeColrBox: MediaFormat's color-standard, color-transfer and color-range as ISO 23001-8 has them.
  static void write_colors(Box& b, const Track& t) {
    const int32_t standard = int_of(t.format, "color-standard").value_or(0), transfer = int_of(t.format, "color-transfer").value_or(0),
                  range = int_of(t.format, "color-range").value_or(0);
    uint32_t primaries = 2, matrix = 2, curve = 2;  // unspecified
    if (standard == 1) primaries = matrix = 1;                 // BT.709
    if (standard == 2) primaries = 5, matrix = 6;              // BT.601 625 lines
    if (standard == 4) primaries = matrix = 6;                 // BT.601 525 lines
    if (standard == 6) primaries = matrix = 9;                 // BT.2020
    if (transfer == 1) curve = 8;                              // linear
    if (transfer == 2) curve = 13;                             // sRGB
    if (transfer == 3) curve = 1;                              // SDR video
    if (transfer == 6) curve = 16;                             // ST 2084
    if (transfer == 7) curve = 18;                             // HLG
    if (primaries == 2 && curve == 2 && range != 1 && range != 2) return;
    b.begin("colr");
    b.text("nclx");
    b.u16(primaries);
    b.u16(curve);
    b.u16(matrix);
    b.u8(range == 1 ? 0x80 : 0);
    b.end();
  }

  std::unique_ptr<MuxerSink> sink_;
  std::string release_;
  State state_ = State::kInitialized;
  bool running_ = false, io_failed_ = false;
  std::vector<Track> tracks_;
  int32_t rotation_ = 0;
  std::optional<std::pair<int32_t, int32_t>> place_;
  uint64_t free_at_ = 0, mdat_at_ = 0, at_ = 0;
  int64_t free_size_ = 0;
  int64_t start_us_ = -1;          // MPEG4Writer::mStartTimestampUs
  int64_t frames_offset_us_ = 0;   // mStartTimeOffsetBFramesUs
};

}  // namespace

std::unique_ptr<Muxer> Muxer::create(int32_t format, std::unique_ptr<MuxerSink> sink, std::string release) {
  if (format != kMpeg4 && format != kThreeGpp && format != kHeif) {
    log::error("MediaMuxer", format == kWebm || format == kOgg ? "[AnyAndroid] pas d'écriture de WebM ni d'Ogg"
                                                              : "MediaMuxer does not support output format " + std::to_string(format));
    return nullptr;
  }
  return std::make_unique<Mp4Muxer>(std::move(sink), std::move(release));
}

}  // namespace aa::bridge::media
