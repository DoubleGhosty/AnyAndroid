// MP3Extractor (media_mp3.h).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_mp3.h"

namespace aa::bridge::media {

namespace {

uint32_t be16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }
uint32_t be24(const uint8_t* p) { return uint32_t(p[0]) << 16 | be16(p + 1); }
uint32_t be32(const uint8_t* p) { return be16(p) << 16 | be16(p + 2); }

// Everything must match except for protection, bitrate, padding, private bits, mode, mode extension,
// copyright bit, original bit and emphasis.
constexpr uint32_t kMask = 0xfffe0c00;

// Exactly out.size() bytes at `offset`.
bool read_exactly(ByteSource& source, int64_t offset, std::span<uint8_t> out) {
  return offset >= 0 && source.read_at(uint64_t(offset), out) == out.size();
}

// Small reads that mostly go forward, through a buffer.
class Window {
 public:
  explicit Window(ByteSource& source) : source_(source) {}

  // `n` bytes at `offset` (at most kSize), or null when the source ends before.
  const uint8_t* at(int64_t offset, size_t n) {
    if (offset < start_ || offset + int64_t(n) > start_ + int64_t(length_)) {
      start_ = offset;
      length_ = source_.read_at(uint64_t(offset), bytes_);
      if (length_ < n) return nullptr;
    }
    return bytes_ + (offset - start_);
  }

 private:
  static constexpr size_t kSize = 1024;
  ByteSource& source_;
  int64_t start_ = 0;
  size_t length_ = 0;
  uint8_t bytes_[kSize];
};

// Whether the frame of `header` at `position` has three like it behind it.
bool has_successors(ByteSource& source, int64_t position, uint32_t header, uint32_t size) {
  for (int i = 0; i < 3; ++i) {
    position += size;
    uint8_t next[4];
    MpegAudioFrame frame;
    if (!read_exactly(source, position, next)) return false;
    if ((be32(next) & kMask) != (header & kMask) || !parse_mpeg_audio_header(be32(next), frame)) return false;
    size = frame.size;
  }
  return true;
}

// Resync: the first frame from `position` on that has three successors (and looks like
// `match_header`, unless 0). At the very beginning, the ID3v2 tags are skipped first.
bool resync(ByteSource& source, uint32_t match_header, int64_t& position, int64_t* after_id3, uint32_t* out_header) {
  Window window(source);
  if (after_id3) *after_id3 = 0;
  if (position == 0) {
    for (;;) {
      const uint8_t* tag = window.at(position, 10);
      if (!tag) return false;
      if (std::memcmp(tag, "ID3", 3) != 0) break;
      position += 10 + (int64_t(tag[6] & 0x7f) << 21 | (tag[7] & 0x7f) << 14 | (tag[8] & 0x7f) << 7 | (tag[9] & 0x7f));
    }
    if (after_id3) *after_id3 = position;
  }
  constexpr int64_t kMaxBytesChecked = 128 * 1024;
  for (int64_t at = position; at < position + kMaxBytesChecked; ++at) {
    const uint8_t* p = window.at(at, 4);
    if (!p) return false;
    const uint32_t header = be32(p);
    if (match_header != 0 && (header & kMask) != (match_header & kMask)) continue;
    MpegAudioFrame frame;
    if (!parse_mpeg_audio_header(header, frame) || !has_successors(source, at, header, frame.size)) continue;
    position = at;
    if (out_header) *out_header = header;
    return true;
  }
  return false;
}

// --- ID3v2 (media/module/id3/ID3.cpp), for the comment iTunes keeps its gapless values in ----------

class Id3v2 {
 public:
  bool parse(ByteSource& source) {
    uint8_t h[10];
    if (!read_exactly(source, 0, h) || std::memcmp(h, "ID3", 3) != 0 || h[3] == 0xff || h[4] == 0xff) return false;
    version_ = h[3];
    const uint8_t flags = h[5];
    // Flags of an unknown meaning, or version 2's compression.
    if (version_ < 2 || version_ > 4 || (flags & (version_ == 2 ? 0x7f : version_ == 3 ? 0x1f : 0x0f))) return false;
    size_t size = 0;
    constexpr size_t kMaxMetadataSize = 3 * 1024 * 1024;
    if (!syncsafe(h + 6, size) || size > kMaxMetadataSize) return false;
    data_.resize(size);
    if (!read_exactly(source, sizeof h, data_)) return false;
    const bool unsynchronized = flags & 0x80;
    if (unsynchronized && version_ != 4) data_ = synchronized(data_);

    if (version_ == 3 && (flags & 0x40)) {
      if (data_.size() < 4) return false;
      const uint64_t extended = uint64_t(be32(data_.data())) + 4;
      if (extended > data_.size()) return false;
      first_ = size_t(extended);
      if (extended >= 10) {
        const uint32_t padding = be32(&data_[6]);
        if (padding > data_.size() - first_) return false;
        data_.resize(data_.size() - padding);
      }
    } else if (version_ == 4 && (flags & 0x40)) {
      size_t extended = 0;
      if (data_.size() < 4 || !syncsafe(data_.data(), extended) || extended < 6 || extended > data_.size()) return false;
      first_ = extended;
    }
    if (version_ != 4) return true;
    std::vector<uint8_t> clean;
    if (!clean_frames(false, unsynchronized, clean) && !clean_frames(true, unsynchronized, clean)) return false;
    data_ = std::move(clean);
    return true;
  }

  // The value of the comment described as `description`, whatever its language. Only in the 8-bit
  // encodings: a UTF-16 one starts after the three letters of the language, which ID3::Iterator
  // reads as part of it, so that MP3Extractor never recognises it.
  std::optional<std::string> comment(const char* description) const {
    const size_t id_size = version_ == 2 ? 3 : 4, header = version_ == 2 ? 6 : 10;
    for (size_t at = first_; at + header <= data_.size();) {
      const uint8_t* frame = &data_[at];
      if (std::all_of(frame, frame + id_size, [](uint8_t c) { return c == 0; })) break;
      size_t size = 0;
      if (version_ == 2) size = be24(frame + 3);
      else if (version_ == 3) size = be32(frame + 4);
      else if (!syncsafe(frame + 4, size)) break;
      if (size == 0 || size > data_.size() - at - header) break;
      at += header + size;
      // Compressed or encrypted.
      if (version_ > 2 && (be16(frame + 8) & (version_ == 4 ? 0x000c : 0x00c0))) continue;
      if (std::memcmp(frame, version_ == 2 ? "COM" : "COMM", id_size) != 0) continue;
      // The encoding, the language, the description, a zero, the value.
      const std::span<const uint8_t> body(frame + header, size);
      if ((body[0] != 0 && body[0] != 3) || body.size() < 6) continue;
      const auto text = body.subspan(4);
      const auto zero = std::find(text.begin(), text.end(), uint8_t(0));
      if (zero == text.end() || std::string(text.begin(), zero) != description) continue;
      return std::string(zero + 1, std::find(zero + 1, text.end(), uint8_t(0)));
    }
    return std::nullopt;
  }

 private:
  static bool syncsafe(const uint8_t* p, size_t& value) {
    value = 0;
    for (int i = 0; i < 4; ++i) {
      if (p[i] & 0x80) return false;
      value = value << 7 | p[i];
    }
    return true;
  }

  // Without the zero put after each 0xff.
  static std::vector<uint8_t> synchronized(std::span<const uint8_t> bytes) {
    std::vector<uint8_t> out;
    out.reserve(bytes.size());
    for (size_t i = 0; i < bytes.size(); ++i) {
      if (i == 0 || bytes[i - 1] != 0xff || bytes[i] != 0) out.push_back(bytes[i]);
    }
    return out;
  }

  // removeUnsynchronizationV2_4: the frames without their data length and their unsynchronization.
  // `plain_sizes`: written by an iTunes that did not make them syncsafe.
  bool clean_frames(bool plain_sizes, bool unsynchronized, std::vector<uint8_t>& out) const {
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

  int version_ = 0;
  size_t first_ = 0;  // the first frame, after an extended header
  std::vector<uint8_t> data_;
};

// The formats whose extractors MediaExtractorFactory prefers to this one (a higher confidence than
// its 0.2), and which this build has no extractor for: they are not to be taken for MP3 because of
// the frames they may hold.
bool is_another_container(std::span<const uint8_t> head) {
  auto starts = [&](std::initializer_list<uint8_t> magic) {
    return head.size() >= magic.size() && std::equal(magic.begin(), magic.end(), head.begin());
  };
  return starts({'R', 'I', 'F', 'F'}) || starts({'O', 'g', 'g', 'S'}) || starts({'f', 'L', 'a', 'C'}) ||
         starts({0x1a, 0x45, 0xdf, 0xa3}) || starts({'#', '!', 'A', 'M', 'R'}) || starts({'M', 'T', 'h', 'd'}) ||
         starts({0, 0, 1, 0xba});
}

}  // namespace

bool parse_mpeg_audio_header(uint32_t header, MpegAudioFrame& frame) {
  if ((header & 0xffe00000) != 0xffe00000) return false;
  const uint32_t version = header >> 19 & 3;  // 0: MPEG 2.5, 2: MPEG 2, 3: MPEG 1
  const uint32_t layer = 4 - (header >> 17 & 3);
  const uint32_t bitrate_index = header >> 12 & 0xf, rate_index = header >> 10 & 3, padding = header >> 9 & 1;
  if (version == 1 || layer == 4 || bitrate_index == 0 || bitrate_index == 15 || rate_index == 3) return false;
  static constexpr uint32_t kRates[] = {44100, 48000, 32000};
  static constexpr uint32_t kV1[3][14] = {{32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
                                          {32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
                                          {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}};
  static constexpr uint32_t kV2L1[] = {32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256};
  static constexpr uint32_t kV2[] = {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
  frame.layer = layer;
  frame.sample_rate = kRates[rate_index] / (version == 3 ? 1 : version == 2 ? 2 : 4);
  frame.channels = (header >> 6 & 3) == 3 ? 1 : 2;
  frame.bitrate = version == 3 ? kV1[layer - 1][bitrate_index - 1] : (layer == 1 ? kV2L1 : kV2)[bitrate_index - 1];
  if (layer == 1) {
    frame.samples = 384;
    frame.size = (12000 * frame.bitrate / frame.sample_rate + padding) * 4;
  } else {
    frame.samples = version != 3 && layer == 3 ? 576 : 1152;
    frame.size = frame.samples / 8 * 1000 * frame.bitrate / frame.sample_rate + padding;
  }
  return true;
}

// --- The tables of a variable bit rate ------------------------------------------------------------

// XINGSeeker::CreateFromSource ("Info": LAME's tag of a constant bit rate).
bool Mp3Stream::read_xing(ByteSource& source, int64_t frame_position) {
  uint8_t b[4];
  MpegAudioFrame frame;
  if (!read_exactly(source, frame_position, b) || !parse_mpeg_audio_header(be32(b), frame)) return false;
  const bool mpeg1 = b[1] >> 3 & 1;
  const int64_t tag = frame_position + 4 + (mpeg1 ? (frame.channels != 1 ? 32 : 17) : (frame.channels != 1 ? 17 : 9));
  if (!read_exactly(source, tag, b) || (std::memcmp(b, "Xing", 4) != 0 && std::memcmp(b, "Info", 4) != 0)) return false;
  if (!read_exactly(source, tag + 4, b)) return false;
  const uint32_t flags = be32(b);
  int64_t at = tag + 8;
  int64_t duration_us = -1;
  int32_t bytes = 0;
  std::vector<uint8_t> toc;
  if (flags & 1) {
    if (!read_exactly(source, at, b)) return false;
    if (const auto frames = int32_t(be32(b))) duration_us = int64_t(frames) * frame.samples * 1000000 / int64_t(frame.sample_rate);
    at += 4;
  }
  if (flags & 2) {
    if (!read_exactly(source, at, b)) return false;
    bytes = int32_t(be32(b));
    at += 4;
  }
  if (flags & 4) {
    toc.resize(99);  // without the first entry, always 0
    if (!read_exactly(source, at + 1, toc)) return false;
  }
  uint8_t lame[3];
  if (read_exactly(source, tag + 0xb1 - 0x24, lame)) {
    encoder_delay_ = lame[0] << 4 | lame[1] >> 4;
    encoder_padding_ = (lame[1] & 0xf) << 8 | lame[2];
  }
  table_ = Table::kXing;
  table_duration_us_ = duration_us;
  table_base_ = frame_position + frame.size;
  xing_bytes_ = bytes;
  xing_toc_ = std::move(toc);
  return true;
}

// VBRISeeker::CreateFromSource.
bool Mp3Stream::read_vbri(ByteSource& source, int64_t position) {
  uint8_t b[4], h[26];
  MpegAudioFrame frame;
  if (!read_exactly(source, position, b) || !parse_mpeg_audio_header(be32(b), frame)) return false;
  const int64_t tag = position + 4 + 32;
  if (!read_exactly(source, tag, h) || std::memcmp(h, "VBRI", 4) != 0) return false;
  const uint32_t entries = be16(h + 18), scale = be16(h + 20), entry_size = be16(h + 22);
  if (entry_size < 1 || entry_size > 4) return false;
  std::vector<uint8_t> table(size_t(entries) * entry_size);
  if (!read_exactly(source, tag + int64_t(sizeof h), table)) return false;
  const uint64_t duration_us = uint64_t(be32(h + 14)) * 1000000 * (frame.sample_rate >= 32000 ? 1152 : 576) / frame.sample_rate;
  table_ = Table::kVbri;
  table_duration_us_ = duration_us ? int64_t(duration_us) : -1;
  table_base_ = position + frame.size;
  vbri_segments_.reserve(entries);
  for (size_t i = 0; i < entries; ++i) {
    uint32_t bytes = 0;
    for (size_t k = 0; k < entry_size; ++k) bytes = bytes << 8 | table[i * entry_size + k];
    vbri_segments_.push_back(bytes * scale);
  }
  return true;
}

bool Mp3Stream::duration(int64_t& us) const {
  if (table_duration_us_ < 0) return false;
  us = table_duration_us_;
  return true;
}

// The seekers' getOffsetForTime: false when there is no table to go by. VBRI also says what time its
// segment starts at.
bool Mp3Stream::offset_for_time(int64_t& time_us, int64_t& position) const {
  if (table_duration_us_ < 0) return false;
  if (table_ == Table::kVbri) {
    if (vbri_segments_.empty()) return false;
    const int64_t segment_us = table_duration_us_ / int64_t(vbri_segments_.size());
    int64_t now = 0;
    position = table_base_;
    for (size_t i = 0; i < vbri_segments_.size() && now < time_us; ++i) {
      now += segment_us;
      position += vbri_segments_[i];
    }
    time_us = now;
    return true;
  }
  if (table_ != Table::kXing || xing_bytes_ == 0) return false;
  // In 256ths of the file, in single precision as there.
  const float percent = float(time_us) * 100 / float(table_duration_us_);
  float fx;
  if (percent <= 0.0f) {
    fx = 0.0f;
  } else if (percent >= 100.0f) {
    fx = 256.0f;
  } else if (!xing_toc_.empty()) {
    const auto a = size_t(percent);
    const float from = a == 0 ? 0.0f : float(xing_toc_[a - 1]);
    const float to = a < 99 ? float(xing_toc_[a]) : 256.0f;
    fx = from + (to - from) * (percent - float(a));
  } else {
    fx = percent * 2.56f;
  }
  const float bytes = (1.0f / 256.0f) * fx * float(xing_bytes_);
  position = std::min<int64_t>(int64_t(bytes), INT32_MAX) + table_base_;
  return true;
}

// --- MP3Source ------------------------------------------------------------------------------------

Mp3Cursor Mp3Stream::start() const {
  Mp3Cursor c;
  c.position = first_frame_;
  return c;
}

Mp3Stream::Status Mp3Stream::read(ByteSource& source, Mp3Cursor& c, int64_t seek_us, Sample& sample) const {
  bool by_bitrate = false;
  if (seek_us >= 0) {
    c.time_us = seek_us;
    if (!offset_for_time(c.time_us, c.position)) {
      int64_t bits = 0;
      if (__builtin_mul_overflow(seek_us, int64_t(bitrate_), &bits) ||
          __builtin_add_overflow(first_frame_, bits / 8000000, &c.position)) {
        return Status::kError;
      }
      by_bitrate = true;
    }
    c.basis_us = c.time_us;
    c.samples = 0;
  }
  MpegAudioFrame frame;
  for (;;) {
    if (c.position < 0) return Status::kError;
    uint8_t b[4];
    if (!read_exactly(source, c.position, b)) return Status::kEndOfStream;
    const uint32_t header = be32(b);
    if ((header & kMask) == (header_ & kMask) && parse_mpeg_audio_header(header, frame)) break;
    // Lost sync. What resync finds passes the test above.
    if (!resync(source, header_, c.position, nullptr, nullptr)) return Status::kEndOfStream;
  }
  if (by_bitrate) c.basis_us = c.time_us = (c.position - first_frame_) * 8000 / int64_t(frame.bitrate);
  uint8_t last;
  if (!read_exactly(source, c.position + frame.size - 1, {&last, 1})) return Status::kEndOfStream;
  sample.offset = uint64_t(c.position);
  sample.size = frame.size;
  sample.time_us = c.time_us;
  sample.sync = true;
  c.position += frame.size;
  c.samples += frame.samples;
  // Unsigned: an application may seek anywhere.
  c.time_us = int64_t(uint64_t(c.basis_us) + uint64_t(c.samples * 1000000 / int64_t(frame.sample_rate)));
  return Status::kOk;
}

// --- MP3Extractor ---------------------------------------------------------------------------------

bool open_mp3(ByteSource& source, Container& out, std::string* error) {
  std::string ignored;
  if (!error) error = &ignored;
  uint8_t head[5];
  if (!read_exactly(source, 0, head)) {
    *error = "fichier trop court";
    return false;
  }
  auto stream = std::make_shared<Mp3Stream>();
  int64_t position = 0, after_id3 = 0;
  uint32_t header = 0;
  if (is_another_container(head) || !resync(source, 0, position, &after_id3, &header)) {
    *error = "conteneur non pris en charge (MP4, Matroska, ADTS, MP3, Ogg, WAV et FLAC seulement)";
    return false;
  }
  if (stream->read_xing(source, position) || stream->read_vbri(source, after_id3)) {
    // The table's frame is not sound: the first one to decode is behind it.
    MpegAudioFrame frame;
    parse_mpeg_audio_header(header, frame);
    position += frame.size;
    if (!resync(source, 0, position, nullptr, &header)) return true;
  }
  MpegAudioFrame frame;
  parse_mpeg_audio_header(header, frame);
  stream->first_frame_ = position;
  stream->header_ = header;
  stream->bitrate_ = int32_t(frame.bitrate * 1000);

  Track track;
  track.mime = frame.layer == 1 ? "audio/mpeg-L1" : frame.layer == 2 ? "audio/mpeg-L2" : "audio/mpeg";
  track.audio = true;
  Format& f = track.format;
  f.set_string("mime", track.mime);
  f.set_int32("track-id", 1);  // NuMediaExtractor::getTrackFormat: index + 1
  int64_t duration_us = 0;
  if (!stream->duration(duration_us)) {
    const auto bytes = int64_t(source.size()) - position;
    duration_us = bytes > INT64_MAX / 8000 ? INT64_MAX : 8000 * bytes / int64_t(frame.bitrate);
  }
  f.set_int64("durationUs", duration_us);
  f.set_int32("bitrate", stream->bitrate_);
  f.set_int32("channel-count", int32_t(frame.channels));
  f.set_int32("sample-rate", int32_t(frame.sample_rate));
  if (stream->encoder_delay_ != 0 || stream->encoder_padding_ != 0) {
    f.set_int32("encoder-delay", stream->encoder_delay_);
    f.set_int32("encoder-padding", stream->encoder_padding_);
  }
  if (Id3v2 id3; id3.parse(source)) {
    unsigned delay = 0, padding = 0;
    const auto gapless = id3.comment("iTunSMPB");
    if (gapless && std::sscanf(gapless->c_str(), " %*x %x %x %*x", &delay, &padding) == 2) {
      f.set_int32("encoder-delay", int32_t(delay));
      f.set_int32("encoder-padding", int32_t(padding));
    }
  }
  track.mp3 = std::move(stream);
  out.tracks.push_back(std::move(track));
  out.format.set_string("mime", "audio/mpeg");
  return true;
}

}  // namespace aa::bridge::media
