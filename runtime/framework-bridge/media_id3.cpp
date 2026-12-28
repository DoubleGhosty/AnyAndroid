// ID3 tags (media_id3.h).
#include "framework-bridge/media_id3.h"

#include <algorithm>
#include <cstring>
#include <string_view>

namespace aa::bridge::media {

namespace {

uint32_t be16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }
uint32_t be24(const uint8_t* p) { return uint32_t(p[0]) << 16 | be16(p + 1); }
uint32_t be32(const uint8_t* p) { return be16(p) << 16 | be16(p + 2); }

// Exactly out.size() bytes at `offset`.
bool read_exactly(ByteSource& source, uint64_t offset, std::span<uint8_t> out) {
  return source.read_at(offset, out) == out.size();
}

bool syncsafe(const uint8_t* p, size_t& value) {
  value = 0;
  for (int i = 0; i < 4; ++i) {
    if (p[i] & 0x80) return false;
    value = value << 7 | p[i];
  }
  return true;
}

// Without the zero put after each 0xff.
std::vector<uint8_t> synchronized(std::span<const uint8_t> bytes) {
  std::vector<uint8_t> out;
  out.reserve(bytes.size());
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (i == 0 || bytes[i - 1] != 0xff || bytes[i] != 0) out.push_back(bytes[i]);
  }
  return out;
}

// String8's c_str of `bytes`: up to the first zero.
std::string c_string(std::span<const uint8_t> bytes) {
  return std::string(bytes.begin(), std::find(bytes.begin(), bytes.end(), uint8_t(0)));
}

void append_utf8(std::string& out, uint32_t c) {
  if (c < 0x80) {
    out += char(c);
  } else if (c < 0x800) {
    out += char(0xc0 | c >> 6);
    out += char(0x80 | (c & 0x3f));
  } else if (c < 0x10000) {
    out += char(0xe0 | c >> 12);
    out += char(0x80 | (c >> 6 & 0x3f));
    out += char(0x80 | (c & 0x3f));
  } else {
    out += char(0xf0 | c >> 18);
    out += char(0x80 | (c >> 12 & 0x3f));
    out += char(0x80 | (c >> 6 & 0x3f));
    out += char(0x80 | (c & 0x3f));
  }
}

// String8(char16_t*, length), then its c_str.
std::string utf8(std::span<const char16_t> units) {
  std::string out;
  for (size_t i = 0; i < units.size() && units[i] != 0; ++i) {
    uint32_t c = units[i];
    if ((c & 0xfc00) == 0xd800 && i + 1 < units.size() && (units[i + 1] & 0xfc00) == 0xdc00) {
      c = 0x10000 + ((c & 0x3ff) << 10) + (units[++i] & 0x3ff);
    }
    append_utf8(out, c);
  }
  return out;
}

// StringSize: with its terminator; more than `text` holds when it has none.
size_t string_size(std::span<const uint8_t> text, uint8_t encoding) {
  if (encoding == 0 || encoding == 3) {
    return size_t(std::find(text.begin(), text.end(), uint8_t(0)) - text.begin()) + 1;
  }
  size_t n = 0;
  while (n + 1 < text.size() && (text[n] != 0 || text[n + 1] != 0)) n += 2;
  return n + 2;
}

}  // namespace

bool Id3::parse(ByteSource& source, bool ignore_v1) {
  if (parse_v2(source)) return true;
  return !ignore_v1 && parse_v1(source);
}

bool Id3::parse_v2(ByteSource& source) {
  uint8_t h[10];
  if (!read_exactly(source, 0, h) || std::memcmp(h, "ID3", 3) != 0 || h[3] == 0xff || h[4] == 0xff) return false;
  const int version = h[3];
  const uint8_t flags = h[5];
  // Flags of an unknown meaning, or version 2's compression.
  if (version < 2 || version > 4 || (flags & (version == 2 ? 0x7f : version == 3 ? 0x1f : 0x0f))) return false;
  size_t size = 0;
  constexpr size_t kMaxMetadataSize = 3 * 1024 * 1024;
  if (!syncsafe(h + 6, size) || size > kMaxMetadataSize) return false;
  data_.resize(size);
  if (!read_exactly(source, sizeof h, data_)) return false;
  const bool unsynchronized = flags & 0x80;
  if (unsynchronized && version != 4) data_ = synchronized(data_);

  if (version == 3 && (flags & 0x40)) {
    if (data_.size() < 4) return false;
    const uint64_t extended = uint64_t(be32(data_.data())) + 4;
    if (extended > data_.size()) return false;
    first_ = size_t(extended);
    if (extended >= 10) {
      const uint32_t padding = be32(&data_[6]);
      if (padding > data_.size() - first_) return false;
      data_.resize(data_.size() - padding);
    }
  } else if (version == 4 && (flags & 0x40)) {
    size_t extended = 0;
    if (data_.size() < 4 || !syncsafe(data_.data(), extended) || extended < 6 || extended > data_.size()) return false;
    first_ = extended;
  }
  if (version == 4) {
    std::vector<uint8_t> clean;
    if (!clean_frames(false, unsynchronized, clean) && !clean_frames(true, unsynchronized, clean)) return false;
    data_ = std::move(clean);
  }
  version_ = version;
  return true;
}

bool Id3::parse_v1(ByteSource& source) {
  constexpr size_t kTagSize = 128;
  if (source.size() < kTagSize) return false;
  data_.resize(kTagSize);
  if (!read_exactly(source, source.size() - kTagSize, data_) || std::memcmp(data_.data(), "TAG", 3) != 0) return false;
  version_ = 1;
  track_ = data_[kTagSize - 3] == 0;
  first_ = 3;
  return true;
}

// removeUnsynchronizationV2_4: the frames without their data length and their unsynchronization.
// `plain_sizes`: written by an iTunes that did not make them syncsafe.
bool Id3::clean_frames(bool plain_sizes, bool unsynchronized, std::vector<uint8_t>& out) const {
  out.assign(data_.begin(), data_.begin() + long(first_));
  size_t at = first_;
  while (data_.size() - at >= 10) {
    const uint8_t* frame = &data_[at];
    if (be32(frame) == 0) break;
    size_t size = be32(frame + 4);
    if (!plain_sizes && !syncsafe(frame + 4, size)) return false;
    if (size > data_.size() - at - 10) return false;
    at += 10 + size;
    std::span<const uint8_t> body(frame + 10, size);
    const uint32_t old_flags = be16(frame + 8);
    uint32_t flags = old_flags;
    if (flags & 1) {
      if (body.size() < 4) return false;
      body = body.subspan(4);
      flags &= ~1u;
    }
    std::vector<uint8_t> bytes(body.begin(), body.end());
    if (unsynchronized || (flags & 2)) bytes = synchronized(body);
    flags &= ~2u;
    const size_t header = out.size();
    out.insert(out.end(), frame, frame + 10);
    if (flags != old_flags || plain_sizes) {
      for (int i = 0; i < 4; ++i) out[header + 4 + size_t(i)] = uint8_t(bytes.size() >> (7 * (3 - i)) & 0x7f);
      out[header + 8] = uint8_t(flags >> 8);
      out[header + 9] = uint8_t(flags);
    }
    out.insert(out.end(), bytes.begin(), bytes.end());
  }
  out.insert(out.end(), data_.begin() + long(at), data_.end());
  return true;
}

bool Id3::next(size_t& at, Frame& frame) const {
  if (version_ == 1) {
    // The fields of version 1 under the names version 2.2 has for them.
    struct Field {
      size_t offset, size;
      const char* id;
    };
    const Field fields[] = {{3, 30, "TT2"},  {33, 30, "TP1"}, {63, 30, "TAL"}, {93, 4, "TYE"},
                            {97, track_ ? size_t(29) : size_t(30), "COM"}, {126, 1, "TRK"}, {127, 1, "TCO"}};
    for (const Field& f : fields) {
      if (f.offset != at) continue;
      frame = Frame{f.id, std::span<const uint8_t>(&data_[at], f.size), at};
      at += f.size;
      return true;
    }
    return false;
  }
  const size_t header = version_ == 2 ? 6 : 10;
  while (at + header <= data_.size()) {
    const uint8_t* p = &data_[at];
    if (std::all_of(p, p + id_size(), [](uint8_t c) { return c == 0; })) return false;
    size_t size = 0;
    if (version_ == 2) size = be24(p + 3);
    else if (version_ == 3) size = be32(p + 4);
    else if (!syncsafe(p + 4, size)) return false;
    if (size == 0 || size > data_.size() - at - header) return false;
    at += header + size;
    // Compressed or encrypted.
    if (version_ > 2 && (be16(p + 8) & (version_ == 4 ? 0x000c : 0x00c0))) continue;
    frame = Frame{reinterpret_cast<const char*>(p), std::span<const uint8_t>(p + header, size), 0};
    return true;
  }
  return false;
}

bool Id3::find(const char* id, Frame& frame) const {
  if (std::strlen(id) != id_size()) return false;
  for (size_t at = first_; next(at, frame);) {
    if (std::memcmp(frame.id, id, id_size()) == 0) return true;
  }
  return false;
}

std::optional<std::string> Id3::comment(const char* description) const {
  if (version_ < 2) return std::nullopt;
  Frame frame;
  for (size_t at = first_; next(at, frame);) {
    if (std::memcmp(frame.id, version_ == 2 ? "COM" : "COMM", id_size()) != 0) continue;
    // The encoding, the language, the description, a zero, the value.
    const auto body = frame.body;
    if ((body[0] != 0 && body[0] != 3) || body.size() < 6) continue;
    const auto text = body.subspan(4);
    const auto zero = std::find(text.begin(), text.end(), uint8_t(0));
    if (zero == text.end() || std::string(text.begin(), zero) != description) continue;
    return std::string(zero + 1, std::find(zero + 1, text.end(), uint8_t(0)));
  }
  return std::nullopt;
}

std::optional<std::string> Id3::text(const char* id) const {
  Frame frame;
  if (!find(id, frame)) return std::nullopt;
  if (version_ == 1) {
    return frame.offset >= 126 ? std::to_string(frame.body[0]) : c_string(frame.body);  // the track, the genre
  }
  const auto body = frame.body.subspan(1);
  const uint8_t encoding = frame.body[0];
  if (encoding == 0 || encoding == 3) return c_string(body);
  if (encoding != 1 && encoding != 2) return std::string();
  // UTF-16: big endian, or as its byte order mark says; little endian without one.
  bool big = encoding == 2;
  size_t at = 0;
  if (encoding == 1 && body.size() >= 2) {
    const uint32_t mark = be16(body.data());
    if (mark == 0xfeff || mark == 0xfffe) {
      big = mark == 0xfeff;
      at = 2;
    }
  }
  std::vector<char16_t> units;
  for (; at + 1 < body.size(); at += 2) units.push_back(char16_t(big ? be16(&body[at]) : uint32_t(body[at + 1]) << 8 | body[at]));
  // "collapse to 8 bit, then let the media scanner client figure out the real encoding"
  if (encoding == 1 && std::all_of(units.begin(), units.end(), [](char16_t c) { return c <= 0xff; })) {
    return c_string(std::vector<uint8_t>(units.begin(), units.end()));
  }
  return utf8(units);
}

std::span<const uint8_t> Id3::album_art() const {
  Frame frame;
  if (!find(version_ >= 3 ? "APIC" : "PIC", frame)) return {};
  const auto data = frame.body;
  const uint8_t encoding = data[0];
  size_t at = 0;
  if (version_ >= 3) {
    // The type, always in 8 bits, what the picture shows, its description.
    const size_t type = string_size(data.subspan(1), 0);
    if (type > data.size() - 1) return {};
    at = 1 + type + 1;
    if (at >= data.size()) return {};
    at += string_size(data.subspan(at), encoding);
    if (at >= data.size()) return {};
  } else {
    if (data.size() <= 5) return {};
    const std::string_view type(reinterpret_cast<const char*>(&data[1]), 3);
    if (type != "PNG" && type != "JPG" && type != "-->") return {};
    const size_t description = string_size(data.subspan(5), encoding);
    if (description > data.size() - 5) return {};
    at = 5 + description;
  }
  return data.subspan(at);
}

void add_id3_metadata(const Id3& tags, Format& metadata, bool keep) {
  static constexpr struct {
    const char* key;
    const char* first;
    const char* second;
  } kMap[] = {
      {"album", "TALB", "TAL"},       {"artist", "TPE1", "TP1"},     {"albumartist", "TPE2", "TP2"}, {"composer", "TCOM", "TCM"},
      {"genre", "TCON", "TCO"},       {"title", "TIT2", "TT2"},      {"year", "TYE", "TYER"},        {"author", "TXT", "TEXT"},
      {"cdtracknum", "TRK", "TRCK"}, {"discnum", "TPA", "TPOS"},    {"compilation", "TCP", "TCMP"},
  };
  for (const auto& m : kMap) {
    if (keep && metadata.find(m.key)) continue;
    auto text = tags.text(m.first);
    if (!text) text = tags.text(m.second);
    if (text) metadata.set_string(m.key, std::move(*text));
  }
  const auto art = tags.album_art();
  if (art.data()) metadata.set_buffer("albumart", std::vector<uint8_t>(art.begin(), art.end()));
}

}  // namespace aa::bridge::media
