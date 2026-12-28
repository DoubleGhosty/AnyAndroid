// The metadata of MP4 files (media_mp4_tags.h).
#include "framework-bridge/media_mp4_tags.h"

#include <algorithm>
#include <bit>
#include <climits>
#include <cstddef>
#include <cstdio>
#include <string_view>

#include "framework-bridge/media_id3.h"

namespace aa::bridge::media {

namespace {

constexpr uint32_t fourcc(const char (&s)[5]) {
  return uint32_t(uint8_t(s[0])) << 24 | uint32_t(uint8_t(s[1])) << 16 | uint32_t(uint8_t(s[2])) << 8 | uint8_t(s[3]);
}

uint32_t be16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }
uint32_t be32(const uint8_t* p) { return be16(p) << 16 | be16(p + 2); }

std::string c_string(std::span<const uint8_t> bytes) {
  return std::string(bytes.begin(), std::find(bytes.begin(), bytes.end(), uint8_t(0)));
}

const char* itunes_key(uint32_t tag) {
  switch (tag) {
    case fourcc("\251alb"): return "album";
    case fourcc("\251ART"): return "artist";
    case fourcc("aART"): return "albumartist";
    case fourcc("\251day"): return "year";
    case fourcc("\251nam"): return "title";
    case fourcc("\251wrt"): return "composer";  // "various open source taggers agree"
    case fourcc("gnre"):
    case fourcc("\251gen"): return "genre";
    default: return nullptr;
  }
}

// String8 of UTF-16 text, up to its first zero.
std::string utf16_text(std::span<const uint8_t> bytes, bool big) {
  std::string out;
  const auto unit = [&](size_t at) { return big ? be16(&bytes[at]) : uint32_t(bytes[at + 1]) << 8 | bytes[at]; };
  for (size_t at = 0; at + 1 < bytes.size(); at += 2) {
    uint32_t c = unit(at);
    if (c == 0) break;
    if ((c & 0xfc00) == 0xd800 && at + 3 < bytes.size() && (unit(at + 2) & 0xfc00) == 0xdc00) {
      at += 2;
      c = 0x10000 + ((c & 0x3ff) << 10) + (unit(at) & 0x3ff);
    }
    if (c < 0x80) {
      out += char(c);
      continue;
    }
    const int more = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
    out += char((more == 1 ? 0xc0 : more == 2 ? 0xe0 : 0xf0) | c >> (6 * more));
    for (int i = more - 1; i >= 0; --i) out += char(0x80 | (c >> (6 * i) & 0x3f));
  }
  return out;
}

bool same_ignoring_case(std::string_view a, std::string_view b) {
  const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](char x, char y) { return lower(x) == lower(y); });
}

}  // namespace

bool Mp4Tags::itunes(uint32_t tag, std::span<const uint8_t> data) {
  if (data.empty()) return true;
  if (data.size() < 4) return false;
  const uint32_t flags = be32(data.data());
  const auto pair = [&] { return std::to_string(be16(&data[10])) + "/" + std::to_string(be16(&data[12])); };
  if (tag == fourcc("cpil")) {
    if (data.size() == 9 && flags == 21) metadata_.set_string("compilation", std::to_string(data.back()));
  } else if (tag == fourcc("trkn")) {
    if (data.size() == 16 && flags == 0) metadata_.set_string("cdtracknum", pair());
  } else if (tag == fourcc("disk")) {
    if ((data.size() == 14 || data.size() == 16) && flags == 0) metadata_.set_string("discnum", pair());
  }
  const char* key = itunes_key(tag);
  if (!key || data.size() < 8 || metadata_.find(key)) return true;
  if (std::string_view(key) == "genre") {
    // "iTunes genre codes are the standard id3 codes, except they start at 1 instead of 0"; 255: unknown.
    if (flags == 0) metadata_.set_string(key, std::to_string(data.back() == 0 ? 255 : data.back() - 1));
    if (flags != 1) return true;
  }
  metadata_.set_string(key, c_string(data.subspan(8)));
  return true;
}

bool Mp4Tags::cover(std::span<const uint8_t> body) {
  constexpr size_t kHeader = 16;
  if (body.size() <= kHeader) return false;
  metadata_.set_buffer("albumart", std::vector<uint8_t>(body.begin() + kHeader, body.end()));
  return true;
}

bool Mp4Tags::third_generation(uint32_t tag, std::span<const uint8_t> body) {
  if (body.size() < 4) return false;
  const char* key = nullptr;
  switch (tag) {
    case fourcc("titl"): key = "title"; break;
    case fourcc("perf"): key = "artist"; break;
    case fourcc("auth"): key = "writer"; break;  // which MediaMetadataRetriever does not look at ("lyricist" is its own)
    case fourcc("gnre"): key = "genre"; break;
    case fourcc("albm"):
      if (body.back() != 0) metadata_.set_string("cdtracknum", std::to_string(body.back()));
      key = "album";
      break;
    case fourcc("yrrc"): {
      if (body.size() < 6) return false;
      const uint32_t year = be16(&body[4]);
      if (year < 10000) metadata_.set_string("year", std::to_string(year));
      return true;
    }
    default: return true;
  }
  if (body.size() < 6) return false;
  // Version, flags, language, then UTF-8, or UTF-16 behind a byte order mark, up to its two last bytes.
  const auto text = body.subspan(6);
  if (text.size() >= 4 && (be16(text.data()) == 0xfeff || be16(text.data()) == 0xfffe)) {
    const size_t units = text.size() / 2 - 1;
    metadata_.set_string(key, utf16_text(text.subspan(2, (units - 1) * 2), be16(text.data()) == 0xfeff));
  } else {
    metadata_.set_string(key, c_string(text));
  }
  return true;
}

bool Mp4Tags::location(std::span<const uint8_t> body) {
  if (body.size() < 8) return false;
  // The size of the text, its language, the text: "+0+0/" at the least, whose slash some devices leave out.
  const size_t size = be16(body.data());
  if (size < 4 || size > body.size() - 4) return false;
  std::string text = c_string(body.subspan(4, size));
  if (text.size() < 4) return false;
  if (text.back() != '/') text += '/';
  metadata_.set_string("location", std::move(text));
  return true;
}

bool Mp4Tags::id32(std::span<const uint8_t> body) {
  if (body.size() < 6) return false;
  MemorySource source(std::vector<uint8_t>(body.begin() + 6, body.end()));
  if (Id3 tags; tags.parse(source, true)) add_id3_metadata(tags, metadata_, true);
  return true;
}

// convertTimeToDate: "%Y%m%dT%H%M%S.000Z", of gmtime.
void Mp4Tags::date(uint64_t created) {
  constexpr int64_t k1970 = ((66 * 365 + 17) * 24) * int64_t(3600);
  const int64_t since_1904 = int64_t(created);
  if (since_1904 < INT64_MIN + k1970) return;
  const int64_t seconds = since_1904 - k1970;
  int64_t days = seconds / 86400, left = seconds % 86400;
  if (left < 0) {
    left += 86400;
    --days;
  }
  // The civil date of a day of the proleptic Gregorian calendar, in years that start in March.
  days += 719468;
  const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
  const int64_t day_of_era = days - era * 146097;
  const int64_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
  const int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
  const int64_t shifted = (5 * day_of_year + 2) / 153;
  const int64_t day = day_of_year - (153 * shifted + 2) / 5 + 1, month = shifted < 10 ? shifted + 3 : shifted - 9;
  const int64_t year = year_of_era + era * 400 + (month <= 2 ? 1 : 0);
  if (year - 1900 > INT_MAX || year - 1900 < INT_MIN) return;  // gmtime's EOVERFLOW
  char text[128];
  std::snprintf(text, sizeof text, "%04lld%02d%02dT%02d%02d%02d.000Z", static_cast<long long>(year), int(month), int(day),
                int(left / 3600), int(left / 60 % 60), int(left % 60));
  metadata_.set_string("date", text);
}

bool Mp4Tags::keys(std::span<const uint8_t> body) {
  if (body.size() < 8) return false;
  keys_.clear();  // "'keys' atom seen again, discarding existing entries"
  const uint32_t count = be32(&body[4]);
  size_t at = 8;
  for (uint32_t i = 0; i < count; ++i) {
    if (body.size() - at < 8) return false;
    const size_t size = be32(&body[at]);
    if (size < 8 || size > body.size() - at || be32(&body[at + 4]) != fourcc("mdta")) return false;
    keys_.push_back(c_string(body.subspan(at + 8, size - 8)));
    at += size;
  }
  return true;
}

bool Mp4Tags::key_value(uint32_t id, std::span<const uint8_t> body) {
  if (id == 0 || id > keys_.size() || body.size() <= 16) return false;
  const size_t size = be32(body.data());
  if (size > body.size() || size <= 16 || be32(&body[4]) != fourcc("data")) return false;
  const uint32_t type = be32(&body[8]);
  if ((type & 0xff000000) != 0) return false;  // "not well-known type"
  constexpr uint32_t kFloat32 = 23;
  if (type == kFloat32 && size - 16 >= 4 && same_ignoring_case(keys_[id - 1], "com.android.capture.fps")) {
    // A Format has no float: the text MediaMetadataRetriever gives, the only one to look at it.
    char text[64];
    std::snprintf(text, sizeof text, "%f", double(std::bit_cast<float>(be32(&body[16]))));
    metadata_.set_string("capture-rate", text);
  }
  return true;
}

}  // namespace aa::bridge::media
