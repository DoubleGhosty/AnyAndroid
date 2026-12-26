// Vorbis headers (media_vorbis.h).
#include "framework-bridge/media_vorbis.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

extern "C" {
#include <codec_internal.h>
#include <ivorbiscodec.h>

int _vorbis_unpack_books(vorbis_info* vi, oggpack_buffer* opb);
int _vorbis_unpack_info(vorbis_info* vi, oggpack_buffer* opb);
long vorbis_packet_blocksize(vorbis_info* vi, ogg_packet* op);
}

namespace aa::bridge::media {

namespace {

// A packet as Tremolo reads it: one buffer that is nobody's.
struct PacketReader {
  explicit PacketReader(std::span<const uint8_t> bytes) {
    buffer.data = const_cast<uint8_t*>(bytes.data());  // only read
    buffer.size = long(bytes.size());
    buffer.refcount = 1;
    reference.buffer = &buffer;
    reference.length = long(bytes.size());
  }
  PacketReader(const PacketReader&) = delete;
  PacketReader& operator=(const PacketReader&) = delete;

  ogg_buffer buffer{};
  ogg_reference reference{};
};

int bits_of(uint32_t v) {
  int n = 0;
  for (; v; v >>= 1) ++n;
  return n;
}

// The bits of a header, lowest first; reading past the end is remembered.
class Bits {
 public:
  explicit Bits(std::span<const uint8_t> bytes) : bytes_(bytes) {}
  uint32_t read(int n) {
    if (at_ + uint64_t(n) > uint64_t(bytes_.size()) * 8) {
      ended_ = true;
      return 0;
    }
    uint32_t v = 0;
    for (int i = 0; i < n; ++i, ++at_) v |= uint32_t(bytes_[size_t(at_ / 8)] >> (at_ % 8) & 1) << i;
    return v;
  }
  void skip(uint64_t n) {
    if (n > uint64_t(bytes_.size()) * 8 - at_) ended_ = true;
    else at_ += n;
  }
  bool ended() const { return ended_; }

 private:
  std::span<const uint8_t> bytes_;
  uint64_t at_ = 0;
  bool ended_ = false;
};

// _book_maptype1_quantvals: the greatest n with n^dim <= entries.
uint32_t lattice_values(uint32_t entries, uint32_t dim) {
  const auto fits = [&](uint32_t n) {
    uint64_t power = 1;
    for (uint32_t i = 0; i < dim && power <= entries; ++i) power *= n;
    return power <= entries;
  };
  if (dim == 1) return entries;
  if (bits_of(entries) <= int(std::min<uint32_t>(dim, 32))) return 1;  // 2^dim is more
  uint32_t n = 1;
  while (fits(n + 1)) ++n;
  return n;
}

// Walks the codebooks as vorbis_book_unpack reads them, allocating nothing: false when they run
// past the end, where it fails too, or hold more entries than any encoder's.
bool books_are_reasonable(std::span<const uint8_t> body) {
  constexpr uint64_t kMostEntries = 1 << 20;
  Bits bits(body);
  uint64_t total = 0;
  for (uint32_t books = bits.read(8) + 1; books > 0; --books) {
    if (bits.read(24) != 0x564342) return false;
    const uint32_t dim = bits.read(16), entries = bits.read(24);
    if (bits.ended() || dim == 0 || entries == 0 || bits_of(dim) + bits_of(entries) > 24) return false;
    total += entries;
    if (total > kMostEntries) return false;
    uint32_t used = entries;
    if (bits.read(1) == 0) {
      if (bits.read(1)) {  // some entries have no codeword
        used = 0;
        for (uint32_t i = 0; i < entries && !bits.ended(); ++i) {
          if (!bits.read(1)) continue;
          bits.skip(5);
          ++used;
        }
      } else {
        bits.skip(uint64_t(entries) * 5);
      }
    } else {
      uint32_t length = bits.read(5) + 1;
      for (uint32_t i = 0; i < entries; ++length) {
        const uint32_t n = bits.read(bits_of(entries - i));
        if (bits.ended() || length > 32) return false;
        i += std::min(n, entries - i);
      }
    }
    const uint32_t mapping = bits.read(4);
    if (mapping > 2) return false;
    if (mapping > 0) {
      bits.skip(64);
      const uint32_t value_bits = bits.read(4) + 1;
      bits.skip(1);
      if (mapping == 1) {
        bits.skip(uint64_t(lattice_values(entries, dim)) * value_bits);
      } else if (entries > 1 || (value_bits * dim + 8) / 8 > 4) {
        bits.skip(uint64_t(used) * dim * value_bits);
      }
    }
    if (bits.ended()) return false;
  }
  return true;
}

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint32_t le32(const uint8_t* p) { return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]; }

// decodeBase64 (media/module/foundation/base64.cpp).
std::optional<std::vector<uint8_t>> decode_base64(std::string_view s) {
  const size_t n = s.size();
  if (n % 4 != 0) return std::nullopt;
  size_t padding = 0;
  while (padding < 3 && padding < n && s[n - 1 - padding] == '=') ++padding;
  std::vector<uint8_t> out;
  out.reserve(n / 4 * 3);
  uint32_t accum = 0;
  for (size_t i = 0; i < n; ++i) {
    const char c = s[i];
    uint32_t value = 0;
    if (c >= 'A' && c <= 'Z') value = uint32_t(c - 'A');
    else if (c >= 'a' && c <= 'z') value = uint32_t(26 + c - 'a');
    else if (c >= '0' && c <= '9') value = uint32_t(52 + c - '0');
    else if (c == '+' || c == '-') value = 62;
    else if (c == '/' || c == '_') value = 63;
    else if (c != '=' || i < n - padding) return std::nullopt;
    accum = accum << 6 | value;
    if ((i + 1) % 4 == 0) {
      out.insert(out.end(), {uint8_t(accum >> 16), uint8_t(accum >> 8), uint8_t(accum)});
      accum = 0;
    }
  }
  out.resize(out.size() - padding);
  return out;
}

// extractAlbumArt: the front cover of a FLAC picture block in base64.
void add_album_art(Format& metadata, std::string_view base64) {
  const auto picture = decode_base64(base64);
  if (!picture || picture->size() < 32 || be32(picture->data()) != 3) return;
  const uint8_t* p = picture->data();
  size_t left = picture->size() - 32;
  const uint32_t type = be32(p + 4);
  if (type > 127 || left < type) return;
  left -= type;
  if (std::string(reinterpret_cast<const char*>(p + 8), type).c_str() == std::string("-->")) return;  // a link
  const uint32_t description = be32(p + 8 + type);
  if (left < description) return;
  left -= description;
  const uint8_t* size = p + 8 + type + 4 + description + 16;
  if (left < be32(size)) return;
  metadata.set_buffer("albumart", std::vector<uint8_t>(size + 4, size + 4 + be32(size)));
}

bool same_ignoring_case(std::string_view a, std::string_view b) {
  const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](char x, char y) { return lower(x) == lower(y); });
}

}  // namespace

VorbisInfo::VorbisInfo() : info_(std::make_unique<vorbis_info>()) { vorbis_info_init(info_.get()); }
VorbisInfo::~VorbisInfo() { vorbis_info_clear(info_.get()); }

bool VorbisInfo::unpack_info(std::span<const uint8_t> body) {
  // Anew: a header before this one leaves nothing behind.
  vorbis_info_clear(info_.get());
  vorbis_info_init(info_.get());
  PacketReader packet(body);
  oggpack_buffer bits;
  oggpack_readinit(&bits, &packet.reference);
  return _vorbis_unpack_info(info_.get(), &bits) == 0;
}

bool VorbisInfo::unpack_books(std::span<const uint8_t> body) {
  if (!books_are_reasonable(body)) return false;
  PacketReader packet(body);
  oggpack_buffer bits;
  oggpack_readinit(&bits, &packet.reference);
  return _vorbis_unpack_books(info_.get(), &bits) == 0;
}

// Tremolo keeps them in longs, of 32 bits on Windows: Android's are the same bits without a sign.
uint32_t VorbisInfo::sample_rate() const { return uint32_t(info_->rate); }
int32_t VorbisInfo::channels() const { return info_->channels; }
uint32_t VorbisInfo::nominal_bitrate() const { return uint32_t(info_->bitrate_nominal); }

uint64_t VorbisInfo::approximate_bitrate() const {
  if (info_->bitrate_nominal != 0) return nominal_bitrate();
  return (uint64_t(uint32_t(info_->bitrate_lower)) + uint32_t(info_->bitrate_upper)) / 2;
}

int32_t VorbisInfo::packet_block_size(std::span<const uint8_t> packet) const {
  PacketReader reader(packet);
  ogg_packet op{};
  op.packet = &reader.reference;
  op.bytes = reader.reference.length;
  return int32_t(vorbis_packet_blocksize(info_.get(), &op));
}

bool is_vorbis_header(std::span<const uint8_t> packet, uint8_t type) {
  return packet.size() >= 7 && packet[0] == type && std::memcmp(packet.data() + 1, "vorbis", 6) == 0;
}

// _vorbis_unpack_comment, but for its allocations: it takes the sizes as they are and reads zeros
// past the end, where the framing bit then fails it. verifyOpusComments checks them, as here.
bool parse_vorbis_comments(std::span<const uint8_t> body, bool framing, const std::function<void(const std::string&)>& each) {
  size_t at = 0;
  const auto number = [&](uint32_t& v) {
    if (body.size() - at < 4) return false;
    v = le32(body.data() + at);
    at += 4;
    return true;
  };
  uint32_t vendor = 0, count = 0;
  if (!number(vendor) || vendor > body.size() - at) return false;
  at += vendor;
  if (!number(count) || count > (body.size() - at) / 4) return false;
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t size = 0;
    if (!number(size) || size > body.size() - at) return false;
    each(std::string(reinterpret_cast<const char*>(body.data() + at), size));
    at += size;
  }
  return !framing || (at < body.size() && (body[at] & 1));
}

void add_vorbis_comment(Format& metadata, const std::string& comment) {
  static constexpr std::pair<std::string_view, const char*> kTags[] = {
      {"TITLE", "title"},
      {"ARTIST", "artist"},
      {"ALBUMARTIST", "albumartist"},
      {"ALBUM ARTIST", "albumartist"},
      {"COMPILATION", "compilation"},
      {"ALBUM", "album"},
      {"COMPOSER", "composer"},
      {"GENRE", "genre"},
      {"AUTHOR", "author"},
      {"TRACKNUMBER", "cdtracknum"},
      {"DISCNUMBER", "discnum"},
      {"DATE", "date"},
      {"YEAR", "year"},
      {"LYRICIST", "lyricist"},
      {"METADATA_BLOCK_PICTURE", "albumart"},
      {"ANDROID_LOOP", "loop"},
      {"ANDROID_HAPTIC", "haptic-channel-count"},
  };
  const std::string_view whole(comment.c_str());  // a C string there: it ends at the first zero
  const size_t equals = whole.find('=');
  if (equals == std::string_view::npos) return;
  const std::string value(whole.substr(equals + 1));
  for (const auto& [tag, key] : kTags) {
    if (!same_ignoring_case(whole.substr(0, equals), tag)) continue;
    const std::string_view name = key;
    if (name == "albumart") {
      add_album_art(metadata, value);
    } else if (name == "loop") {
      if (same_ignoring_case(value, "true")) metadata.set_int32(key, 1);
    } else if (name == "haptic-channel-count") {
      errno = 0;
      const long long n = std::strtoll(value.c_str(), nullptr, 10);
      if (errno == 0) metadata.set_int32(key, int32_t(n));
    } else {
      metadata.set_string(key, value);
    }
  }
}

}  // namespace aa::bridge::media
