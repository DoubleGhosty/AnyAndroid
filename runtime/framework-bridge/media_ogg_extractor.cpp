// OggExtractor (media_ogg.h).
#include "framework-bridge/media_ogg.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace aa::bridge::media {

namespace {

constexpr int64_t kPageHeader = 27;
constexpr int64_t kEnd = 0, kBroken = -1;  // read_page's
constexpr int64_t kOpusRate = 48000, kOpusPreRollUs = 80000;
constexpr size_t kLargestPacket = 16 * 1024 * 1024;

uint64_t le(const uint8_t* p, int bytes) {
  uint64_t v = 0;
  for (int i = bytes - 1; i >= 0; --i) v = v << 8 | p[i];
  return v;
}

std::vector<uint8_t> le64_bytes(int64_t v) {
  std::vector<uint8_t> out;
  for (int i = 0; i < 8; ++i) out.push_back(uint8_t(uint64_t(v) >> (8 * i)));
  return out;
}

// readPage: the size of the page at `offset`, kEnd at the end of the source, or kBroken. What it
// read before failing stays, as there (the flags decide how the stream ends).
int64_t read_page(ByteSource& source, int64_t offset, OggPage& page) {
  uint8_t header[kPageHeader];
  const size_t n = source.read_at(uint64_t(offset), header);
  if (n < sizeof header) return n == 0 ? kEnd : kBroken;
  if (std::memcmp(header, "OggS", 4) != 0 || header[4] != 0) return kBroken;
  page.flags = header[5];
  if (page.flags & ~7) return kBroken;
  page.granule = le(header + 6, 8);
  page.number = uint32_t(le(header + 18, 4));
  page.segments = header[26];
  if (source.read_at(uint64_t(offset) + sizeof header, std::span(page.lace).first(page.segments)) < page.segments) return kBroken;
  int64_t size = kPageHeader + page.segments;
  for (size_t i = 0; i < page.segments; ++i) size += page.lace[i];
  return size;
}

// findNextPage: the first "OggS" from `start` on, or -1.
int64_t find_next_page(ByteSource& source, int64_t start) {
  uint8_t block[2048];
  for (int64_t at = start;;) {
    const size_t n = source.read_at(uint64_t(at), block);
    if (n < 4) return -1;
    for (size_t i = 0; i + 3 < n; ++i) {
      if (block[i] == 'O' && std::memcmp(block + i, "OggS", 4) == 0) return at + int64_t(i);
    }
    at += int64_t(n) - 3;
  }
}

// findPrevGranulePosition: that of the page which ends at `page` (the last one, for the size of the
// source). `granule` keeps the last one read when it fails, as there.
bool find_previous_granule(ByteSource& source, int64_t page, uint64_t& granule) {
  granule = 0;
  if (page == 0) return false;
  int64_t previous = page, first_after = page + 3;
  while (previous == page) {
    uint8_t block[2048];
    const int64_t desired = std::min<int64_t>(first_after, sizeof block), from = first_after - desired;
    const size_t n = source.read_at(uint64_t(from), std::span(block).first(size_t(desired)));
    if (n < 4) break;
    // memrchr over the block's first n - 4 bytes.
    for (int64_t i = int64_t(n) - 5; i >= 0; --i) {
      if (block[i] == 'O' && std::memcmp(block + i, "OggS", 4) == 0) {
        previous = from + i;
        break;
      }
    }
    if (from == 0) break;
    first_after = from + 3;
  }
  if (previous == page) return false;
  uint8_t flags = 0;
  for (;;) {
    OggPage p;
    const int64_t n = read_page(source, previous, p);
    if (n <= 0) return flags & 4;
    flags = p.flags;
    previous += n;
    granule = p.granule;
    if (previous == page) return true;
  }
}

// getNumSamplesInPacket: by the packet's first byte (RFC 6716, 3.1).
uint32_t opus_samples(const std::vector<uint8_t>& packet) {
  if (packet.empty()) return 0;
  static constexpr uint32_t kSilkUs[] = {10000, 20000, 40000, 60000}, kHybridUs[] = {10000, 20000}, kCeltUs[] = {2500, 5000, 10000, 20000};
  const uint8_t config = packet[0] >> 3;
  const uint32_t frame_us = config < 12 ? kSilkUs[config % 4] : config < 16 ? kHybridUs[config % 2] : kCeltUs[config % 4];
  uint32_t frames = 0;
  switch (packet[0] & 3) {
    case 0: frames = 1; break;
    case 1:
    case 2: frames = 2; break;
    default: frames = packet.size() < 3 ? 0 : packet[2] & 0x3f;
  }
  // Cut to 32 bits before the division, as there: wrong past 89 ms.
  return uint32_t(uint64_t(frame_us) * frames * uint64_t(kOpusRate)) / 1000000;
}

// audio_channel_out_mask_from_count, as the liboggextractor.so of Android 17's com.android.media has it.
constexpr int32_t kInvalidMask = int32_t(0xc0000000);
int32_t mask_of_count(int32_t channels) {
  static constexpr int32_t kMasks[] = {0, 0x1, 0x3, 0xb, 0x33, 0x37, 0x3f, 0x13f, 0x63f, kInvalidMask, 0x2d03f, kInvalidMask, 0x2d63f};
  if (channels == 24) return 0xffffff;
  return channels >= 0 && channels < int32_t(std::size(kMasks)) ? kMasks[channels] : kInvalidMask;
}

}  // namespace

int64_t OggStream::time_of(uint64_t granule) const {
  if (codec_ == Codec::kOpus) granule = granule > codec_delay_ ? granule - codec_delay_ : 0;
  if (granule > uint64_t(INT64_MAX) / 1000000) return INT64_MAX;
  return int64_t(granule * 1000000 / (codec_ == Codec::kOpus ? uint64_t(kOpusRate) : vorbis_.sample_rate()));
}

bool OggStream::seek_to_offset(ByteSource& source, OggCursor& cursor, int64_t offset) const {
  if (first_data_ >= 0 && offset < first_data_) offset = first_data_;
  const int64_t page = find_next_page(source, offset);
  if (page < 0) return false;
  find_previous_granule(source, page, cursor.previous_granule);
  cursor.offset = page;
  cursor.page_size = 0;
  cursor.first_in_page = true;
  cursor.page_samples = 0;
  cursor.page.segments = 0;  // its flags stay
  cursor.previous_block = -1;
  cursor.next_lace = 0;
  return true;
}

bool OggStream::seek_to_time(ByteSource& source, OggCursor& cursor, int64_t time_us) const {
  if (codec_ == Codec::kOpus) time_us -= kOpusPreRollUs;
  time_us = std::max<int64_t>(time_us, 0);
  if (table_.empty()) {
    const uint64_t bitrate = codec_ == Codec::kOpus ? 0 : vorbis_.approximate_bitrate();
    if (bitrate == 0) return false;
    return seek_to_offset(source, cursor, int64_t(uint64_t(time_us) * bitrate / 8000000));
  }
  size_t left = 0, right = table_.size();
  while (left < right) {
    const size_t center = left + (right - left) / 2;
    if (time_us < table_[center].time_us) {
      right = center;
    } else if (time_us > table_[center].time_us) {
      left = center + 1;
    } else {
      left = center;
      break;
    }
  }
  return seek_to_offset(source, cursor, table_[std::min(left, table_.size() - 1)].page);
}

// _readNextPacket.
OggStream::Status OggStream::next_packet(ByteSource& source, OggCursor& c, bool vorbis_times, Packet& packet) const {
  packet = Packet{};
  bool pending = false;  // a packet whose end is on the next page
  for (;;) {
    if (c.next_lace < c.page.segments) {
      int64_t data = c.offset + kPageHeader + c.page.segments;
      for (size_t i = 0; i < c.next_lace; ++i) data += c.page.lace[i];
      size_t i = c.next_lace, size = 0;
      bool whole = false;
      while (i < c.page.segments && !whole) {
        size += c.page.lace[i];
        whole = c.page.lace[i++] < 255;
      }
      const size_t before = packet.bytes.size();
      if (before + size > kLargestPacket) return Status::kError;
      packet.bytes.resize(before + size);
      if (source.read_at(uint64_t(data), std::span(packet.bytes).subspan(before)) < size) return Status::kError;
      pending = true;
      c.next_lace = i;
      if (whole) {
        if (c.first_in_page) {
          packet.valid_samples = int32_t(c.page_samples);
          c.first_in_page = false;
        }
        if (vorbis_times) {
          const int32_t block = vorbis_.packet_block_size(packet.bytes);
          const bool first = c.previous_block < 0;
          if (first) c.previous_position = c.page.granule - c.page_samples;
          packet.time_us = int64_t(c.previous_position * 1000000 / vorbis_.sample_rate());
          if (!first) c.previous_position += uint64_t(int64_t((block + c.previous_block) / 2 / 2));
          c.previous_block = block;
        }
        return Status::kOk;
      }
    }

    c.offset += c.page_size;
    const bool last = c.page.flags & 4;
    const int64_t n = read_page(source, c.offset, c.page);
    if (n <= 0) return last || n == kEnd ? Status::kEndOfStream : Status::kError;
    c.page_samples = c.page.granule >= c.previous_granule ? c.page.granule - c.previous_granule : 0;
    c.first_in_page = true;
    c.previous_granule = c.page.granule;
    c.page_size = n;
    c.next_lace = 0;
    if (pending && !(c.page.flags & 1)) {
      // The packet's end is lost: it goes as it is.
      packet.valid_samples = int32_t(c.page_samples);
      c.first_in_page = false;
      return Status::kOk;
    }
  }
}

// MyOpusExtractor::readNextPacket.
OggStream::Status OggStream::next_opus_packet(ByteSource& source, OggCursor& c, Packet& packet) const {
  if (c.offset <= first_data_ && c.start_granule < 0) {
    // The first granule of a stream that does not start at zero, from its first page of sound.
    uint32_t samples = 0;
    uint64_t granule = 0;
    for (;;) {
      const Status status = next_packet(source, c, false, packet);
      if (status == Status::kError) return status;
      if (status == Status::kEndOfStream || c.page.number > 2) break;
      granule = c.page.granule;
      samples += opus_samples(packet.bytes);
    }
    // Bounded: AOSP's, negative for a granule out of all proportion, would have it start over at
    // each packet and never end.
    c.start_granule = granule > samples ? int64_t(std::min<uint64_t>(granule - samples, uint64_t(INT64_MAX))) : 0;
    seek_to_offset(source, c, 0);
  }
  const Status status = next_packet(source, c, false, packet);
  if (status != Status::kOk) return status;
  if (packet.valid_samples) {
    if (c.offset == first_data_) packet.valid_samples = int32_t(uint32_t(*packet.valid_samples) - uint32_t(c.start_granule));
    c.granule = c.page.granule - uint64_t(int64_t(*packet.valid_samples));
  }
  packet.time_us = time_of(c.granule);
  c.granule += opus_samples(packet.bytes);
  return Status::kOk;
}

OggStream::Status OggStream::read(ByteSource& source, OggCursor& cursor, int64_t seek_us, Sample& sample) const {
  if (seek_us >= 0 && !seek_to_time(source, cursor, seek_us)) return Status::kError;
  Packet packet;
  const Status status = codec_ == Codec::kOpus ? next_opus_packet(source, cursor, packet) : next_packet(source, cursor, true, packet);
  if (status != Status::kOk) return status;
  // fetchTrackSamples: a sample without a time is malformed.
  if (!packet.time_us) return Status::kError;
  if (codec_ == Codec::kVorbis) {
    const auto valid = uint32_t(packet.valid_samples.value_or(-1));
    for (int shift = 0; shift < 32; shift += 8) packet.bytes.push_back(uint8_t(valid >> shift));
  }
  sample = Sample{};
  sample.size = uint32_t(packet.bytes.size());
  sample.time_us = *packet.time_us;
  sample.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(packet.bytes));
  return Status::kOk;
}

void OggStream::set_channel_mask(int32_t channels, Format& format, const Format& metadata) const {
  const FormatValue* haptic = metadata.find("haptic-channel-count");
  if (!haptic || haptic->number <= 0) {
    format.set_int32("channel-mask", mask_of_count(channels));
    return;
  }
  const int64_t sound = channels - haptic->number;
  // haptic_channel_mask_from_count: AUDIO_CHANNEL_HAPTIC_A, and B.
  if (haptic->number > 2 || sound <= 0 || sound > 8) return;
  format.set_int32("channel-mask", mask_of_count(int32_t(sound)) | (haptic->number == 1 ? 0x20000000 : 0x30000000));
  format.set_int32("haptic-channel-count", int32_t(haptic->number));
}

bool OggStream::verify_header(size_t index, const std::vector<uint8_t>& packet, ByteSource& source, Format& format, Format& metadata) {
  const std::span<const uint8_t> bytes(packet);
  const auto add = [&](const std::string& comment) { add_vorbis_comment(metadata, comment); };
  int32_t channels = 0;
  if (codec_ == Codec::kVorbis) {
    if (!is_vorbis_header(bytes, uint8_t(index * 2 + 1))) return false;
    const auto body = bytes.subspan(7);
    channels = vorbis_.channels();
    if (index == 0) {
      if (!vorbis_.unpack_info(body)) return false;
      format.set_buffer("csd-0", packet);
      format.set_int32("sample-rate", int32_t(vorbis_.sample_rate()));
      format.set_int32("channel-count", vorbis_.channels());
      const auto bitrate = int32_t(vorbis_.nominal_bitrate());
      if (bitrate > 0) format.set_int32("bitrate", bitrate);  // convertMetaDataToMessage
      if (const uint64_t bps = vorbis_.approximate_bitrate()) format.set_int64("durationUs", int64_t(source.size() * 8000000 / bps));
      return true;
    }
    if (index == 2) {
      if (!vorbis_.unpack_books(body)) return false;
      format.set_buffer("csd-1", packet);
      return true;
    }
    if (!parse_vorbis_comments(body, true, add)) return false;
  } else if (index == 0) {
    if (packet.size() < 19 || std::memcmp(packet.data(), "OpusHead", 8) != 0 || packet[8] > 1) return false;
    codec_delay_ = uint16_t(le(packet.data() + 10, 2));
    format.set_buffer("csd-0", packet);
    format.set_int32("sample-rate", int32_t(kOpusRate));
    format.set_int32("channel-count", packet[9]);
    format.set_buffer("csd-1", le64_bytes(codec_delay_ * int64_t(1000000000) / kOpusRate));  // in ns
    format.set_buffer("csd-2", le64_bytes(kOpusPreRollUs * 1000));
    return true;
  } else {
    if (packet.size() < 8 || std::memcmp(packet.data(), "OpusTags", 8) != 0) return false;
    if (!parse_vorbis_comments(bytes.subspan(8), false, add)) return false;
    channels = int32_t(format.find("channel-count")->number);
  }
  metadata.set_string("mime", "audio/ogg");
  set_channel_mask(channels, format, metadata);
  return true;
}

void OggStream::build_table(ByteSource& source) {
  OggPage page;
  int64_t offset = first_data_;
  for (int64_t n; (n = read_page(source, offset, page)) > 0; offset += n) table_.push_back({offset, time_of(page.granule)});
  // Thinned out evenly to 8 KiB.
  constexpr size_t kMost = 8192 / 16;
  const size_t count = table_.size();
  if (count <= kMost) return;
  std::vector<Position> kept;
  size_t sum = 0;
  for (const Position& p : table_) {
    sum += count - kMost;
    if (sum >= count) sum -= count;
    else kept.push_back(p);
  }
  table_ = std::move(kept);
}

bool OggStream::init(ByteSource& source, Format& format, Format& metadata) {
  if (!seek_to_offset(source, start_, 0)) return false;
  format.set_string("mime", codec_ == Codec::kVorbis ? "audio/vorbis" : "audio/opus");
  for (size_t i = 0; i < (codec_ == Codec::kVorbis ? 3u : 2u); ++i) {
    Packet packet;
    if (next_packet(source, start_, false, packet) != Status::kOk || !verify_header(i, packet.bytes, source, format, metadata)) return false;
  }
  first_data_ = start_.offset + start_.page_size;
  uint64_t last = 0;
  if (find_previous_granule(source, int64_t(source.size()), last)) {
    format.set_int64("durationUs", time_of(last));
    build_table(source);
  }
  return true;
}

bool open_ogg(ByteSource& source, Container& out, std::string* error) {
  uint8_t magic[4];
  if (source.read_at(0, magic) < sizeof magic || std::memcmp(magic, "OggS", 4) != 0) {
    *error = "ce n'est pas un fichier Ogg";
    return false;
  }
  for (const auto codec : {OggStream::Codec::kVorbis, OggStream::Codec::kOpus}) {
    auto stream = std::make_shared<OggStream>(codec);
    Track track;
    Format metadata;
    if (!stream->init(source, track.format, metadata)) continue;
    track.mime = track.format.find("mime")->text;
    track.audio = true;
    // convertMessageToMetaData wants a sample rate above zero.
    track.format_valid = track.format.find("sample-rate")->number > 0;
    track.ogg = std::move(stream);
    out.format.set_string("mime", metadata.find("mime")->text);
    out.metadata = std::move(metadata);
    out.tracks.push_back(std::move(track));
    break;
  }
  return true;
}

}  // namespace aa::bridge::media
