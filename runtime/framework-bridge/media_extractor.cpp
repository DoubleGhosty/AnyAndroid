// MPEG4Extractor, AACExtractor and NuMediaExtractor (media_extractor.h; MP3Extractor:
// media_mp3_extractor.cpp; OggExtractor: media_ogg_extractor.cpp; WAVExtractor:
// media_wav_extractor.cpp), after their sources at android-17.0.0_r1:
// media/module/extractors/mp4/MPEG4Extractor.cpp and SampleTable.cpp,
// media/module/extractors/aac/AACExtractor.cpp, media/libstagefright/NuMediaExtractor.cpp, and
// the track formats as convertMetaDataToMessage (media/libstagefright/Utils.cpp) builds them
// from the metadata convertMessageToMetaData makes of the extractor's AMediaFormat.
#include "framework-bridge/media_extractor.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_amr.h"
#include "framework-bridge/media_csd.h"
#include "framework-bridge/media_flac.h"
#include "framework-bridge/media_fragments.h"
#include "framework-bridge/media_matroska.h"
#include "framework-bridge/media_mp3.h"
#include "framework-bridge/media_mp4_tags.h"
#include "framework-bridge/media_ogg.h"
#include "framework-bridge/media_picture.h"
#include "framework-bridge/media_wav.h"

namespace aa::bridge::media {

size_t MemorySource::read_at(uint64_t offset, std::span<uint8_t> out) {
  if (offset >= bytes_.size()) return 0;
  size_t n = size_t(std::min<uint64_t>(out.size(), bytes_.size() - offset));
  std::memcpy(out.data(), bytes_.data() + offset, n);
  return n;
}

FormatValue& Format::slot(const std::string& key) {
  for (FormatEntry& e : entries_) {
    if (e.key == key) return e.value;
  }
  entries_.push_back(FormatEntry{key, FormatValue{}});
  return entries_.back().value;
}

void Format::set_int32(const std::string& key, int32_t v) {
  FormatValue& s = slot(key);
  s = FormatValue{};
  s.type = FormatValue::Type::kInt32;
  s.number = v;
}

void Format::set_int64(const std::string& key, int64_t v) {
  FormatValue& s = slot(key);
  s = FormatValue{};
  s.type = FormatValue::Type::kInt64;
  s.number = v;
}

void Format::set_string(const std::string& key, std::string v) {
  FormatValue& s = slot(key);
  s = FormatValue{};
  s.type = FormatValue::Type::kString;
  s.text = std::move(v);
}

void Format::set_buffer(const std::string& key, std::vector<uint8_t> v) {
  FormatValue& s = slot(key);
  s = FormatValue{};
  s.type = FormatValue::Type::kBuffer;
  s.bytes = std::move(v);
}

const FormatValue* Format::find(const std::string& key) const {
  for (const FormatEntry& e : entries_) {
    if (e.key == key) return &e.value;
  }
  return nullptr;
}

int64_t Container::duration_us() const {
  int64_t longest = -1;
  if (const FormatValue* v = metadata.find("durationUs")) longest = v->number;
  for (const Track& t : tracks) {
    if (const FormatValue* v = t.format.find("durationUs")) longest = std::max(longest, v->number);
  }
  return longest;
}

namespace {

constexpr uint32_t fourcc(const char (&s)[5]) {
  return uint32_t(uint8_t(s[0])) << 24 | uint32_t(uint8_t(s[1])) << 16 | uint32_t(uint8_t(s[2])) << 8 | uint8_t(s[3]);
}

uint16_t be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t be64(const uint8_t* p) { return uint64_t(be32(p)) << 32 | be32(p + 4); }

// value * scale / origin, truncated, without overflow for any value below 2^63 / scale * origin.
uint64_t scale_down(uint64_t value, uint64_t scale, uint64_t origin) {
  if (origin == 0) return 0;
  return value / origin * scale + value % origin * scale / origin;
}

// ((long double)value * scale) / origin converted to int64_t: truncated towards zero.
int64_t scale_signed(int64_t value, uint64_t scale, uint64_t origin) {
  if (value >= 0) return int64_t(scale_down(uint64_t(value), scale, origin));
  return -int64_t(scale_down(uint64_t(-(value + 1)) + 1, scale, origin));
}

}  // namespace

int64_t ticks_to_us(int64_t ticks, uint32_t timescale) { return scale_signed(ticks, 1000000, timescale); }

namespace {

// --- ESDS (media/module/esds/ESDS.cpp) ---------------------------------------------------------

struct Esds {
  bool ok = false;
  uint8_t object_type = 0;
  uint32_t max_bitrate = 0, avg_bitrate = 0;
  bool has_bitrate = false;
  std::vector<uint8_t> csd;  // DecoderSpecificInfo
};

// A descriptor's tag and size (sizes of up to four bytes of seven bits).
bool descriptor_header(std::span<const uint8_t> d, size_t& at, uint8_t& tag, size_t& size) {
  if (at >= d.size()) return false;
  tag = d[at++];
  size = 0;
  for (int i = 0; i < 4; ++i) {
    if (at >= d.size()) return false;
    uint8_t b = d[at++];
    size = size << 7 | (b & 0x7f);
    if (!(b & 0x80)) return size <= d.size() - at;
  }
  return false;
}

Esds parse_esds(std::span<const uint8_t> d) {
  Esds e;
  size_t at = 0, size = 0;
  uint8_t tag = 0;
  if (!descriptor_header(d, at, tag, size) || tag != 3 || size < 3) return e;
  size_t end = at + size;
  uint8_t flags = d[at + 2];
  at += 3;
  if (flags & 0x80) at += 2;  // dependsOn_ES_ID
  if (flags & 0x40) {         // URL
    if (at >= end) return e;
    at += 1 + d[at];
  }
  if (flags & 0x20) at += 2;  // OCR_ES_Id
  if (at >= end) return e;
  if (!descriptor_header(d, at, tag, size) || tag != 4 || size < 13 || at + size > end) return e;
  size_t config_end = at + size;
  e.object_type = d[at];
  e.max_bitrate = be32(&d[at + 5]);
  e.avg_bitrate = be32(&d[at + 9]);
  e.has_bitrate = true;
  at += 13;
  if (at < config_end) {
    size_t info_size = 0;
    if (!descriptor_header(d, at, tag, info_size) || tag != 5 || at + info_size > config_end) return e;
    e.csd.assign(d.begin() + long(at), d.begin() + long(at + info_size));
  }
  e.ok = true;
  return e;
}

// parseH263ProfileLevelFromD263: H263Profile* and H263Level*, a bit for each.
void set_h263_profile(const std::vector<uint8_t>& d263, Format& f) {
  static constexpr uint8_t kLevels[] = {10, 20, 30, 40, 45, 50, 60, 70};
  if (d263.size() < 7 || d263[6] > 8) return;
  f.set_int32("profile", 1 << d263[6]);
  const auto level = std::find(std::begin(kLevels), std::end(kLevels), d263[5]);
  if (level != std::end(kLevels)) f.set_int32("level", 1 << (level - std::begin(kLevels)));
}

// parseAacProfileFromCsd: MediaCodecInfo.CodecProfileLevel.AACObject* of the object type.
std::optional<int32_t> aac_profile_from_csd(const std::vector<uint8_t>& csd) {
  if (csd.size() < 2) return std::nullopt;
  uint16_t aot = be16(csd.data());
  aot = (aot & 0xF800) == 0xF800 ? uint16_t(32 + ((aot >> 5) & 0x3F)) : uint16_t(aot >> 11);
  switch (aot) {
    case 1: case 2: case 3: case 4: case 5: case 6: case 17: case 23: case 29: case 39: case 42:
      return int32_t(aot);  // AACObjectMain... AACObjectXHE have the object type's value
    default:
      return std::nullopt;
  }
}

// --- avcC and hvcC (parseAvcProfileLevelFromAvcc, parseHevcProfileLevelFromHvcc) ---------------

void avc_profile_level(const std::vector<uint8_t>& avcc, Format& f) {
  if (avcc.size() < 4 || avcc[0] != 1) return;
  uint8_t profile = avcc[1], constraints = avcc[2], level = avcc[3];
  static const std::pair<uint8_t, int32_t> kLevels[] = {
      {9, 0x2}, {10, 0x1}, {11, 0x4}, {12, 0x8}, {13, 0x10}, {20, 0x20}, {21, 0x40}, {22, 0x80}, {30, 0x100},
      {31, 0x200}, {32, 0x400}, {40, 0x800}, {41, 0x1000}, {42, 0x2000}, {50, 0x4000}, {51, 0x8000},
      {52, 0x10000}, {60, 0x20000}, {61, 0x40000}, {62, 0x80000}};
  static const std::pair<uint8_t, int32_t> kProfiles[] = {{66, 0x1},   {77, 0x2},   {88, 0x4},  {100, 0x8},
                                                          {110, 0x10}, {122, 0x20}, {244, 0x40}};
  const std::pair<uint8_t, int32_t>* p = nullptr;
  for (const auto& e : kProfiles) {
    if (e.first == profile) p = &e;
  }
  if (!p) return;
  int32_t codec_profile = p->second;
  if (profile == 66 && (constraints & 0x40)) {
    codec_profile = 0x10000;  // AVCProfileConstrainedBaseline
  } else if (profile == 100 && (constraints & 0x0C) == 0x0C) {
    codec_profile = 0x80000;  // AVCProfileConstrainedHigh
  }
  f.set_int32("profile", codec_profile);
  for (const auto& e : kLevels) {
    if (e.first != level) continue;
    int32_t codec_level = e.second;
    if (level == 11 && (profile == 66 || profile == 77 || profile == 88)) {
      codec_level = (constraints & 0x10) ? 0x2 : 0x4;  // AVCLevel1b, AVCLevel11
    }
    f.set_int32("level", codec_level);
    break;
  }
}

void hevc_profile_level(const std::vector<uint8_t>& hvcc, Format& f) {
  if (hvcc.size() < 13 || hvcc[0] != 1) return;
  uint8_t profile = hvcc[1] & 0x1F, tier = (hvcc[1] & 0x20) >> 5, level = hvcc[12];
  int32_t codec_profile = 0;
  if (profile == 1 || profile == 3) {
    codec_profile = 1;  // HEVCProfileMain (Main Still Picture decoded as Main)
  } else if (profile == 2) {
    codec_profile = 2;  // HEVCProfileMain10
  } else if (hvcc[2] & 0x40) {
    codec_profile = 1;
  } else if (hvcc[2] & 0x20) {
    codec_profile = 2;
  } else {
    return;  // the format range extensions (Main 4:0:0, 4:4:4) are not told apart here
  }
  f.set_int32("profile", codec_profile);
  static const uint8_t kLevels[] = {30, 60, 63, 90, 93, 120, 123, 150, 153, 156, 180, 183, 186};
  for (size_t i = 0; i < sizeof kLevels; ++i) {
    // HEVCMainTierLevel1 = 0x1, HEVCHighTierLevel1 = 0x2, each level four times the previous.
    if (kLevels[i] == level) f.set_int32("level", int32_t(1u << (2 * i + tier)));
  }
}

// csd-0 and csd-1 of an avcC: each SPS, then each PPS, after a start code (copyNALUToABuffer).
bool split_avcc(const std::vector<uint8_t>& avcc, std::vector<uint8_t>& sps, std::vector<uint8_t>& pps) {
  if (avcc.size() < 7 || avcc[0] != 1) return false;
  size_t at = 6;
  auto take = [&](size_t count, std::vector<uint8_t>& out) {
    for (size_t i = 0; i < count; ++i) {
      if (avcc.size() - at < 2) return false;
      size_t n = be16(&avcc[at]);
      at += 2;
      if (avcc.size() - at < n) return false;
      out.insert(out.end(), {0, 0, 0, 1});
      out.insert(out.end(), avcc.begin() + long(at), avcc.begin() + long(at + n));
      at += n;
    }
    return true;
  };
  if (!take(avcc[5] & 31, sps)) return false;
  if (at >= avcc.size()) return false;
  size_t pps_count = avcc[at++];
  return take(pps_count, pps);
}

// csd-0 of an hvcC: every NAL unit of its arrays after a start code.
bool hvcc_csd(const std::vector<uint8_t>& hvcc, std::vector<uint8_t>& csd) {
  if (hvcc.size() < 23 || (hvcc[0] != 1 && hvcc[0] != 0)) return false;
  size_t at = 22;
  size_t arrays = hvcc[at++];
  for (size_t i = 0; i < arrays; ++i) {
    if (hvcc.size() - at < 3) return false;
    size_t nals = be16(&hvcc[at + 1]);
    at += 3;
    for (size_t j = 0; j < nals; ++j) {
      if (hvcc.size() - at < 2) return false;
      size_t n = be16(&hvcc[at]);
      at += 2;
      if (hvcc.size() - at < n) return false;
      csd.insert(csd.end(), {0, 0, 0, 1});
      csd.insert(csd.end(), hvcc.begin() + long(at), hvcc.begin() + long(at + n));
      at += n;
    }
  }
  return true;
}

}  // namespace

bool set_avc_config(const std::vector<uint8_t>& avcc, Format& f) {
  std::vector<uint8_t> sps, pps;
  if (!split_avcc(avcc, sps, pps)) return false;
  avc_profile_level(avcc, f);
  f.set_buffer("csd-0", std::move(sps));
  f.set_buffer("csd-1", std::move(pps));
  return true;
}

bool set_hevc_config(const std::vector<uint8_t>& hvcc, Format& f) {
  std::vector<uint8_t> csd;
  if (!hvcc_csd(hvcc, csd)) return false;
  f.set_buffer("csd-0", std::move(csd));
  hevc_profile_level(hvcc, f);
  return true;
}

void set_aac_profile(const std::vector<uint8_t>& csd, Format& f) {
  if (const auto profile = aac_profile_from_csd(csd)) f.set_int32("profile", *profile);
}

namespace {

// isHdr10or10Plus.
bool is_hdr10(const Format& f) {
  const FormatValue* transfer = f.find("color-transfer");
  return transfer ? transfer->number == 6 : f.find("hdr-static-info") != nullptr;  // kColorTransferST2084
}

}  // namespace

void set_hevc_hdr10(Format& f) {
  if (const FormatValue* profile = f.find("profile"); profile && profile->number == 2 && is_hdr10(f)) {
    f.set_int32("profile", 0x1000);  // HEVCProfileMain10HDR10
  }
}

// parseVp9ProfileLevelFromCsd: features of an id, a length and a value.
void set_vp9_profile(const std::vector<uint8_t>& csd, Format& f) {
  for (size_t at = 0; csd.size() - at >= 2;) {
    const uint8_t id = csd[at], length = csd[at + 1];
    at += 2;
    if (length > csd.size() - at) break;
    if (id == 1 && length >= 1 && csd[at] <= 3) {
      f.set_int32("profile", is_hdr10(f) && csd[at] >= 2 ? 0x400 << csd[at] : 1 << csd[at]);  // VP9Profile2HDR is 0x1000
    } else if (id == 2 && length >= 1) {
      static constexpr uint8_t kLevels[] = {10, 11, 20, 21, 30, 31, 40, 41, 50, 51, 52, 60, 61, 62};
      const auto* level = std::find(std::begin(kLevels), std::end(kLevels), csd[at]);
      if (level != std::end(kLevels)) f.set_int32("level", 1 << (level - kLevels));
    }
    at += length;
  }
}

// parseAV1ProfileLevelFromCsd.
void set_av1_profile(const std::vector<uint8_t>& csd, Format& f) {
  if (csd.size() < 4 || csd[0] != 0x81) return;
  const bool ten_bits = csd[2] & 0x40;
  if (csd[1] >> 5 == 0) f.set_int32("profile", !ten_bits ? 1 : is_hdr10(f) ? 0x1000 : 2);  // AV1ProfileMain8, Main10HDR10, Main10
  if (const int level = csd[1] & 0x1f; level <= 23) f.set_int32("level", 1 << level);
}

void set_colors(int primaries, int transfer, int matrix, bool full_range, Format& f) {
  const PlatformColors colors = platform_colors(primaries, transfer, matrix, full_range);
  f.set_int32("color-range", colors.range);
  if (colors.standard != 0) f.set_int32("color-standard", colors.standard);
  if (colors.transfer != 0) f.set_int32("color-transfer", colors.transfer);
}

namespace {

// --- MP4 ---------------------------------------------------------------------------------------

// What gapless playback takes from a track's edit list.
struct EditList {
  bool needs_processing = false;
  int64_t media_time = 0;
  uint64_t segment_duration = 0;
  uint32_t timescale = 0;  // the mdhd's, with its duration
  int64_t mdhd_duration_us = 0;
};

// What parseChunk gathers about a track before it becomes a Track.
struct TrakInfo {
  bool skip = false;
  std::optional<int32_t> track_id;
  std::optional<int64_t> duration_us;  // tkhd
  int32_t rotation = 0;
  int32_t display_width = 0, display_height = 0;
  bool has_tkhd = false;
  // elst
  EditList edits;
  int64_t elst_shift_start_ticks = 0;
  uint64_t elst_initial_empty_edit_ticks = 0;  // movie timescale
  // mdhd
  uint32_t timescale = 0;
  std::string language;
  bool has_mdhd = false;
  // stsd
  std::string mime = "application/octet-stream";
  uint32_t entry = 0;
  int32_t width = 0, height = 0;
  std::optional<int32_t> sar_width, sar_height;
  std::optional<int32_t> channels, sample_rate;
  std::optional<int32_t> aac_profile;
  std::optional<int32_t> bitrate, max_bitrate;
  std::vector<uint8_t> avcc, hvcc, esds, d263;
  std::vector<uint8_t> csd0;  // of an av1C, or made from a vpcC
  struct Colors {
    int primaries, transfer, matrix;
    bool full_range;
  };
  std::optional<Colors> colors;
  bool has_esds = false;
  // stbl
  bool has_stbl = false;
  std::vector<std::pair<uint32_t, uint32_t>> stts;  // count, delta
  std::vector<std::pair<uint32_t, int32_t>> ctts;   // count, offset
  struct Stsc {
    uint32_t first_chunk, samples_per_chunk;
  };
  std::vector<Stsc> stsc;
  std::vector<uint32_t> sizes;
  uint32_t constant_size = 0;
  uint32_t sample_count = 0;
  bool has_sizes = false;
  std::vector<uint64_t> chunk_offsets;
  bool has_stss = false;
  std::vector<uint32_t> stss;
};

class Mp4Parser {
 public:
  Mp4Parser(Container& out, bool quicktime, uint64_t source_size)
      : out_(out), tags_(out.metadata), quicktime_(quicktime), source_size_(source_size) {}
  bool parse_moov(std::span<const uint8_t> moov, std::string* error);
  // The first moof before any mdat: the tracks' samples are those of the fragments.
  void set_fragments(uint64_t first_moof, const std::vector<Segment>& segments);
  bool has_video = false, has_audio = false;

 private:
  bool parse_children(std::span<const uint8_t> d, int depth, std::vector<uint32_t>& path);
  bool parse_box(uint32_t type, std::span<const uint8_t> body, int depth, std::vector<uint32_t>& path);
  bool parse_sample_entry(uint32_t type, std::span<const uint8_t> body, int depth, std::vector<uint32_t>& path);
  bool update_from_esds(std::span<const uint8_t> esds);
  void finish_track();
  const std::pair<uint32_t, uint32_t>* find_trex(int32_t track_id) const {
    const auto it = std::find_if(trex_.begin(), trex_.end(), [&](const auto& t) { return t.first == uint32_t(track_id); });
    return it == trex_.end() ? nullptr : &*it;
  }
  void edit_list_gapless(const EditList& e, int64_t rate, Format& f) const;
  bool parse_comment(uint32_t type, std::span<const uint8_t> body);

  Container& out_;
  Mp4Tags tags_;
  bool quicktime_;  // mIsQT: the ftyp's major brand is "qt  "
  uint64_t source_size_;
  uint32_t header_timescale_ = 0;
  std::optional<TrakInfo> trak_;
  std::vector<EditList> edits_;  // of the tracks of out_
  std::vector<std::pair<uint32_t, uint32_t>> trex_;  // the tracks and their default sample durations
  std::string comment_mean_, comment_name_, comment_data_;  // of a '----' box
};

// moov/meta/ilst, where QuickTime keeps its own (underQTMetaPath): the values of the names in moov/meta/keys.
bool under_quicktime_ilst(const std::vector<uint32_t>& path) {
  return path.size() >= 3 && path[0] == fourcc("moov") && path[1] == fourcc("meta") && path[2] == fourcc("ilst");
}

// moov/udta/meta/ilst, where iTunes keeps its metadata (underMetaDataPath).
bool under_ilst(const std::vector<uint32_t>& path) {
  return path.size() >= 5 && path[0] == fourcc("moov") && path[1] == fourcc("udta") && path[2] == fourcc("meta") &&
         path[3] == fourcc("ilst");
}

bool Mp4Parser::parse_children(std::span<const uint8_t> d, int depth, std::vector<uint32_t>& path) {
  size_t at = 0;
  while (at < d.size()) {
    if (d.size() - at >= 4 && be32(&d[at]) == 0) {  // "not allowed for non-toplevel atoms, skip it"
      at += 4;
      continue;
    }
    if (d.size() - at < 8) return false;
    uint64_t size = be32(&d[at]);
    uint32_t type = be32(&d[at + 4]);
    size_t header = 8;
    if (size == 1) {
      if (d.size() - at < 16) return false;
      size = be64(&d[at + 8]);
      header = 16;
    }
    if (size < header || size > d.size() - at) return false;
    std::span<const uint8_t> body = d.subspan(at + header, size_t(size) - header);
    path.push_back(type);
    bool ok = parse_box(type, body, depth, path);
    path.pop_back();
    if (!ok) return false;
    at += size_t(size);
  }
  return true;
}

bool Mp4Parser::parse_box(uint32_t type, std::span<const uint8_t> b, int depth, std::vector<uint32_t>& path) {
  if (path.size() == 5 && under_ilst(path) && type != fourcc("cprt") && type != fourcc("covr")) {
    return parse_children(b, depth + 1, path);
  }
  switch (type) {
    case fourcc("udta"):  // the movie's, or a track's
      return path.size() <= 3 ? parse_children(b, depth + 1, path) : true;
    case fourcc("meta"):  // the movie's: a track's is not looked into
      if (path.size() == 2) return parse_children(b, depth + 1, path);
      if (path.size() != 3 || path[1] != fourcc("udta")) return true;
      if (b.size() < 4) return false;
      if (be32(&b[0]) != 0) return true;  // not a meta box of MPEG-4: skipped
      return parse_children(b.subspan(4), depth + 1, path);
    case fourcc("ilst"):
      return (path.size() == 4 && path[2] == fourcc("meta")) || (path.size() == 3 && path[1] == fourcc("meta"))
                 ? parse_children(b, depth + 1, path)
                 : true;
    case fourcc("keys"):
      return path.size() == 3 && path[1] == fourcc("meta") ? tags_.keys(b) : true;
    case fourcc("mean"):
    case fourcc("name"):
    case fourcc("data"):
      if (path.size() != 6 || !under_ilst(path)) return true;
      return path[4] == fourcc("----") ? parse_comment(type, b) : tags_.itunes(path[4], b);
    case fourcc("covr"):
      return tags_.cover(b);
    case fourcc("titl"):
    case fourcc("perf"):
    case fourcc("auth"):
    case fourcc("gnre"):
    case fourcc("albm"):
    case fourcc("yrrc"):
      return tags_.third_generation(type, b);
    case fourcc("\251xyz"):
      return tags_.location(b);
    case fourcc("ID32"):
      return tags_.id32(b);
    case fourcc("mvex"):
      return parse_children(b, depth + 1, path);
    case fourcc("trex"):
      if (b.size() < 24) return false;
      trex_.emplace_back(be32(&b[4]), be32(&b[12]));
      return true;
    case fourcc("mehd"): {
      if (b.size() < 8 || b[0] > 1 || (b[0] == 1 && b.size() < 12)) return false;
      uint64_t duration = b[0] == 1 ? be64(&b[4]) : be32(&b[4]);
      if (duration == (b[0] == 1 ? UINT64_MAX : uint64_t(UINT32_MAX))) duration = 0;
      if (duration != 0 && header_timescale_ != 0) {
        out_.metadata.set_int64("durationUs", int64_t(duration * 1000000 / header_timescale_));
      }
      return true;
    }
    case fourcc("trak"): {
      if (depth != 1) return false;
      trak_.emplace();
      if (!parse_children(b, depth + 1, path)) trak_->skip = true;
      finish_track();
      trak_.reset();
      return true;
    }
    case fourcc("mdia"):
    case fourcc("minf"):
    case fourcc("dinf"):
    case fourcc("edts"):
    case fourcc("wave"):  // QuickTime: frma, mp4a (ignored) and esds of a sound description
      return parse_children(b, depth + 1, path);
    case fourcc("stbl"):
      if (!trak_) return false;
      trak_->has_stbl = true;
      return parse_children(b, depth + 1, path);
    case fourcc("mvhd"): {
      if (depth != 1 || b.size() < 32 || b[0] > 1) return false;
      const bool wide = b[0] == 1;
      tags_.date(wide ? be64(&b[4]) : be32(&b[4]));
      header_timescale_ = be32(&b[wide ? 20 : 12]);
      uint64_t duration = wide ? be64(&b[24]) : be32(&b[16]);
      if (duration == (wide ? UINT64_MAX : uint64_t(UINT32_MAX))) duration = 0;
      if (duration != 0 && header_timescale_ != 0 && duration < UINT64_MAX / 1000000) {
        out_.metadata.set_int64("durationUs", int64_t(duration * 1000000 / header_timescale_));
      }
      return true;
    }
    case fourcc("tkhd"): {
      if (!trak_ || b.size() < 4) return false;
      uint8_t version = b[0];
      size_t dyn = version == 1 ? 36 : 24;
      if (b.size() != dyn + 60) return false;
      if (version > 1) return false;
      int32_t id = int32_t(version == 1 ? be32(&b[20]) : be32(&b[12]));
      int64_t duration = version == 1 ? int64_t(be64(&b[28])) : int64_t(be32(&b[20]));
      trak_->track_id = id;
      trak_->has_tkhd = true;
      if (duration != 0 && header_timescale_ != 0) {
        if (duration < 0) return false;
        trak_->duration_us = int64_t(scale_down(uint64_t(duration), 1000000, header_timescale_));
      }
      size_t m = dyn + 16;
      int32_t a00 = int32_t(be32(&b[m])), a01 = int32_t(be32(&b[m + 4])), a10 = int32_t(be32(&b[m + 12])),
              a11 = int32_t(be32(&b[m + 16]));
      constexpr int32_t kOne = 0x10000;
      if (a00 == 0 && a01 == kOne && a10 == -kOne && a11 == 0) trak_->rotation = 90;
      else if (a00 == 0 && a01 == -kOne && a10 == kOne && a11 == 0) trak_->rotation = 270;
      else if (a00 == -kOne && a01 == 0 && a10 == 0 && a11 == -kOne) trak_->rotation = 180;
      trak_->display_width = int32_t(be32(&b[dyn + 52]) >> 16);
      trak_->display_height = int32_t(be32(&b[dyn + 56]) >> 16);
      return true;
    }
    case fourcc("elst"): {
      if (!trak_ || b.size() < 8) return false;
      uint8_t version = b[0];
      uint32_t count = be32(&b[4]);
      if (count > 2) return true;  // "ignoring edit list with %d entries"
      size_t at = 8;
      bool empty_edit = false;
      for (uint32_t i = 0; i < count; ++i) {
        uint64_t segment = 0;
        int64_t media_time = 0;
        if (version == 0) {
          if (b.size() - at < 12) return false;
          segment = be32(&b[at]);
          media_time = int32_t(be32(&b[at + 4]));
          at += 12;
        } else if (version == 1) {
          if (b.size() - at < 20) return false;
          segment = be64(&b[at]);
          media_time = int64_t(be64(&b[at + 8]));
          at += 20;
        } else {
          return false;
        }
        if (media_time == -1 && i == 0) {
          empty_edit = true;
          trak_->elst_initial_empty_edit_ticks = segment;
        } else if (media_time >= 0 && i == 0) {
          trak_->edits.media_time = media_time;
          trak_->edits.segment_duration = segment;
          trak_->elst_shift_start_ticks = media_time;
        } else if (empty_edit && i == 1) {
          trak_->elst_shift_start_ticks = media_time;
        }
      }
      trak_->edits.needs_processing = true;
      return true;
    }
    case fourcc("mdhd"): {
      if (!trak_ || b.size() < 4) return false;
      uint8_t version = b[0];
      size_t ts;
      if (version == 1) ts = 4 + 16;
      else if (version == 0) ts = 4 + 8;
      else return false;
      size_t lang = ts + 4 + (version == 1 ? 8 : 4);
      if (b.size() < lang + 2) return false;
      uint32_t timescale = be32(&b[ts]);
      if (timescale == 0) return false;
      trak_->timescale = trak_->edits.timescale = timescale;
      int64_t duration = 0;
      if (version == 1) {
        uint64_t d = be64(&b[ts + 4]);
        duration = d == UINT64_MAX ? -1 : int64_t(d);
      } else {
        uint32_t d = be32(&b[ts + 4]);
        if (d != 0xffffffffu) duration = d;
      }
      if (duration != 0) {
        if (duration < 0) return false;  // durationUs < 0: ERROR_MALFORMED
        trak_->edits.mdhd_duration_us = int64_t(scale_down(uint64_t(duration), 1000000, timescale));
      }
      char code[3] = {char(((b[lang] >> 2) & 0x1f) + 0x60), char((((b[lang] & 0x3) << 3) | (b[lang + 1] >> 5)) + 0x60),
                      char((b[lang + 1] & 0x1f) + 0x60)};
      trak_->language.assign(code, 3);
      trak_->has_mdhd = true;
      return true;
    }
    case fourcc("stsd"): {
      if (!trak_ || b.size() < 8 || be32(&b[0]) != 0) return false;
      uint32_t count = be32(&b[4]);
      if (count > 1) {
        trak_->skip = true;  // "For now we only support a single type of media per track."
        return true;
      }
      return parse_children(b.subspan(8), depth + 1, path);
    }
    case fourcc("avc1"):
    case fourcc("hvc1"):
    case fourcc("hev1"):
    case fourcc("vp09"):
    case fourcc("av01"):
    case fourcc("mp4v"):
    case fourcc("s263"):
    case fourcc("h263"):
    case fourcc("H263"):
    case fourcc("mp4a"):
    case fourcc("samr"):
    case fourcc("sawb"):
      return parse_sample_entry(type, b, depth, path);
    case fourcc("avcC"):
      if (!trak_) return false;
      trak_->avcc.assign(b.begin(), b.end());
      return true;
    case fourcc("hvcC"):
      if (!trak_) return false;
      trak_->hvcc.assign(b.begin(), b.end());
      return true;
    case fourcc("av1C"):
      if (!trak_) return false;
      trak_->csd0.assign(b.begin(), b.end());
      return true;
    case fourcc("vpcC"):
      // MakeVP9CodecPrivateFromVpcC: version 1, then the profile, the level, the depth and the
      // subsampling, as WebM's CodecPrivate has them.
      if (!trak_ || b.size() < 12 || be32(&b[0]) != 0x01000000) return false;
      trak_->csd0 = {1, 1, b[4], 2, 1, b[5], 3, 1, uint8_t(b[6] >> 4), 4, 1, uint8_t(b[6] >> 1 & 7)};
      return true;
    case fourcc("colr"):
      // Of a visual sample entry only, and the first of them.
      if (depth < 2 || path.size() < 3 || path[path.size() - 3] != fourcc("stsd")) return true;
      if (!trak_ || b.size() < 4) return false;
      if ((be32(&b[0]) == fourcc("nclx") && b.size() >= 11) || (be32(&b[0]) == fourcc("nclc") && b.size() >= 10)) {
        const bool full = be32(&b[0]) == fourcc("nclx") && (b[10] & 128);
        if (!trak_->colors) trak_->colors = TrakInfo::Colors{be16(&b[4]), be16(&b[6]), be16(&b[8]), full};
      }
      return true;
    case fourcc("esds"): {
      if (!trak_ || b.size() < 4 || be32(&b[0]) != 0) return false;
      trak_->esds.assign(b.begin() + 4, b.end());
      trak_->has_esds = true;
      if (path.size() >= 2 && path[path.size() - 2] == fourcc("mp4a")) return update_from_esds(b.subspan(4));
      if (path.size() >= 2 && path[path.size() - 2] == fourcc("mp4v")) {
        const Esds esds = parse_esds(trak_->esds);
        if (esds.ok && esds.object_type >= 0x60 && esds.object_type <= 0x65) trak_->mime = "video/mpeg2";
      }
      return true;
    }
    case fourcc("d263"):
      if (!trak_ || (b.size() != 7 && b.size() != 23)) return false;
      trak_->d263.assign(b.begin(), b.end());
      return true;
    case fourcc("btrt"): {
      if (!trak_ || b.size() != 12) return false;
      uint32_t max = be32(&b[4]), avg = be32(&b[8]);
      if (max > 0 && max < uint32_t(INT32_MAX)) trak_->max_bitrate = int32_t(max);
      if (avg > 0 && avg < uint32_t(INT32_MAX)) trak_->bitrate = int32_t(avg);
      return true;
    }
    case fourcc("pasp"): {
      if (!trak_) return false;
      if (depth >= 2 && path.size() >= 3 && path[path.size() - 3] == fourcc("stsd")) {
        if (b.size() < 8) return false;
        uint32_t h = be32(&b[0]), v = be32(&b[4]);
        if (h != 0 && v != 0) {
          trak_->sar_width = int32_t(h);
          trak_->sar_height = int32_t(v);
        }
      }
      return true;
    }
    case fourcc("stts"): {
      if (!trak_ || b.size() < 8 || be32(&b[0]) != 0) return false;
      uint32_t n = be32(&b[4]);
      if ((b.size() - 8) / 8 < n) return false;
      for (uint32_t i = 0; i < n; ++i) trak_->stts.emplace_back(be32(&b[8 + i * 8]), be32(&b[12 + i * 8]));
      return true;
    }
    case fourcc("ctts"): {
      if (!trak_ || b.size() < 8) return false;
      uint32_t flags = be32(&b[0]);
      if ((flags >> 24) > 1 || (flags & 0xffffff) != 0) return false;
      uint32_t n = be32(&b[4]);
      if (b.size() != (uint64_t(n) + 1) * 8) return false;
      for (uint32_t i = 0; i < n; ++i) trak_->ctts.emplace_back(be32(&b[8 + i * 8]), int32_t(be32(&b[12 + i * 8])));
      return true;
    }
    case fourcc("stsc"): {
      if (!trak_ || b.size() < 8 || be32(&b[0]) != 0) return false;
      uint32_t n = be32(&b[4]);
      if ((b.size() - 8) / 12 < n) return false;
      for (uint32_t i = 0; i < n; ++i) {
        trak_->stsc.push_back(TrakInfo::Stsc{be32(&b[8 + i * 12]), be32(&b[12 + i * 12])});
      }
      return true;
    }
    case fourcc("stsz"): {
      if (!trak_ || b.size() < 12 || be32(&b[0]) != 0) return false;
      trak_->constant_size = be32(&b[4]);
      trak_->sample_count = be32(&b[8]);
      if (trak_->constant_size == 0) {
        if ((b.size() - 12) / 4 < trak_->sample_count) return false;
        trak_->sizes.resize(trak_->sample_count);
        for (uint32_t i = 0; i < trak_->sample_count; ++i) trak_->sizes[i] = be32(&b[12 + i * 4]);
      }
      trak_->has_sizes = true;
      return true;
    }
    case fourcc("stz2"): {
      if (!trak_ || b.size() < 12 || be32(&b[0]) != 0) return false;
      uint32_t field = b[7];
      trak_->sample_count = be32(&b[8]);
      if (field != 4 && field != 8 && field != 16) return false;
      if ((uint64_t(trak_->sample_count) * field + 7) / 8 > b.size() - 12) return false;
      trak_->sizes.resize(trak_->sample_count);
      for (uint32_t i = 0; i < trak_->sample_count; ++i) {
        if (field == 16) trak_->sizes[i] = be16(&b[12 + i * 2]);
        else if (field == 8) trak_->sizes[i] = b[12 + i];
        else trak_->sizes[i] = (i & 1) ? (b[12 + i / 2] & 0x0f) : (b[12 + i / 2] >> 4);
      }
      trak_->has_sizes = true;
      return true;
    }
    case fourcc("stco"):
    case fourcc("co64"): {
      if (!trak_ || b.size() < 8 || be32(&b[0]) != 0) return false;
      uint32_t n = be32(&b[4]);
      size_t width = type == fourcc("co64") ? 8 : 4;
      if ((b.size() - 8) / width < n) return false;
      trak_->chunk_offsets.resize(n);
      for (uint32_t i = 0; i < n; ++i) {
        trak_->chunk_offsets[i] = width == 8 ? be64(&b[8 + i * 8]) : be32(&b[8 + i * 4]);
      }
      return true;
    }
    case fourcc("stss"): {
      if (!trak_ || b.size() < 8 || be32(&b[0]) != 0) return false;
      uint32_t n = be32(&b[4]);
      if ((b.size() - 8) / 4 < n) return false;
      trak_->has_stss = true;
      for (uint32_t i = 0; i < n; ++i) {
        uint32_t s = be32(&b[8 + i * 4]);
        if (s == 0) return false;
        trak_->stss.push_back(s - 1);
      }
      return true;
    }
    default:
      // Under QuickTime's ilst, the type of a box is the number of its name.
      if (path.size() == 4 && under_quicktime_ilst(path)) return tags_.key_value(type, b);
      return true;  // skipped, as MPEG4Extractor skips the boxes it does not know
  }
}

bool Mp4Parser::parse_sample_entry(uint32_t type, std::span<const uint8_t> b, int depth, std::vector<uint32_t>& path) {
  if (!trak_) return false;
  if (quicktime_ && path.size() >= 2 && path[path.size() - 2] == fourcc("wave")) return true;  // embedded in wave
  trak_->entry = type;
  if (type == fourcc("mp4a") || type == fourcc("samr") || type == fourcc("sawb")) {
    if (b.size() < 28) return false;  // basic AudioSampleEntry
    trak_->mime = "audio/mp4a-latm";
    trak_->channels = be16(&b[16]);
    trak_->sample_rate = int32_t(be32(&b[24]) >> 16);
    if (type != fourcc("mp4a")) {  // AdjustChannelsAndRate: whatever the file says
      const bool wide = type == fourcc("sawb");
      trak_->mime = wide ? "audio/amr-wb" : "audio/3gpp";
      trak_->channels = 1;
      trak_->sample_rate = wide ? 16000 : 8000;
    }
    size_t at = 28;
    // QuickTime's sound sample description versions 1 and 2 (their fields are not used).
    uint16_t version = be16(&b[8]);
    if (quicktime_ && version == 1) at += 16;
    if (quicktime_ && version == 2) at += 36;
    if (at > b.size()) return false;
    return parse_children(b.subspan(at), depth + 1, path);
  }
  if (b.size() < 78) return false;  // basic VisualSampleEntry
  uint16_t width = be16(&b[24]), height = be16(&b[26]);
  trak_->mime = type == fourcc("avc1")   ? "video/avc"
                : type == fourcc("vp09") ? "video/x-vnd.on2.vp9"
                : type == fourcc("av01") ? "video/av01"
                : type == fourcc("mp4v") ? "video/mp4v-es"
                : type == fourcc("s263") || type == fourcc("h263") || type == fourcc("H263") ? "video/3gpp"
                                         : "video/hevc";
  trak_->width = width ? width : 352;
  trak_->height = height ? height : 288;
  return parse_children(b.subspan(78), depth + 1, path);
}

// updateAudioTrackInfoFromESDS_MPEG4Audio.
bool Mp4Parser::update_from_esds(std::span<const uint8_t> data) {
  Esds esds = parse_esds(data);
  if (!esds.ok) return false;
  if (esds.object_type == 0xe1) {
    trak_->mime = "audio/qcelp";
    return true;
  }
  if (esds.object_type == 0x6B || esds.object_type == 0x69) {
    trak_->mime = "audio/mpeg";
    return true;
  }
  if (esds.max_bitrate > 0 && esds.max_bitrate < uint32_t(INT32_MAX)) trak_->max_bitrate = int32_t(esds.max_bitrate);
  if (esds.avg_bitrate > 0 && esds.avg_bitrate < uint32_t(INT32_MAX)) trak_->bitrate = int32_t(esds.avg_bitrate);
  const std::vector<uint8_t>& csd = esds.csd;
  if (csd.empty()) return true;
  if (csd.size() < 2) return false;
  if (esds.object_type == 0xdd) {
    trak_->skip = true;  // Vorbis in MP4: not handled here
    return true;
  }
  static const int32_t kRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
  BitReader br(csd);
  uint32_t object_type = br.get(5);
  if (object_type == 31) object_type = 32 + br.get(6);
  trak_->aac_profile = int32_t(object_type);
  uint32_t freq = br.get(4);
  int32_t rate = 0, channels = 0;
  if (freq == 15) {
    if (br.left() < 28) return false;
    rate = int32_t(br.get(24));
    channels = int32_t(br.get(4));
  } else {
    if (br.left() < 4) return false;
    channels = int32_t(br.get(4));
    if (freq == 13 || freq == 14) return false;
    rate = kRates[freq];
  }
  if (object_type == 5 || object_type == 29) {  // AOT_SBR, AOT_PS: the core's rate is kept
    if (br.left() < 4) return false;
    uint32_t ext = br.get(4);
    if (ext == 15) {
      if (csd.size() < 8 || br.left() < 24) return false;
      br.skip(24);
    } else if (ext == 13 || ext == 14) {
      return false;
    }
  }
  switch (channels) {
    case 0: case 1: case 2: case 3: case 4: case 5: case 6: break;
    case 11: channels = 7; break;
    case 7: case 12: case 14: channels = 8; break;
    default: return false;  // ERROR_UNSUPPORTED
  }
  // A program_config_element (channel configuration 0) is not read: the sample entry's channel
  // count stays, where MPEG4Extractor counts the PCE's elements.
  if (channels == 0) return true;
  trak_->sample_rate = rate;
  trak_->channels = channels;
  return true;
}

// getTrackMetaData's edit list processing for an audio track: gapless playback's encoder-delay
// and encoder-padding (each step's overflow ends it, as there).
void Mp4Parser::edit_list_gapless(const EditList& e, int64_t rate, Format& f) const {
  int64_t duration = e.mdhd_duration_us, mht = header_timescale_, ts = e.timescale;
  if (!e.needs_processing || mht == 0 || duration == 0) return;
  if (e.segment_duration > uint64_t(INT64_MAX)) return;
  int64_t segment_duration = int64_t(e.segment_duration), media_time = e.media_time;
  int64_t half = ts / 2;
  int64_t delay = 0;
  if (media_time > 0) {  // gapless playback
    if (__builtin_mul_overflow(media_time, rate, &delay) || __builtin_add_overflow(delay, half, &delay)) return;
    delay /= ts;
    if (delay > INT32_MAX || delay < INT32_MIN) return;
  }
  f.set_int32("encoder-delay", int32_t(delay));
  int64_t padding_samples = 0;
  if (segment_duration > 0) {
    int64_t scaled_duration, segment_e6, media_scaled, media_scaled_e6, segment_end, padding;
    if (__builtin_mul_overflow(duration, mht, &scaled_duration) ||
        __builtin_mul_overflow(segment_duration, int64_t(1000000), &segment_e6) ||
        __builtin_mul_overflow(media_time, mht, &media_scaled) ||
        __builtin_mul_overflow(media_scaled, int64_t(1000000), &media_scaled_e6)) {
      return;
    }
    media_scaled_e6 /= ts;
    if (__builtin_add_overflow(segment_e6, media_scaled_e6, &segment_end) ||
        __builtin_sub_overflow(scaled_duration, segment_end, &padding)) {
      return;
    }
    if (padding > 0) {  // the mdhd's duration can be a little shorter than the segment: 0
      int64_t half_e6, timescale_e6;
      if (__builtin_mul_overflow(padding, rate, &padding_samples) ||
          __builtin_mul_overflow(mht / 2, int64_t(1000000), &half_e6) ||
          __builtin_mul_overflow(mht, int64_t(1000000), &timescale_e6) ||
          __builtin_add_overflow(padding_samples, half_e6, &padding_samples)) {
        return;
      }
      padding_samples /= timescale_e6;
      if (padding_samples > INT32_MAX) return;
    }
  }
  f.set_int32("encoder-padding", int32_t(padding_samples));
}

// parseITunesMetaData, for a '----' box: iTunSMPB, the samples iTunes' encoder added, goes to the last
// track of the file so far. False for a box that is too short, or such a comment before any track.
bool Mp4Parser::parse_comment(uint32_t type, std::span<const uint8_t> b) {
  if (b.empty()) return true;
  const size_t head = type == fourcc("data") ? 8 : 4;
  if (b.size() < head) return false;
  const uint8_t* const end = std::find(b.data() + head, b.data() + b.size(), uint8_t(0));
  (type == fourcc("mean") ? comment_mean_ : type == fourcc("name") ? comment_name_ : comment_data_).assign(b.data() + head, end);
  if (comment_mean_.empty() || comment_name_.empty() || comment_data_.empty()) return true;
  unsigned delay = 0, padding = 0;
  bool ok = true;
  if (comment_mean_ == "com.apple.iTunes" && comment_name_ == "iTunSMPB" &&
      std::sscanf(comment_data_.c_str(), " %*x %x %x %*x", &delay, &padding) == 2) {
    ok = !out_.tracks.empty();
    if (ok && out_.tracks.back().audio) {
      out_.tracks.back().format.set_int32("encoder-delay", int32_t(delay));
      out_.tracks.back().format.set_int32("encoder-padding", int32_t(padding));
    }
  }
  comment_mean_.clear();
  comment_name_.clear();
  comment_data_.clear();
  return ok;
}

// The end of a 'trak': verifyTrack, the sample table, the formats.
void Mp4Parser::finish_track() {
  TrakInfo& t = *trak_;
  if (!t.track_id) t.skip = true;
  if (t.mime == "video/avc" && t.avcc.empty()) t.skip = true;
  if (t.mime == "video/hevc" && t.hvcc.empty()) t.skip = true;
  if ((t.mime == "video/av01" || t.mime == "video/x-vnd.on2.vp9") && t.csd0.empty()) t.skip = true;
  if ((t.mime == "audio/mp4a-latm" || t.mime == "video/mp4v-es") && !t.has_esds) t.skip = true;
  if (!t.has_stbl || !t.has_mdhd || !t.has_sizes) t.skip = true;
  if (t.skip) return;

  Track track;
  track.mime = t.mime;
  track.timescale = t.timescale;
  track.audio = t.mime.rfind("audio/", 0) == 0;
  bool video = t.mime.rfind("video/", 0) == 0;

  // Samples: chunks from stsc and stco, sizes from stsz, times from stts and ctts.
  uint32_t count = t.sample_count;
  // Of one size for all, their number stands alone: no more than the file holds, and one that cannot be read.
  if (t.constant_size) count = uint32_t(std::min<uint64_t>(count, source_size_ / t.constant_size + 1));
  std::vector<uint64_t> decode;
  uint64_t max_size = 0;
  {
    uint32_t index = 0, empty = 0;
    for (size_t e = 0; e < t.stsc.size() && index < count; ++e) {
      uint32_t first = t.stsc[e].first_chunk;
      uint32_t last = e + 1 < t.stsc.size() ? t.stsc[e + 1].first_chunk : uint32_t(t.chunk_offsets.size() + 1);
      if (first == 0) break;
      if (t.stsc[e].samples_per_chunk == 0) continue;
      for (uint32_t chunk = first; chunk < last && index < count; ++chunk) {
        if (chunk > t.chunk_offsets.size()) break;
        uint64_t at = t.chunk_offsets[chunk - 1];
        for (uint32_t k = 0; k < t.stsc[e].samples_per_chunk && index < count; ++k, ++index) {
          uint32_t size = t.constant_size ? t.constant_size : t.sizes[index];
          if (size == 0 && ++empty > kMaxEmptySamples) count = index;
          if (index == count) break;
          Sample& sample = track.samples.emplace_back();
          sample.offset = at;
          sample.size = size;
          at += size;
        }
      }
    }
    // Samples without a chunk: the table is cut there (reading them fails on a phone).
    count = index;
    decode.resize(count);
    for (uint32_t i = 0; i < count; ++i) max_size = std::max<uint64_t>(max_size, track.samples[i].size);
  }
  {
    uint32_t index = 0;
    uint64_t time = 0;
    for (const auto& [n, delta] : t.stts) {
      for (uint32_t j = 0; j < n && index < count; ++j) {
        decode[index++] = time;
        time += delta;
      }
    }
    for (; index < count; ++index) decode[index] = time;  // past the stts: the last time
  }
  std::vector<int32_t> offsets(count, 0);
  {
    uint32_t index = 0;
    for (const auto& [n, offset] : t.ctts) {
      for (uint32_t j = 0; j < n && index < count; ++j) offsets[index++] = offset;
    }
  }
  track.has_sync_table = t.has_stss;
  track.sync_samples = t.stss;
  track.by_time.resize(count);
  for (uint32_t i = 0; i < count; ++i) {
    int32_t delta = offsets[i];
    uint64_t c = decode[i];
    if (delta < 0 && c < uint64_t(-int64_t(delta))) c = 0;  // "would overflow, clamping"
    else c = delta > 0 ? c + uint64_t(delta) : c - uint64_t(-int64_t(delta));
    track.by_time[i] = Track::TimeEntry{c, i};
  }
  std::stable_sort(track.by_time.begin(), track.by_time.end(),
                   [](const Track::TimeEntry& a, const Track::TimeEntry& b) { return a.composition_time < b.composition_time; });
  // getTrack: the empty edit to the media timescale; MPEG4Source::read's shifted times.
  track.elst_shift_start_ticks = t.elst_shift_start_ticks > 0 ? uint64_t(t.elst_shift_start_ticks) : 0;
  if (header_timescale_ != 0) {
    track.elst_initial_empty_edit_ticks =
        (t.elst_initial_empty_edit_ticks * t.timescale + header_timescale_ / 2) / header_timescale_;
  }
  for (uint32_t i = 0; i < count; ++i) {
    // getMetaDataForSample: the decoding time plus the composition offset, in 64 bits.
    int64_t cts = int64_t(decode[i] + uint64_t(int64_t(offsets[i])));
    cts += int64_t(track.elst_initial_empty_edit_ticks);
    cts -= int64_t(track.elst_shift_start_ticks);
    track.samples[i].time_us = scale_signed(cts, 1000000, t.timescale);
    track.samples[i].sync = !t.has_stss || std::binary_search(t.stss.begin(), t.stss.end(), i);
  }
  if (!track.has_sync_table) track.sync_samples.clear();
  track.decode_times = std::move(decode);
  if (track.mime == "video/avc" && t.avcc.size() >= 5) track.nal_length_size = 1 + (t.avcc[4] & 3);
  if (track.mime == "video/hevc" && t.hvcc.size() >= 22) track.nal_length_size = 1 + (t.hvcc[21] & 3);

  // The format: the track's metadata through convertMetaDataToMessage.
  Format& f = track.format;
  f.set_string("mime", t.mime);
  f.set_int32("track-id", *t.track_id);
  if (video && count > 0) f.set_int32("frame-count", int32_t(count));
  if (t.max_bitrate) f.set_int32("max-bitrate", *t.max_bitrate);
  if (t.duration_us) f.set_int64("durationUs", *t.duration_us);
  if (t.bitrate) f.set_int32("bitrate", *t.bitrate);
  if (!t.language.empty()) f.set_string("language", t.language);
  if (video) {
    f.set_int32("width", t.width);
    f.set_int32("height", t.height);
    f.set_int32("display-width", t.display_width);
    f.set_int32("display-height", t.display_height);
    if (t.sar_width && t.sar_height) {
      f.set_int32("sar-width", *t.sar_width);
      f.set_int32("sar-height", *t.sar_height);
    }
  } else if (track.audio) {
    if (!t.channels || !t.sample_rate) track.format_valid = false;  // convertMetaDataToMessage: BAD_VALUE
    f.set_int32("channel-count", t.channels.value_or(0));
    f.set_int32("sample-rate", t.sample_rate.value_or(0));
    if (t.aac_profile) f.set_int32("aac-profile", *t.aac_profile);
  }
  // stsz: the largest sample and 2 bytes for each of ten NAL units that get a start code.
  if (max_size != 0) {
    f.set_int32("max-input-size", int32_t(max_size + 10 * 2));
  } else {
    int64_t w = video ? t.width : 1920, h = video ? t.height : 1080;
    int64_t m;
    if (track.audio) m = 1024 * 128;
    else if (t.mime == "video/avc" || t.mime == "video/hevc") m = ((w + 15) / 16) * ((h + 15) / 16) * 192;
    else m = w * h * 3 / 2;
    m += m / 10;
    f.set_int32("max-input-size", int32_t(m));
  }
  if (t.rotation != 0) f.set_int32("rotation-degrees", t.rotation);
  if (video && count > 0 && t.duration_us && *t.duration_us > 0) {
    int32_t fps = int32_t((int64_t(count) * 1000000 + (*t.duration_us >> 1)) / *t.duration_us);
    if (fps > 0) f.set_int32("frame-rate", fps);
  } else if (video && count == 0) {
    if (const auto* trex = find_trex(*t.track_id); trex && trex->second > 0) {
      f.set_int32("frame-rate", int32_t(t.timescale / trex->second));
    }
  }
  if (t.colors) set_colors(t.colors->primaries, t.colors->transfer, t.colors->matrix, t.colors->full_range, f);
  if (!t.csd0.empty()) f.set_buffer("csd-0", t.csd0);
  if (t.mime == "video/x-vnd.on2.vp9") set_vp9_profile(t.csd0, f);
  if (t.mime == "video/av01") set_av1_profile(t.csd0, f);
  if (!t.avcc.empty()) {
    if (!set_avc_config(t.avcc, f)) track.format_valid = false;  // BAD_VALUE
  } else if (!t.hvcc.empty() && t.mime == "video/hevc") {
    if (!set_hevc_config(t.hvcc, f)) track.format_valid = false;
    set_hevc_hdr10(f);
  } else if (t.has_esds && (t.mime == "audio/mp4a-latm" || t.mime == "video/mp4v-es" || t.mime == "video/mpeg2")) {
    Esds esds = parse_esds(t.esds);
    if (esds.ok) {
      f.set_buffer("csd-0", esds.csd);
      if (track.audio) {
        set_aac_profile(esds.csd, f);
      } else {
        if (t.mime == "video/mp4v-es") set_mpeg4_profile(esds.csd, f);
        uint32_t average = esds.avg_bitrate;
        if (!t.bitrate && average > 0 && average <= uint32_t(INT32_MAX)) f.set_int32("bitrate", int32_t(average));
        else if (t.bitrate) average = uint32_t(*t.bitrate);
        if (!t.max_bitrate && esds.max_bitrate > 0 && esds.max_bitrate <= uint32_t(INT32_MAX) && esds.max_bitrate >= average) {
          f.set_int32("max-bitrate", int32_t(esds.max_bitrate));
        }
      }
    } else {
      track.format_valid = false;
    }
  } else if (!t.d263.empty()) {
    set_h263_profile(t.d263, f);
  }
  if (video) has_video = true;
  if (track.audio) has_audio = true;
  out_.tracks.push_back(std::move(track));
  edits_.push_back(t.edits);
}

bool Mp4Parser::parse_moov(std::span<const uint8_t> moov, std::string* error) {
  std::vector<uint32_t> path{fourcc("moov")};
  if (!parse_children(moov, 1, path)) {
    *error = "boîte moov malformée";
    return false;
  }
  // getTrackMetaData comes after the whole moov: an edit list wins over iTunSMPB.
  for (size_t i = 0; i < edits_.size(); ++i) {
    Format& f = out_.tracks[i].format;
    const FormatValue* rate = f.find("sample-rate");
    if (rate && rate->number > 0) edit_list_gapless(edits_[i], rate->number, f);
  }
  return true;
}

bool is_mp4_box(uint32_t type) {
  switch (type) {
    case fourcc("ftyp"): case fourcc("moov"): case fourcc("mdat"): case fourcc("free"):
    case fourcc("skip"): case fourcc("wide"): case fourcc("pnot"): case fourcc("uuid"):
      return true;
    default:
      return false;
  }
}

void Mp4Parser::set_fragments(uint64_t first_moof, const std::vector<Segment>& segments) {
  for (Track& t : out_.tracks) {
    auto f = std::make_shared<FragmentStream>();
    f->track_id = uint32_t(t.format.find("track-id")->number);
    f->timescale = t.timescale;
    f->nal_length_size = t.nal_length_size;
    f->max_input_size = uint32_t(t.format.find("max-input-size")->number);
    if (const auto* trex = find_trex(int32_t(f->track_id))) f->default_duration = trex->second;
    f->first_moof = first_moof;
    f->elst_shift_start_ticks = t.elst_shift_start_ticks;
    f->elst_initial_empty_edit_ticks = t.elst_initial_empty_edit_ticks;
    f->segments = segments;  // of the whole file: MPEG4Extractor does not look at whose they are
    t.fragments = std::move(f);
  }
}

// MPEG4Extractor::readMetaData: the boxes of the file until its moov and the first moof or mdat.
bool open_mp4(ByteSource& source, Container& out, std::string* error) {
  const uint64_t size = source.size();
  uint64_t at = 0, first_moof = 0;
  bool quicktime = false, has_moov = false, opened = false, mdat = false;
  std::optional<Mp4Parser> parser;
  std::vector<Segment> segments;
  // A box of the file, whole in memory (parseChunk's kMaxAtomSize).
  const auto body = [&](uint64_t offset, uint64_t length, std::vector<uint8_t>& bytes) {
    if (length > (64u << 20) || length > size - offset) return false;
    bytes.resize(size_t(length));
    return source.read_at(offset, bytes) == bytes.size();
  };
  *error = "fichier MP4 sans boîte moov";
  while (!(has_moov && opened && (mdat || first_moof != 0)) && size - at >= 8) {
    uint8_t h[16];
    const size_t n = source.read_at(at, std::span<uint8_t>(h, 16));
    if (n < 8) break;
    uint64_t box = be32(h);
    const uint32_t type = be32(h + 4);
    uint64_t header = 8;
    if (box == 1) {
      if (n < 16) break;
      box = be64(h + 8);
      header = 16;
    } else if (box == 0) {
      box = size - at;
    }
    if (box < header) break;
    std::vector<uint8_t> b;
    if (type == fourcc("ftyp")) {
      if (box < header + 8 || !body(at + header, box - header, b)) break;
      // The major brand and the compatible ones: QuickTime files have their own sound descriptions,
      // and are read to their end.
      for (size_t i = 0; i + 4 <= b.size(); i += 4) quicktime = quicktime || (i != 4 && be32(&b[i]) == fourcc("qt  "));
      has_moov = !quicktime;
    } else if (type == fourcc("moov")) {
      if (opened) break;  // a second one
      if (!body(at + header, box - header, b)) {
        *error = "boîte moov tronquée ou trop grande";
        break;
      }
      parser.emplace(out, quicktime, size);
      if (!parser->parse_moov(b, error)) break;
      opened = true;
    } else if (type == fourcc("sidx")) {
      uint64_t duration = 0;
      if (!body(at + header, box - header, b) || !parse_sidx(b, segments, &duration) || out.tracks.empty()) break;
      // The last track's duration, when it says none.
      Format& f = out.tracks.back().format;
      const FormatValue* known = f.find("durationUs");
      if (!known || known->number == 0) f.set_int64("durationUs", int64_t(duration));
    } else if (type == fourcc("moof")) {
      if (first_moof == 0) first_moof = at;
    } else if (type == fourcc("mdat")) {
      mdat = true;
    }
    if (box > size - at) break;
    at += box;
  }
  if (!opened) return false;  // what comes after the moov may be broken
  if (first_moof != 0) parser->set_fragments(first_moof, segments);
  // getMetaData: the container's type.
  out.format.set_string("mime", parser->has_video ? "video/mp4" : parser->has_audio ? "audio/mp4" : "application/octet-stream");
  return true;
}

// --- ADTS --------------------------------------------------------------------------------------

// getAdtsFrameLength: the frame's length, its header's in *header; 0 when there is no frame.
size_t adts_frame_length(ByteSource& s, uint64_t offset, size_t* header) {
  uint8_t h[6];
  if (s.read_at(offset, std::span<uint8_t>(h, 6)) < 6) return 0;
  if (h[0] != 0xff || (h[1] & 0xf6) != 0xf0) return 0;
  size_t frame = size_t(h[3] & 3) << 11 | size_t(h[4]) << 3 | h[5] >> 5;
  size_t head = (h[1] & 1) ? 7 : 9;
  if (head > frame) return 0;
  if (header) *header = head;
  return frame;
}

bool open_adts(ByteSource& source, uint64_t offset, Container& out, std::string* error) {
  uint8_t h[2];
  if (source.read_at(offset + 2, std::span<uint8_t>(h, 2)) < 2) {
    *error = "flux ADTS tronqué";
    return false;
  }
  unsigned profile = (h[0] >> 6) & 3, sf_index = (h[0] >> 2) & 0xf, channel = (h[0] & 1) << 2 | h[1] >> 6;
  static const uint32_t kRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000};
  if (sf_index >= 12) {
    *error = "fréquence ADTS invalide";
    return false;
  }
  uint32_t rate = kRates[sf_index];
  Track track;
  track.mime = "audio/mp4a-latm";
  track.adts = true;
  track.audio = true;
  track.frame_duration_us = (1024 * 1000000ll + (rate - 1)) / rate;  // rounded up
  uint64_t size = source.size();
  while (offset < size) {
    size_t header = 0;
    size_t frame = adts_frame_length(source, offset, &header);
    if (frame == 0) break;  // "prematured AAC stream"
    Sample s;
    s.offset = offset + header;
    s.size = uint32_t(frame - header);
    s.time_us = int64_t(track.samples.size()) * track.frame_duration_us;
    s.sync = true;
    track.samples.push_back(s);
    offset += frame;
  }
  // MakeAACCodecSpecificData, then the ESDS convertMessageToMetaData reassembles from csd-0.
  std::vector<uint8_t> csd = {uint8_t((profile + 1) << 3 | sf_index >> 1), uint8_t((sf_index << 7 & 0x80) | channel << 3)};
  Format& f = track.format;
  f.set_string("mime", track.mime);
  f.set_int32("track-id", 1);  // NuMediaExtractor::getTrackFormat: index + 1
  f.set_int32("max-bitrate", int32_t(kReassembledEsdsBitrate));
  f.set_int64("durationUs", int64_t(track.samples.size()) * track.frame_duration_us);
  f.set_int32("bitrate", int32_t(kReassembledEsdsBitrate));
  f.set_int32("channel-count", int32_t(channel));
  f.set_int32("sample-rate", int32_t(rate));
  f.set_int32("aac-profile", int32_t(profile + 1));
  set_aac_profile(csd, f);
  f.set_buffer("csd-0", std::move(csd));
  out.tracks.push_back(std::move(track));
  out.format.set_string("mime", "audio/aac-adts");
  return true;
}

}  // namespace

bool open_container(ByteSource& source, Container& out, std::string* error) {
  out = Container{};
  std::string ignored;
  if (!error) error = &ignored;
  uint8_t head[12];
  size_t n = source.read_at(0, std::span<uint8_t>(head, sizeof head));
  if (n >= 8 && is_mp4_box(be32(head + 4))) {
    out.extractor = "MPEG4Extractor";
    return open_mp4(source, out, error);
  }
  if (n >= 4 && std::memcmp(head, "OggS", 4) == 0) {
    out.extractor = "OggExtractor";
    return open_ogg(source, out, error);
  }
  if (n >= 4 && be32(head) == 0x1a45dfa3) {
    out.extractor = "MatroskaExtractor";
    return open_matroska(source, out, error);
  }
  if (n == sizeof head && is_wav(head)) {
    out.extractor = "WAVExtractor";
    return open_wav(source, out, error);
  }
  if (n >= 9 && is_amr(std::span<const uint8_t, 9>(head, 9))) {
    out.extractor = "AMRExtractor";
    return open_amr(source, out, error);
  }
  // SniffFLAC and AACExtractor's Sniff: ID3v2 tags skipped, then "fLaC" or an ADTS syncword.
  uint64_t pos = 0;
  for (;;) {
    uint8_t id3[10];
    if (source.read_at(pos, std::span<uint8_t>(id3, 10)) < 10) break;
    if (std::memcmp(id3, "ID3", 3) != 0) break;
    pos += 10 + (uint64_t(id3[6] & 0x7f) << 21 | uint64_t(id3[7] & 0x7f) << 14 | uint64_t(id3[8] & 0x7f) << 7 | (id3[9] & 0x7f));
  }
  uint8_t flac[10];  // as many as SniffFLAC reads
  if (source.read_at(pos, flac) == sizeof flac && is_flac(flac)) {
    out.extractor = "FLACExtractor";
    return open_flac(source, pos, out, error);
  }
  uint8_t sync[2];
  if (source.read_at(pos, std::span<uint8_t>(sync, 2)) == 2 && sync[0] == 0xff && (sync[1] & 0xf6) == 0xf0) {
    out.extractor = "AACExtractor";
    return open_adts(source, pos, out, error);
  }
  out.extractor = "MP3Extractor";
  return open_mp3(source, out, error);
}

bool read_sample(ByteSource& source, const Track& track, const Sample& sample, std::vector<uint8_t>& out) {
  if (sample.bytes) {
    out = *sample.bytes;
    return true;
  }
  // The size is the file's word: nothing is allocated for bytes that are not there.
  const uint64_t end = source.size();
  if (sample.size > 0 && (sample.offset > end || sample.size > end - sample.offset)) {
    out.clear();
    return false;
  }
  out.resize(sample.size);
  if (sample.size > 0 && source.read_at(sample.offset, out) != sample.size) {
    out.clear();
    return false;
  }
  if (track.nal_length_size == 0) return true;
  // MPEG4Source::read: each NAL unit after a start code; empty ones dropped, a length past the
  // sample ends it.
  std::vector<uint8_t> src = std::move(out);
  out.clear();
  out.reserve(src.size() + 64);
  size_t at = 0, l = track.nal_length_size;
  while (at < src.size()) {
    if (src.size() - at < l) break;
    size_t n = 0;
    for (size_t i = 0; i < l; ++i) n = n << 8 | src[at + i];
    at += l;
    if (src.size() - at < n) break;
    if (n == 0) continue;
    out.insert(out.end(), {0, 0, 0, 1});
    out.insert(out.end(), src.begin() + ptrdiff_t(at), src.begin() + ptrdiff_t(at + n));
    at += n;
  }
  return true;
}

// --- NuMediaExtractor --------------------------------------------------------------------------

namespace {

enum class Find { kBefore, kAfter, kClosest };

uint64_t sample_time_us(const Track& t, size_t i) {
  return scale_down(t.by_time[i].composition_time, 1000000, t.timescale);
}

uint64_t abs_difference(uint64_t a, uint64_t b) { return a > b ? a - b : b - a; }

// SampleTable::findSampleAtTime: false for ERROR_OUT_OF_RANGE.
bool find_sample_at_time(const Track& t, uint64_t req, Find flags, uint32_t* index) {
  size_t n = t.by_time.size();
  if (n == 0) return false;
  size_t left = 0, right = n;
  while (left < right) {
    size_t center = left + (right - left) / 2;
    uint64_t c = sample_time_us(t, center);
    if (req < c) {
      right = center;
    } else if (req > c) {
      left = center + 1;
    } else {
      *index = t.by_time[center].sample;
      return true;
    }
  }
  size_t closest = left;
  if (closest == n) {
    if (flags == Find::kAfter) return false;
    flags = Find::kBefore;
  } else if (closest == 0) {
    flags = Find::kAfter;
  }
  if (flags == Find::kBefore) {
    --closest;
  } else if (flags == Find::kClosest) {
    if (abs_difference(sample_time_us(t, closest), req) > abs_difference(req, sample_time_us(t, closest - 1))) --closest;
  }
  *index = t.by_time[closest].sample;
  return true;
}

// SampleTable::findSyncSampleNear: false for ERROR_OUT_OF_RANGE.
bool find_sync_sample_near(const Track& t, uint32_t start, Find flags, uint32_t* index) {
  if (!t.has_sync_table) {
    *index = start;
    return true;
  }
  const auto& s = t.sync_samples;
  if (s.empty()) {
    *index = 0;
    return true;
  }
  size_t left = 0, right = s.size();
  while (left < right) {
    size_t center = left + (right - left) / 2;
    if (start < s[center]) {
      right = center;
    } else if (start > s[center]) {
      left = center + 1;
    } else {
      *index = s[center];
      return true;
    }
  }
  if (left == s.size()) {
    if (flags == Find::kAfter) return false;
    flags = Find::kBefore;
  } else if (left == 0) {
    flags = Find::kAfter;
  }
  if (flags == Find::kBefore) {
    --left;
  } else if (flags == Find::kClosest) {
    // The decoding times, as SampleIterator::getSampleTime gives them.
    uint64_t sample_time = start < t.decode_times.size() ? t.decode_times[start] : 0;
    uint64_t upper = t.decode_times[s[left]], lower = t.decode_times[s[left - 1]];
    if (abs_difference(upper, sample_time) > abs_difference(sample_time, lower)) --left;
  }
  *index = s[left];
  return true;
}

// value * 1000000 / timescale as MPEG4Source::rescaleTime gives it.
int64_t rescale_us(uint64_t ticks, uint32_t timescale) {
  return int64_t(std::min<uint64_t>(scale_down(ticks, 1000000, timescale), uint64_t(INT64_MAX)));
}

// The composition time a presentation time stands for, by the elst's shifts.
int64_t unshifted_us(const Track& t, int64_t time_us) {
  if (t.elst_initial_empty_edit_ticks > 0) {
    time_us = std::max<int64_t>(time_us - rescale_us(t.elst_initial_empty_edit_ticks, t.timescale), 0);
  }
  if (t.elst_shift_start_ticks > 0) {
    const int64_t shift = rescale_us(t.elst_shift_start_ticks, t.timescale);
    time_us = time_us > INT64_MAX - shift ? INT64_MAX : time_us + shift;
  }
  return time_us;
}

}  // namespace

Extractor::Extractor(std::shared_ptr<ByteSource> source, Container container)
    : source_(std::move(source)), container_(std::move(container)) {
  for (const Track& t : container_.tracks) {
    if (t.ogg) ogg_ = t.ogg->start();
  }
}

bool Extractor::select_track(size_t index) {
  if (index >= container_.tracks.size()) return false;
  for (const Selected& s : selected_) {
    if (s.track == index) return true;  // already selected
  }
  Selected s;
  s.track = index;
  if (const auto& mp3 = container_.tracks[index].mp3) s.cursor = mp3->start();
  if (const auto& amr = container_.tracks[index].amr) s.amr = amr->start();
  if (const auto& fragments = container_.tracks[index].fragments; fragments && !fragments->start(*source_, s.fragment)) return false;
  if (const auto& matroska = container_.tracks[index].matroska; matroska && !matroska->start(*source_, s.matroska)) return false;
  selected_.push_back(std::move(s));
  return true;
}

bool Extractor::unselect_track(size_t index) {
  if (index >= container_.tracks.size()) return false;
  for (size_t i = 0; i < selected_.size(); ++i) {
    if (selected_[i].track == index) {
      selected_.erase(selected_.begin() + long(i));
      break;
    }
  }
  return true;
}

// fetchTrackSamples, with MPEG4Source::read's and AACSource::read's seeking.
void Extractor::fetch(Selected& s, bool seek, int64_t time_us, SeekMode mode) {
  const Track& t = container_.tracks[s.track];
  if (t.mp3) {
    if (!seek && (s.final != Status::kOk || s.has_head)) return;
    const Mp3Stream::Status status = t.mp3->read(*source_, s.cursor, seek ? time_us : -1, s.frame);
    s.has_head = status == Mp3Stream::Status::kOk;
    s.final = s.has_head ? Status::kOk : status == Mp3Stream::Status::kError ? Status::kError : Status::kEndOfStream;
    return;
  }
  if (t.ogg) {
    if (!seek && (s.final != Status::kOk || s.has_head)) return;
    const OggStream::Status status = t.ogg->read(*source_, ogg_, seek ? time_us : -1, s.frame);
    s.has_head = status == OggStream::Status::kOk;
    s.final = s.has_head ? Status::kOk : status == OggStream::Status::kError ? Status::kError : Status::kEndOfStream;
    return;
  }
  if (t.wav) {
    if (!seek && (s.final != Status::kOk || s.has_head)) return;
    const WavStream::Status status = t.wav->read(*source_, s.wav_position, seek ? time_us : -1, s.frame);
    s.has_head = status == WavStream::Status::kOk;
    s.final = s.has_head ? Status::kOk : status == WavStream::Status::kError ? Status::kError : Status::kEndOfStream;
    return;
  }
  if (t.amr) {
    if (!seek && (s.final != Status::kOk || s.has_head)) return;
    const AmrStream::Status status = t.amr->read(*source_, s.amr, seek ? time_us : -1, mode, s.frame);
    s.has_head = status == AmrStream::Status::kOk;
    s.final = s.has_head ? Status::kOk : status == AmrStream::Status::kError ? Status::kError : Status::kEndOfStream;
    return;
  }
  if (t.flac) {
    if (!seek && (s.final != Status::kOk || s.has_head)) return;
    s.has_head = t.flac->read(*source_, s.flac, seek ? time_us : -1, s.frame) == FlacStream::Status::kOk;
    s.final = s.has_head ? Status::kOk : Status::kEndOfStream;
    return;
  }
  if (t.matroska) {
    if (!seek && (s.final != Status::kOk || s.has_head)) return;
    const MatroskaStream::Status status = t.matroska->read(*source_, s.matroska, seek ? time_us : -1, s.frame);
    s.has_head = status == MatroskaStream::Status::kOk;
    s.final = s.has_head ? Status::kOk : status == MatroskaStream::Status::kError ? Status::kError : Status::kEndOfStream;
    return;
  }
  if (t.fragments) {
    if (!seek && (s.final != Status::kOk || s.has_head)) return;
    const FragmentStream::Status status = t.fragments->read(*source_, s.fragment, seek ? time_us : -1, mode, s.frame);
    s.has_head = status == FragmentStream::Status::kOk;
    s.final = s.has_head ? Status::kOk : status == FragmentStream::Status::kError ? Status::kError : Status::kEndOfStream;
    return;
  }
  if (seek) {
    s.final = Status::kOk;
    s.has_head = false;
    if (t.adts) {
      if (t.frame_duration_us > 0) {
        int64_t d = t.frame_duration_us, frame;
        if (mode == SeekMode::kNextSync) frame = (time_us + d - 1) / d;
        else if (mode == SeekMode::kClosestSync) frame = (time_us + d / 2) / d;
        else frame = time_us / d;
        if (frame < 0 || frame >= int64_t(t.samples.size())) {
          s.final = Status::kError;  // AMEDIA_ERROR_MALFORMED
          return;
        }
        s.position = size_t(frame);
      }
    } else {
      Find flags = mode == SeekMode::kPreviousSync ? Find::kBefore
                 : mode == SeekMode::kNextSync     ? Find::kAfter
                                                   : Find::kClosest;
      uint32_t index = 0, sync = 0;
      bool ok = find_sample_at_time(t, uint64_t(unshifted_us(t, time_us)), flags, &index);
      sync = index;
      // Every audio sample is a sync sample (stss of audio tracks is not trusted).
      if (ok && !t.audio) ok = find_sync_sample_near(t, index, flags, &sync);
      if (!ok) {
        s.final = Status::kEndOfStream;  // ERROR_OUT_OF_RANGE: as at the end of the stream
        return;
      }
      s.position = sync;
    }
  } else if (s.final != Status::kOk || s.has_head) {
    return;
  }
  if (s.position < t.samples.size()) {
    s.has_head = true;
    s.head = s.position++;
  } else {
    s.final = Status::kEndOfStream;
  }
}

int64_t Extractor::thumbnail_us(size_t track) {
  if (track >= container_.tracks.size()) return 0;
  const Track& t = container_.tracks[track];
  if (t.matroska) return t.matroska->thumbnail_us(*source_);
  if (t.fragments) {
    const FormatValue* duration = t.format.find("durationUs");
    return duration ? duration->number / 4 : 0;
  }
  // SampleTable::findThumbnailSample, and the composition time as it is.
  uint32_t best = 0;
  uint32_t most = 0;
  for (size_t i = 0; t.has_sync_table && i < std::min<size_t>(t.sync_samples.size(), 20); ++i) {
    const uint32_t sample = t.sync_samples[i];
    if (sample < t.samples.size() && t.samples[sample].size > most) {
      most = t.samples[sample].size;
      best = sample;
    }
  }
  for (const Track::TimeEntry& e : t.by_time) {
    if (e.sample == best) return t.timescale ? int64_t(e.composition_time * 1000000) / t.timescale : 0;
  }
  return 0;
}

bool Extractor::seek_to_frame(int64_t target, bool by_index, int64_t* wanted_us) {
  *wanted_us = -1;
  if (selected_.size() != 1) return false;
  Selected& s = selected_[0];
  const Track& t = container_.tracks[s.track];
  if (t.matroska || t.fragments) {
    if (t.matroska && by_index) return false;
    seek_to(target, SeekMode::kPreviousSync);
    return s.has_head;
  }
  // The closest sample, whatever it is, then the sync sample at or before it, even if the next one is closer.
  uint32_t index = 0, sync = 0;
  bool ok = target >= 0;
  if (ok && by_index) {
    ok = uint64_t(target) < t.by_time.size();
    if (ok) index = t.by_time[size_t(target)].sample;
  } else if (ok) {
    ok = find_sample_at_time(t, uint64_t(unshifted_us(t, target)), Find::kClosest, &index);
  }
  ok = ok && find_sync_sample_near(t, index, Find::kBefore, &sync) && index < t.samples.size() && sync < t.samples.size();
  s.has_head = ok;
  s.final = ok ? Status::kOk : Status::kEndOfStream;
  if (!ok) return false;
  s.head = sync;
  s.position = size_t(sync) + 1;
  *wanted_us = std::max<int64_t>(t.samples[index].time_us, 0);
  return true;
}

const Sample& Extractor::head(const Selected& s) const {
  const Track& t = container_.tracks[s.track];
  return t.mp3 || t.ogg || t.wav || t.amr || t.fragments || t.flac || t.matroska ? s.frame : t.samples[s.head];
}

int64_t Extractor::fetch_all(bool seek, int64_t time_us, SeekMode mode, Status* status) {
  int64_t min = -1;
  *status = Status::kEndOfStream;
  for (size_t i = 0; i < selected_.size(); ++i) {
    Selected& s = selected_[i];
    fetch(s, seek, time_us, mode);
    if (s.final == Status::kError && !s.has_head) {
      *status = Status::kError;
      return -1;
    }
    if (!s.has_head) continue;
    if (min < 0) {
      min = int64_t(i);
    } else {
      if (head(s).time_us < head(selected_[size_t(min)]).time_us) min = int64_t(i);
    }
  }
  if (min >= 0) *status = Status::kOk;
  return min;
}

void Extractor::seek_to(int64_t time_us, SeekMode mode) {
  Status status;
  // A negative time is no seek (fetchTrackSamples only seeks to times >= 0).
  fetch_all(time_us >= 0, time_us, mode, &status);
}

Extractor::Status Extractor::current(size_t* track, const Sample** sample) {
  Status status;
  int64_t i = fetch_all(false, -1, SeekMode::kPreviousSync, &status);
  if (i < 0) return status;
  const Selected& s = selected_[size_t(i)];
  if (track) *track = s.track;
  if (sample) *sample = &head(s);
  return Status::kOk;
}

Extractor::Status Extractor::advance() {
  Status status;
  int64_t i = fetch_all(false, -1, SeekMode::kPreviousSync, &status);
  if (i < 0) return status;
  selected_[size_t(i)].has_head = false;
  i = fetch_all(false, -1, SeekMode::kPreviousSync, &status);
  if (i < 0) return status;
  return Status::kOk;
}

}  // namespace aa::bridge::media
