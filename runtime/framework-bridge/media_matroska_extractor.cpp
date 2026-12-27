// MatroskaExtractor's tracks (media_matroska.h).
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_csd.h"
#include "framework-bridge/media_flac.h"
#include "framework-bridge/media_matroska.h"

namespace aa::bridge::media {

namespace {

using ByteVector = std::vector<uint8_t>;

constexpr uint64_t kMostInMemory = 64u << 20;  // of Info, Tracks, SeekHead or Cues: as open_mp4's boxes
constexpr size_t kMostTracks = 1000;
// Header stripping is for a few bytes; a long one on every frame of one byte would never end.
constexpr size_t kMostStripped = 1024;
constexpr size_t kFirstFrame = 256 * 1024;  // of it, what is looked through for a missing CodecPrivate

uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

ByteVector le64_bytes(uint64_t v) {
  ByteVector out;
  for (int i = 0; i < 8; ++i) out.push_back(uint8_t(v >> (8 * i)));
  return out;
}

int32_t to_int32(double v) {
  if (std::isnan(v)) return 0;
  return int32_t(std::clamp(v, double(std::numeric_limits<int32_t>::min()), double(std::numeric_limits<int32_t>::max())));
}
int32_t to_int32(uint64_t v) { return int32_t(uint32_t(v)); }  // cut, as AMediaFormat_setInt32's argument is

// The Colour element; what is not there is absent.
struct Colour {
  std::optional<uint64_t> primaries, transfer, matrix, range, max_cll, max_fall;
  // MasteringMetadata: red, green, blue, white; a point is there when one of its coordinates is.
  struct Point {
    bool set = false;
    double x = 0, y = 0;
  } points[4];
  double luminance_max = -1, luminance_min = -1;
};

struct TrackEntry {
  uint64_t number = 0, type = 0;
  std::string codec;
  ByteVector codec_private;
  std::optional<std::string> language;
  uint64_t codec_delay = 0, seek_preroll = 0;
  uint64_t width = 0, height = 0, display_width = 0, display_height = 0, display_unit = 0;
  std::optional<Colour> colour;
  double sample_rate = 8000;
  uint64_t channels = 1, bit_depth = 0;
  ByteVector stripped;
  std::optional<ByteVector> key;  // encrypted
};

bool parse_colour(std::span<const uint8_t> data, Colour& out) {
  EbmlChildren c(data);
  while (c.next()) {
    switch (c.id()) {
      case 0x55b1: out.matrix = c.number(2); break;
      case 0x55b9: out.range = c.number(); break;
      case 0x55ba: out.transfer = c.number(2); break;
      case 0x55bb: out.primaries = c.number(2); break;
      case 0x55bc: out.max_cll = c.number(); break;
      case 0x55bd: out.max_fall = c.number(); break;
      case 0x55d0: {
        EbmlChildren m(c.body());
        while (m.next()) {
          const uint32_t id = m.id();
          if (id >= 0x55d1 && id <= 0x55d8) {
            Colour::Point& p = out.points[(id - 0x55d1) / 2];
            p.set = true;
            ((id - 0x55d1) % 2 ? p.y : p.x) = m.real();
          } else if (id == 0x55d9) {
            out.luminance_max = m.real();
          } else if (id == 0x55da) {
            out.luminance_min = m.real();
          }
        }
        if (m.broken()) return false;
        break;
      }
      default: break;
    }
  }
  return !c.broken();
}

// ContentEncodings: what initTrackInfo takes of them.
bool parse_encodings(std::span<const uint8_t> data, TrackEntry& out) {
  EbmlChildren list(data);
  while (list.next()) {
    if (list.id() != 0x6240) continue;
    EbmlChildren encoding(list.body());
    while (encoding.next()) {
      EbmlChildren c(encoding.body());
      if (encoding.id() == 0x5034) {
        uint64_t algorithm = 0;
        ByteVector settings;
        while (c.next()) {
          if (c.id() == 0x4254) algorithm = c.number();
          else if (c.id() == 0x4255) settings.assign(c.body().begin(), c.body().end());
        }
        if (algorithm == 3 && !settings.empty()) out.stripped = std::move(settings);
      } else if (encoding.id() == 0x5035) {
        ByteVector key;
        while (c.next()) {
          if (c.id() == 0x47e2) key.assign(c.body().begin(), c.body().end());
        }
        out.key = std::move(key);
      }
      if (c.broken()) return false;
    }
    if (encoding.broken()) return false;
  }
  return !list.broken() && out.stripped.size() <= kMostStripped;
}

bool parse_track(std::span<const uint8_t> data, TrackEntry& t) {
  EbmlChildren c(data);
  while (c.next()) {
    switch (c.id()) {
      case 0xd7: t.number = c.number(); break;
      case 0x83: t.type = c.number(); break;
      case 0x86: t.codec = c.text(); break;
      case 0x63a2: t.codec_private.assign(c.body().begin(), c.body().end()); break;
      case 0x22b59c: t.language = c.text(); break;
      case 0x56aa: t.codec_delay = c.number(); break;
      case 0x56bb: t.seek_preroll = c.number(); break;
      case 0x6d80:
        if (!parse_encodings(c.body(), t)) return false;
        break;
      case 0xe0: {
        EbmlChildren v(c.body());
        while (v.next()) {
          switch (v.id()) {
            case 0xb0: t.width = v.number(); break;
            case 0xba: t.height = v.number(); break;
            case 0x54b0: t.display_width = v.number(); break;
            case 0x54ba: t.display_height = v.number(); break;
            case 0x54b2: t.display_unit = v.number(); break;
            case 0x55b0:
              if (!parse_colour(v.body(), t.colour.emplace())) return false;
              break;
            default: break;
          }
        }
        if (v.broken()) return false;
        break;
      }
      case 0xe1: {
        EbmlChildren a(c.body());
        while (a.next()) {
          if (a.id() == 0xb5) t.sample_rate = a.real(8000);
          else if (a.id() == 0x9f) t.channels = a.number(1);
          else if (a.id() == 0x6264) t.bit_depth = a.number();
        }
        if (a.broken()) return false;
        break;
      }
      default: break;
    }
  }
  return !c.broken() && t.number != 0;
}

bool parse_cues(std::span<const uint8_t> data, std::vector<MatroskaCue>& out) {
  EbmlChildren c(data);
  uint64_t index = 0;
  while (c.next()) {
    if (c.id() != 0xbb) continue;
    const size_t first = out.size();
    uint64_t time = 0;
    EbmlChildren point(c.body());
    while (point.next()) {
      if (point.id() == 0xb3) time = point.number();
      if (point.id() != 0xb7) continue;
      MatroskaCue cue;
      cue.index = index;
      EbmlChildren p(point.body());
      while (p.next()) {
        if (p.id() == 0xf7) cue.track = p.number();
        else if (p.id() == 0xf1) cue.cluster = p.number();
        else if (p.id() == 0x5378) cue.block = p.number(1);
      }
      if (p.broken()) return false;
      // One that leads nowhere is left out; a point has at most one of each track.
      if (cue.track != 0 && out.size() - first < kMostTracks) out.push_back(cue);
    }
    if (point.broken()) return false;
    for (size_t i = first; i < out.size(); ++i) out[i].time = time;
    ++index;
  }
  return !c.broken();
}

// --- The formats (addTracks, then Utils.cpp's convertMessageToMetaData and convertMetaDataToMessage) ---

// isHdr10or10Plus.
bool is_hdr10(const Format& f) {
  const FormatValue* transfer = f.find("color-transfer");
  return transfer ? transfer->number == 6 : f.find("hdr-static-info") != nullptr;  // kColorTransferST2084
}

// getColorInformation, over ColorUtils' tables of what MediaFormat has a number for.
void set_colour(const Colour& c, Format& f) {
  const auto aspect = [](const std::optional<uint64_t>& v) { return v && *v <= INT32_MAX ? int(*v) : 2; };  // 2: unspecified
  const int primaries = aspect(c.primaries), transfer = aspect(c.transfer), matrix = aspect(c.matrix);
  f.set_int32("color-range", c.range == 2 ? 1 : 2);  // full, or limited whatever else it says
  const bool bt709 = matrix == 1, bt601 = matrix == 5 || matrix == 6, smpte240 = matrix == 7, bt2020 = matrix == 9;
  int32_t standard = 0;
  switch (primaries) {
    case 1: standard = bt709 ? 1 : 0; break;
    case 4: standard = matrix == 4 ? 8 : 0; break;
    case 5: standard = bt601 ? 2 : bt709 ? 3 : 0; break;
    case 6:
    case 7: standard = bt601 ? 4 : smpte240 ? 5 : 0; break;
    case 8: standard = bt2020 ? 9 : 0; break;
    case 9: standard = bt2020 ? 6 : matrix == 10 ? 7 : 0; break;
    case 12: standard = bt601 ? 10 : 0; break;
    default: break;
  }
  if (standard != 0) f.set_int32("color-standard", standard);
  int32_t curve = 0;
  switch (transfer) {
    case 1: case 6: case 14: case 15: curve = 3; break;  // SMPTE 170M
    case 4: curve = 4; break;
    case 5: curve = 5; break;
    case 8: curve = 1; break;
    case 13: curve = 2; break;
    case 16: curve = 6; break;  // ST 2084
    case 18: curve = 7; break;  // HLG
    default: break;
  }
  if (curve != 0) f.set_int32("color-transfer", curve);

  // HDRStaticInfo of type 1: red, green, blue and white in 50000ths, the luminances (the least in 10000ths).
  uint16_t info[12] = {};
  const auto valid = [](const Colour::Point& p) { return p.set && p.x >= 0 && p.x <= 1 && p.y >= 0 && p.y <= 1; };
  const auto put = [&](size_t at, const Colour::Point& p) {
    info[at] = uint16_t(50000 * p.x + 0.5);
    info[at + 1] = uint16_t(50000 * p.y + 0.5);
  };
  if (valid(c.points[0]) && valid(c.points[1]) && valid(c.points[2])) {
    for (size_t i = 0; i < 3; ++i) put(2 * i, c.points[i]);
  }
  if (valid(c.points[3])) put(6, c.points[3]);
  if (c.luminance_max >= 0.5 && c.luminance_max < 65535.5) info[8] = uint16_t(c.luminance_max + 0.5);
  if (c.luminance_min >= 0.00005 && c.luminance_min < 6.55355) info[9] = uint16_t(10000 * c.luminance_min + 0.5);
  if (c.max_cll && *c.max_cll <= UINT16_MAX) info[10] = uint16_t(*c.max_cll);
  if (c.max_fall && *c.max_fall <= UINT16_MAX) info[11] = uint16_t(*c.max_fall);
  if (std::all_of(std::begin(info), std::end(info), [](uint16_t v) { return v == 0; })) return;
  ByteVector bytes = {0};  // the type
  for (const uint16_t v : info) bytes.push_back(uint8_t(v)), bytes.push_back(uint8_t(v >> 8));
  f.set_buffer("hdr-static-info", std::move(bytes));
}

// parseMpeg4ProfileLevelFromCsd: by the byte behind the visual_object_sequence_start_code.
void set_mpeg4_profile(const ByteVector& csd, Format& f) {
  static constexpr uint8_t kCode[] = {0, 0, 1, 0xb0};
  const auto at = std::search(csd.begin(), csd.end(), std::begin(kCode), std::end(kCode));
  if (csd.end() - at < 5) return;
  struct Row {
    uint8_t indication;
    uint16_t profile, level;  // MPEG4Profile*, MPEG4Level*
  };
  static constexpr Row kRows[] = {
      {0x01, 0x1, 0x4},      {0x02, 0x1, 0x8},      {0x03, 0x1, 0x10},     {0x04, 0x1, 0x40},     {0x05, 0x1, 0x80},
      {0x06, 0x1, 0x100},    {0x08, 0x1, 0x1},      {0x09, 0x1, 0x2},      {0x10, 0x2, 0x1},      {0x11, 0x2, 0x4},
      {0x12, 0x2, 0x8},      {0x21, 0x4, 0x4},      {0x22, 0x4, 0x8},      {0x32, 0x8, 0x8},      {0x33, 0x8, 0x10},
      {0x34, 0x8, 0x20},     {0x51, 0x20, 0x4},     {0x61, 0x40, 0x4},     {0x62, 0x40, 0x8},     {0x63, 0x80, 0x4},
      {0x64, 0x80, 0x8},     {0x71, 0x100, 0x4},    {0x72, 0x100, 0x8},    {0x81, 0x200, 0x4},    {0x82, 0x200, 0x8},
      {0x91, 0x400, 0x4},    {0x92, 0x400, 0x8},    {0x93, 0x400, 0x10},   {0x94, 0x400, 0x20},   {0xa1, 0x800, 0x4},
      {0xa2, 0x800, 0x8},    {0xa3, 0x800, 0x10},   {0xb1, 0x1000, 0x4},   {0xb2, 0x1000, 0x8},   {0xb3, 0x1000, 0x10},
      {0xb4, 0x1000, 0x20},  {0xc1, 0x2000, 0x4},   {0xc2, 0x2000, 0x8},   {0xd1, 0x4000, 0x4},   {0xd2, 0x4000, 0x8},
      {0xd3, 0x4000, 0x10},  {0xf0, 0x8000, 0x1},   {0xf1, 0x8000, 0x4},   {0xf2, 0x8000, 0x8},   {0xf3, 0x8000, 0x10},
      {0xf4, 0x8000, 0x20},  {0xf5, 0x8000, 0x80},  {0xf7, 0x8000, 0x18}};
  for (const Row& row : kRows) {
    if (row.indication != at[4]) continue;
    f.set_int32("profile", row.profile);
    f.set_int32("level", row.level);
  }
}

// parseVp9ProfileLevelFromCsd: features of an id, a length and a value.
void set_vp9_profile(const ByteVector& csd, Format& f) {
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
void set_av1_profile(const ByteVector& csd, Format& f) {
  if (csd.size() < 4 || csd[0] != 0x81) return;
  const bool ten_bits = csd[2] & 0x40;
  if (csd[1] >> 5 == 0) f.set_int32("profile", !ten_bits ? 1 : is_hdr10(f) ? 0x1000 : 2);  // AV1ProfileMain8, Main10HDR10, Main10
  if (const int level = csd[1] & 0x1f; level <= 23) f.set_int32("level", 1 << level);
}

// A csd-0 that travels as an ESDS (reassembleESDS), whose bit rates come out on the other side.
void set_esds(const ByteVector& csd, Format& f) {
  f.set_buffer("csd-0", csd);
  f.set_int32("bitrate", int32_t(kReassembledEsdsBitrate));
  f.set_int32("max-bitrate", int32_t(kReassembledEsdsBitrate));
}

// addVorbisCodecInfo: the three headers behind their Xiph-laced lengths.
bool set_vorbis(const ByteVector& p, Format& f) {
  if (p.empty() || p[0] != 2) return false;
  size_t at = 1, lengths[2] = {};
  for (size_t& length : lengths) {
    uint8_t b = 0;
    do {
      if (at >= p.size()) return false;
      b = p[at++];
      length += b;
    } while (b == 0xff);
  }
  // As there, the types are looked at where the lengths lead.
  if (lengths[0] + lengths[1] >= p.size() - at || p[at] != 1 || p[at + lengths[0]] != 3) return false;
  const size_t books = at + lengths[0] + lengths[1];
  if (p[books] != 5) return false;
  f.set_buffer("csd-0", ByteVector(p.begin() + ptrdiff_t(at), p.begin() + ptrdiff_t(at + lengths[0])));
  f.set_buffer("csd-1", ByteVector(p.begin() + ptrdiff_t(books), p.end()));
  return true;
}

// addFlacMetadata; FLACDecoder::parseMetadata wants every block up to the last.
void set_flac(const ByteVector& p, Format& f) {
  f.set_buffer("csd-0", p);
  int32_t largest = 64 << 10;
  if (p.size() >= 42 && std::memcmp(p.data(), "fLaC", 4) == 0 && (p[4] & 0x7f) == 0 && p[5] == 0 && p[6] == 0 && p[7] == 34) {
    size_t at = 4;
    bool last = false;
    while (!last && p.size() - at >= 4) {
      const size_t length = size_t(p[at + 1]) << 16 | size_t(p[at + 2]) << 8 | p[at + 3];
      if (length > p.size() - at - 4) break;
      last = p[at] & 0x80;
      at += 4 + length;
    }
    if (last) {
      const FlacInfo info = parse_flac_info(&p[8]);
      largest = int32_t(info.max_frame ? info.max_frame : (info.bits + 7) / 8 * info.max_block * info.channels);
    }
  }
  f.set_int32("max-input-size", largest);
}

// --- What the first frame says when there is no CodecPrivate -----------------------------------------

// FindNAL: the first NAL unit of that type in Annex B.
std::optional<ByteVector> find_nal(const ByteVector& data, uint8_t type) {
  const auto start_code = [&](size_t from) {
    for (size_t i = from; i + 2 < data.size(); ++i) {
      if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) return i;
    }
    return data.size();
  };
  for (size_t at = start_code(0); at < data.size();) {
    const size_t start = at + 3, next = start_code(start);
    size_t end = next;
    while (end > start + 1 && data[end - 1] == 0) --end;
    if (end > start && (data[start] & 0x1f) == type) return ByteVector(data.begin() + ptrdiff_t(start), data.begin() + ptrdiff_t(end));
    at = next;
  }
  return std::nullopt;
}

uint32_t parse_ue(BitReader& r) {
  size_t zeros = 0;
  while (r.left() > 0 && r.get(1) == 0) ++zeros;
  return zeros < 32 ? r.get(zeros) + (uint32_t(1) << zeros) - 1 : 0;
}

// FindAVCDimensions, in 64 bits: a size out of range is 0.
void set_avc_dimensions(const ByteVector& sps, Format& f) {
  BitReader r(std::span<const uint8_t>(sps).subspan(1));
  const uint32_t profile = r.get(8);
  r.skip(16);
  parse_ue(r);
  uint32_t chroma = 1;
  if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 || profile == 83 || profile == 86) {
    chroma = parse_ue(r);
    if (chroma == 3) r.skip(1);
    parse_ue(r);
    parse_ue(r);
    r.skip(1);
    if (r.get(1)) {  // the scaling lists
      for (int i = 0; i < 8; ++i) {
        if (!r.get(1)) continue;
        int32_t last = 8, next = 8;
        for (int j = 0; j < (i < 6 ? 16 : 64); ++j) {
          if (next != 0) {
            const uint32_t code = parse_ue(r);
            const int64_t delta = code & 1 ? (int64_t(code) + 1) / 2 : -int64_t(code / 2);
            next = int32_t((last + std::clamp<int64_t>(delta, -128, 127) + 256) % 256);
          }
          if (next != 0) last = next;
        }
      }
    }
  }
  parse_ue(r);
  const uint32_t order = parse_ue(r);
  if (order == 0) {
    parse_ue(r);
  } else if (order == 1) {
    r.skip(1);
    parse_ue(r);
    parse_ue(r);
    for (uint32_t n = parse_ue(r); n > 0 && r.left() > 0; --n) parse_ue(r);
  }
  parse_ue(r);
  r.skip(1);
  int64_t width = (int64_t(parse_ue(r)) + 1) * 16, height = (int64_t(parse_ue(r)) + 1) * 16;
  const uint32_t frames_only = r.get(1);
  height *= 2 - frames_only;
  if (!frames_only) r.skip(1);
  r.skip(1);
  if (r.get(1)) {  // cropping
    const int64_t x = int64_t(parse_ue(r)) + parse_ue(r), y = int64_t(parse_ue(r)) + parse_ue(r);
    width -= x * (chroma == 0 || chroma == 3 ? 1 : 2);
    height -= y * (chroma == 1 ? 2 : 1) * (2 - frames_only);
  }
  f.set_int32("width", width < 0 || width > INT32_MAX ? 0 : int32_t(width));
  f.set_int32("height", height < 0 || height > INT32_MAX ? 0 : int32_t(height));
  if (!r.get(1) || !r.get(1)) return;  // no VUI, or no aspect ratio in it
  static constexpr uint8_t kRatios[][2] = {{0, 0},   {1, 1},   {12, 11}, {10, 11}, {16, 11}, {40, 33},  {24, 11}, {20, 11}, {32, 11},
                                           {80, 33}, {18, 11}, {15, 11}, {64, 33}, {160, 99}, {4, 3},   {3, 2},   {2, 1}};
  const uint32_t ratio = r.get(8);
  uint32_t across = 0, down = 0;
  if (ratio == 255) {
    across = r.get(16);
    down = r.get(16);
  } else if (ratio < std::size(kRatios)) {
    across = kRatios[ratio][0];
    down = kRatios[ratio][1];
  }
  if (across > 0 && down > 0 && (across != 1 || down != 1)) {
    f.set_int32("sar-width", int32_t(across));
    f.set_int32("sar-height", int32_t(down));
  }
}

// MakeAVCCodecSpecificData; false without parameter sets (AOSP aborts on an SPS alone).
bool synthesize_avc(const ByteVector& frame, Track& track) {
  const auto sps = find_nal(frame, 7), pps = find_nal(frame, 8);
  if (!sps || !pps || sps->size() < 4 || sps->size() > UINT16_MAX || pps->size() > UINT16_MAX) return false;
  ByteVector avcc = {1, (*sps)[1], (*sps)[2], (*sps)[3], 0xfd, 0xe1, uint8_t(sps->size() >> 8), uint8_t(sps->size())};
  avcc.insert(avcc.end(), sps->begin(), sps->end());
  avcc.insert(avcc.end(), {1, uint8_t(pps->size() >> 8), uint8_t(pps->size())});
  avcc.insert(avcc.end(), pps->begin(), pps->end());
  set_avc_dimensions(*sps, track.format);
  track.format_valid = set_avc_config(avcc, track.format) && track.format.find("width")->number > 0 && track.format.find("height")->number > 0;
  return true;
}

// MakeVP9CodecSpecificDataFromFirstFrame: the features the uncompressed header tells; nothing when it is
// not one a stream can start with.
ByteVector synthesize_vp9(const ByteVector& frame) {
  BitReader r(frame);
  if (frame.empty() || r.get(2) != 2) return {};
  const uint32_t low = r.get(1), profile = r.get(1) * 2 + low;
  if ((profile == 3 && r.get(1) != 0) || r.get(1)) return {};
  const bool key = r.get(1) == 0;
  if (r.left() < 2) return {};
  const bool shown = r.get(1), resilient = r.get(1);
  if (!key) {
    const bool intra_only = !shown && r.get(1);
    if (!resilient) r.skip(2);
    if (!intra_only) return {};
  }
  if (r.left() < 24 || r.get(24) != 0x498342) return {};
  uint8_t depth = 8;
  std::optional<uint8_t> subsampling = 3;
  if (key || profile > 0) {
    if (r.left() < (profile >= 2 ? 4u : 3u)) return {};
    if (profile >= 2) depth = r.get(1) ? 12 : 10;
    const bool odd = profile == 1 || profile == 3;
    if (r.get(3) != 7) {
      if (r.left() < (odd ? 3u : 1u)) return {};
      r.skip(1);
      if (odd) {
        const uint32_t x = r.get(1), y = r.get(1);
        subsampling = uint8_t(x << 1 & y);  // as there: always 0
      }
    } else if (odd) {
      subsampling = 0;
    } else {
      subsampling.reset();
    }
  }
  ByteVector csd = {1, 1, uint8_t(profile), 3, 1, depth};
  if (subsampling) csd.insert(csd.end(), {4, 1, *subsampling});
  return csd;
}

// synthesizeMPEG2 (from the sequence header to the group of pictures) and synthesizeMPEG4 (from the start
// to the first picture); empty when it cannot be told.
ByteVector synthesize_mpeg(const ByteVector& frame, bool mpeg2) {
  const auto find = [&](size_t from, uint8_t code) {
    for (; from + 4 < frame.size(); ++from) {
      if (frame[from] == 0 && frame[from + 1] == 0 && frame[from + 2] == 1 && frame[from + 3] == code) return from;
    }
    return frame.size();
  };
  const size_t start = mpeg2 ? find(0, 0xb3) : 0, end = find(start, mpeg2 ? 0xb8 : 0xb6);
  if (start >= frame.size() || end >= frame.size()) return {};
  return ByteVector(frame.begin() + ptrdiff_t(start), frame.begin() + ptrdiff_t(end));
}

// --- addTracks ------------------------------------------------------------------------------------

const char* mime_of_fourcc(const uint8_t* p) {
  std::string name(p, p + 4);
  for (char& ch : name) ch = char(std::tolower(uint8_t(ch)));
  if (name == "mp4v") return "video/mp4v-es";
  if (name == "s263" || name == "h263") return "video/3gpp";
  if (name == "avc1" || name == "h264") return "video/avc";
  if (name == "mpg2") return "video/mpeg2";
  if (name == "xvid") return "video/xvid";
  if (name == "divx" || name == "dx50") return "video/divx";
  if (name == "div3" || name == "div4") return "video/divx3";
  return nullptr;  // Motion JPEG too: its track is left out
}

// The video part of a track's format; false when the track is left out.
bool describe_video(ByteSource& source, const TrackEntry& t, MatroskaStream& stream, Track& track) {
  Format& f = track.format;
  const ByteVector& p = t.codec_private;
  const char* mime = nullptr;
  bool from_frame = p.empty();
  if (t.codec == "V_MPEG4/ISO/AVC") mime = "video/avc";
  else if (t.codec == "V_MPEGH/ISO/HEVC") mime = p.empty() ? nullptr : "video/hevc";
  else if (t.codec == "V_MPEG4/ISO/ASP") mime = "video/mp4v-es";
  else if (t.codec == "V_VP8") mime = "video/x-vnd.on2.vp8";
  else if (t.codec == "V_VP9") mime = "video/x-vnd.on2.vp9";
  else if (t.codec == "V_AV1") mime = "video/av01";
  else if (t.codec == "V_MPEG2" || t.codec == "V_MPEG1") mime = "video/mpeg2";
  else if (t.codec == "V_MJPEG") mime = "video/x-motion-jpeg";
  else if (t.codec == "V_MS/VFW/FOURCC" && p.size() >= 20) mime = mime_of_fourcc(&p[16]), from_frame = true;
  if (!mime || t.width == 0 || t.width > INT32_MAX || t.height == 0 || t.height > INT32_MAX) return false;
  track.mime = mime;
  f.set_string("mime", mime);
  f.set_int32("width", int32_t(t.width));
  f.set_int32("height", int32_t(t.height));
  if (t.display_width > 0 && t.display_width <= INT32_MAX && t.display_height > 0 && t.display_height <= INT32_MAX) {
    uint64_t width = t.display_width, height = t.display_height;
    // Centimetres, inches and an aspect ratio alike.
    if (t.display_unit >= 1 && t.display_unit <= 3) {
      width = std::max(t.width, t.height * t.display_width / t.display_height);
      height = std::max(t.height, t.width * t.display_height / t.display_width);
    }
    if (t.display_unit <= 3 && width <= INT32_MAX && height <= INT32_MAX) {
      f.set_int32("display-width", int32_t(width));
      f.set_int32("display-height", int32_t(height));
    }
  }
  if (t.colour) set_colour(*t.colour, f);

  const auto frame = [&] { return stream.first_frame(source, kFirstFrame); };
  if (track.mime == "video/avc") {
    stream.kind = MatroskaStream::Kind::kLengthPrefixed;
    if (from_frame) {
      stream.nal_length_size = 0;  // as stored
      return synthesize_avc(frame(), track);
    }
    if (p.size() > 4) stream.nal_length_size = 1 + (p[4] & 3);
    track.format_valid = set_avc_config(p, f);
  } else if (track.mime == "video/hevc") {
    stream.kind = MatroskaStream::Kind::kLengthPrefixed;
    if (p.size() > 21) stream.nal_length_size = 1 + (p[21] & 3);
    track.format_valid = set_hevc_config(p, f);
    if (const FormatValue* profile = f.find("profile"); profile && profile->number == 2 && is_hdr10(f)) {
      f.set_int32("profile", 0x1000);  // HEVCProfileMain10HDR10
    }
  } else if (track.mime == "video/x-vnd.on2.vp9") {
    const ByteVector csd = from_frame ? synthesize_vp9(frame()) : p;
    if (!csd.empty()) {
      f.set_buffer("csd-0", csd);
      set_vp9_profile(csd, f);
    }
  } else if (track.mime == "video/av01") {
    if (!p.empty()) {
      f.set_buffer("csd-0", p);
      set_av1_profile(p, f);
    }
  } else if (track.mime != "video/x-vnd.on2.vp8" && track.mime != "video/x-motion-jpeg" && track.mime != "video/3gpp") {
    const bool mpeg2 = track.mime == "video/mpeg2";
    const ByteVector csd = from_frame ? synthesize_mpeg(frame(), mpeg2) : p;
    if (csd.empty()) return false;
    if (track.mime == "video/mp4v-es") {
      set_esds(csd, f);
      set_mpeg4_profile(csd, f);
    } else {
      f.set_buffer("csd-0", csd);
    }
  }
  return true;
}

bool describe_audio(const TrackEntry& t, MatroskaStream& stream, Track& track) {
  Format& f = track.format;
  const ByteVector& p = t.codec_private;
  std::string mime;
  if (t.codec == "A_AAC") {
    if (p.size() < 2) return false;
    mime = "audio/mp4a-latm";
    set_esds(p, f);
    set_aac_profile(p, f);
  } else if (t.codec == "A_VORBIS") {
    mime = "audio/vorbis";
    stream.kind = MatroskaStream::Kind::kVorbis;
    if (!set_vorbis(p, f)) return false;
  } else if (t.codec == "A_OPUS") {
    mime = "audio/opus";
    f.set_buffer("csd-0", p);
    f.set_buffer("csd-1", le64_bytes(t.codec_delay));
    f.set_buffer("csd-2", le64_bytes(t.seek_preroll));
  } else if (t.codec == "A_MPEG/L3") {
    mime = "audio/mpeg";
  } else if (t.codec == "A_MPEG/L2") {
    mime = "audio/mpeg-L2";
  } else if (t.codec == "A_FLAC") {
    mime = "audio/flac";
    set_flac(p, f);
  } else if (t.codec == "A_PCM/INT/LIT" || t.codec == "A_PCM/INT/BIG") {
    mime = "audio/raw";
    const bool big = t.codec == "A_PCM/INT/BIG";
    f.set_int32("pcm-big-endian", big);
    if (big && t.bit_depth == 16) stream.kind = MatroskaStream::Kind::kBigEndian16;
  } else if (t.codec == "A_MS/ACM" && p.size() >= 18) {
    // A WAVEFORMATEX, and what each format wants behind it.
    size_t least = 0;
    switch (le16(p.data())) {
      case 0x0001: mime = "audio/raw"; break;
      case 0x0002: mime = "audio/x-adpcm-ms", least = 50; break;
      case 0x0011: mime = "audio/x-adpcm-dvi-ima", least = 20; break;
      case 0x0050: mime = "audio/mpeg-L2"; break;
      case 0x0055: mime = "audio/mpeg", least = 30; break;
      case 0x0160:
      case 0x0161: mime = "audio/x-ms-wma", least = 28; break;
      default: return false;
    }
    if (p.size() < least) return false;
    if (mime == "audio/x-ms-wma") set_esds(p, f);
    else if (mime.starts_with("audio/x-adpcm")) set_esds({p[12], p[13], 0, 0}, f);  // nBlockAlign
  } else {
    return false;
  }
  if (mime == "audio/mpeg") stream.kind = MatroskaStream::Kind::kMp3;
  track.mime = mime;
  track.audio = true;
  f.set_string("mime", mime);
  const int32_t rate = to_int32(t.sample_rate), channels = to_int32(t.channels);
  f.set_int32("sample-rate", rate);
  f.set_int32("channel-count", channels);
  f.set_int32("bits-per-sample", to_int32(t.bit_depth));
  track.format_valid = rate > 0 && channels >= 0;
  stream.sample_rate = rate;
  return true;
}

// The EBML header (RFC 8794, 11.2): where it ends, 0 when it is broken.
uint64_t parse_ebml_header(ByteSource& source, bool& webm) {
  EbmlElement e;
  if (!read_ebml_element(source, 0, source.size(), e) || e.id != 0x1a45dfa3 || e.unknown || e.size > 4096) return 0;
  ByteVector body(size_t(e.size));
  if (source.read_at(e.body, body) != body.size()) return 0;
  EbmlChildren c(body);
  std::string type;
  while (c.next()) {
    if (c.id() == 0x4282) type = c.text();
    if (c.id() == 0x42f2 && c.number(4) > 4) return 0;  // EBMLMaxIDLength
    if (c.id() == 0x42f3 && c.number(8) > 8) return 0;  // EBMLMaxSizeLength
  }
  webm = type == "webm";
  return c.broken() || type.empty() ? 0 : e.end();
}

}  // namespace

bool open_matroska(ByteSource& source, Container& out, std::string* error) {
  bool webm = false;
  uint64_t at = parse_ebml_header(source, webm);
  if (at == 0) {
    *error = "en-tête EBML invalide";
    return false;
  }
  // What comes next may be broken: the file opens then, without a track.
  out.format.set_string("mime", webm ? "video/webm" : "video/x-matroska");
  auto segment = std::make_shared<MatroskaSegment>();
  EbmlElement e;
  const uint64_t size = source.size();
  while (read_ebml_element(source, at, size, e) && e.id != 0x18538067) {
    if (e.unknown || e.size > size - e.body) return true;
    at = e.end();
  }
  if (e.id != 0x18538067 || e.body > size || e.body == 0) return true;
  segment->body = e.body;
  segment->end = e.unknown || e.size > size - e.body ? size : e.end();

  // The Segment's children up to the first Cluster.
  const auto body_of = [&](const EbmlElement& x, ByteVector& bytes) {
    if (x.unknown || x.size > segment->end - x.body || x.size > kMostInMemory) return false;
    bytes.resize(size_t(x.size));
    return source.read_at(x.body, bytes) == bytes.size();
  };
  ByteVector tracks, bytes;
  std::optional<uint64_t> cues_at;
  bool has_info = false, has_tracks = false;
  double duration = -1;
  int others = 0;
  at = segment->body;
  while (at < segment->end) {
    if (!read_ebml_element(source, at, segment->end, e)) return true;
    if (e.id == 0x1f43b675) break;
    if (e.unknown || e.size > segment->end - e.body || ++others > 100000) return true;
    if (e.id == 0x1549a966 && !has_info) {
      if (!body_of(e, bytes)) return true;
      EbmlChildren c(bytes);
      while (c.next()) {
        if (c.id() == 0x2ad7b1) segment->ns_per_tick = c.number(1000000);
        else if (c.id() == 0x4489) duration = c.real(-1);
      }
      if (c.broken() || segment->ns_per_tick == 0) return true;
      has_info = true;
    } else if (e.id == 0x1654ae6b && !has_tracks) {
      if (!body_of(e, tracks)) return true;
      has_tracks = true;
    } else if (e.id == 0x114d9b74 && !segment->seek_head) {
      if (!body_of(e, bytes)) return true;
      segment->seek_head = true;
      EbmlChildren c(bytes);
      while (c.next()) {
        if (c.id() != 0x4dbb) continue;
        uint64_t id = 0, position = 0;
        EbmlChildren seek(c.body());
        while (seek.next()) {
          if (seek.id() == 0x53ab) id = seek.number();
          else if (seek.id() == 0x53ac) position = seek.number();
        }
        if (id == 0x1c53bb6b && !cues_at && position < segment->end - segment->body) cues_at = segment->body + position;
      }
    } else if (e.id == 0x1c53bb6b && !segment->has_cues) {
      segment->has_cues = body_of(e, bytes) && parse_cues(bytes, segment->cues);
    }
    at = e.end();
  }
  segment->first_cluster = at;
  if (!has_info || !has_tracks) return true;
  if (!segment->has_cues && cues_at && read_ebml_element(source, *cues_at, segment->end, e) && e.id == 0x1c53bb6b) {
    segment->has_cues = body_of(e, bytes) && parse_cues(bytes, segment->cues);
  }
  if (!segment->has_cues) segment->cues.clear();

  std::vector<TrackEntry> entries;
  EbmlChildren list(tracks);
  while (list.next()) {
    if (list.id() != 0xae) continue;
    if (entries.size() == kMostTracks || !parse_track(list.body(), entries.emplace_back())) return true;
    const TrackEntry& t = entries.back();
    if (t.type == 1) segment->video_tracks.push_back(t.number);
    if (t.type == 2 && t.codec == "A_OPUS") segment->seek_preroll_ns = int64_t(t.seek_preroll);
  }
  if (list.broken()) return true;

  // SegmentInfo::GetDuration, -1 without one; then (ns + 500) / 1000.
  int64_t duration_ns = -1;
  if (const double ns = duration * double(segment->ns_per_tick); duration >= 0) duration_ns = ns < 9.2e18 ? int64_t(ns) : INT64_MAX - 500;
  const int64_t duration_us = (duration_ns + 500) / 1000;
  for (const TrackEntry& t : entries) {
    auto stream = std::make_shared<MatroskaStream>();
    stream->segment = segment;
    stream->number = t.number;
    stream->video = t.type == 1;
    stream->header = t.stripped;
    stream->duration_us = duration_us;
    Track track;
    if (t.type == 1 ? !describe_video(source, t, *stream, track) : t.type != 2 || !describe_audio(t, *stream, track)) continue;
    Format& f = track.format;
    f.set_int32("track-id", int32_t(out.tracks.size() + 1));  // NuMediaExtractor::getTrackFormat: index + 1
    f.set_int64("durationUs", duration_us);
    if (t.language) f.set_string("language", t.language->substr(0, 3));
    if (t.key) f.set_buffer("crypto-key", *t.key);
    track.matroska = std::move(stream);
    out.tracks.push_back(std::move(track));
  }
  return true;
}

}  // namespace aa::bridge::media
