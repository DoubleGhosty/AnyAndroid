// Fragmented MP4 (media_fragments.h).
#include "framework-bridge/media_fragments.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace aa::bridge::media {

namespace {

constexpr uint32_t fourcc(const char (&s)[5]) {
  return uint32_t(uint8_t(s[0])) << 24 | uint32_t(uint8_t(s[1])) << 16 | uint32_t(uint8_t(s[2])) << 8 | uint8_t(s[3]);
}
uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t be64(const uint8_t* p) { return uint64_t(be32(p)) << 32 | be32(p + 4); }

// Boxes within boxes, and samples of one fragment: AOSP has no limit but its memory (and its stack).
// A million samples are six hours of AAC.
constexpr int kMaxDepth = 100;
constexpr size_t kMaxSamples = 1 << 20;
// parseTrackFragmentRun's kMaxTrunSampleCount, for samples that say nothing of themselves.
constexpr uint32_t kMaxTrunSampleCount = 10000;

struct BoxHeader {
  uint32_t type = 0;
  uint64_t size = 0;  // 0: to the end of the file
  uint32_t header = 8;
};
enum class Head { kOk, kNone, kMalformed };

Head read_box(ByteSource& source, uint64_t offset, BoxHeader& box) {
  uint8_t h[16];
  if (source.read_at(offset, std::span<uint8_t>(h, 8)) < 8) return Head::kNone;
  box = {be32(h + 4), be32(h), 8};
  if (box.size == 1) {
    if (source.read_at(offset + 8, std::span<uint8_t>(h + 8, 8)) < 8) return Head::kMalformed;
    box.size = be64(h + 8);
    box.header = 16;
    if (box.size < 16) return Head::kMalformed;
  } else if (box.size != 0 && box.size < 8) {
    return Head::kMalformed;
  }
  return Head::kOk;
}

// Behind a box: past the end of any file rather than back to its start.
uint64_t after(uint64_t offset, uint64_t size) { return size > uint64_t(INT64_MAX) - offset ? uint64_t(INT64_MAX) : offset + size; }

// MPEG4Source::rescaleTime to µs.
int64_t rescale_us(uint64_t ticks, uint32_t timescale) {
  return ticks > uint64_t(INT64_MAX) ? INT64_MAX : ticks_to_us(int64_t(ticks), timescale);
}

}  // namespace

bool parse_sidx(std::span<const uint8_t> b, std::vector<Segment>& segments, uint64_t* duration_us) {
  if (b.size() < 12) return false;
  const uint32_t timescale = be32(&b[8]);
  if (timescale == 0) return false;
  // The earliest time and the first offset, of 32 or 64 bits, count for nothing there.
  size_t at = b[0] == 0 ? 20 : 28;
  if (b.size() < at + 4) return false;
  const size_t count = size_t(b[at + 2]) << 8 | b[at + 3];
  at += 4;
  if (b.size() - at < count * 12) return false;
  uint64_t total = 0;
  for (size_t i = 0; i < count; ++i, at += 12) {
    const uint32_t duration = be32(&b[at + 4]);
    total += duration;
    segments.push_back({be32(&b[at]) & 0x7fffffff, uint32_t(uint64_t(duration) * 1000000 / timescale)});
  }
  *duration_us = total * 1000000 / timescale;
  return true;
}

bool FragmentStream::start(ByteSource& source, FragmentCursor& c) const {
  c = FragmentCursor{};
  c.moof = first_moof;
  uint64_t offset = first_moof;
  return parse(source, c, offset, 0);
}

// MPEG4Source::parseChunk: a box of a fragment, `offset` moved behind it; behind a moof, to the next one.
bool FragmentStream::parse(ByteSource& source, FragmentCursor& c, uint64_t& offset, int depth) const {
  BoxHeader box;
  if (depth > kMaxDepth || read_box(source, offset, box) != Head::kOk || box.size == 0) return false;
  const uint64_t body = offset + box.header, end = after(offset, box.size);
  switch (box.type) {
    case fourcc("moof"):
    case fourcc("traf"): {
      offset = body;
      while (offset < end) {
        if (!parse(source, c, offset, depth + 1)) return false;
      }
      if (box.type != fourcc("moof")) return true;
      for (;;) {
        const Head next = read_box(source, offset, box);
        if (next == Head::kMalformed) return false;
        if (next == Head::kNone) return true;
        if (box.type == fourcc("moof")) {
          c.next_moof = offset;
          return true;
        }
        if (box.size == 0) return true;
        offset = after(offset, box.size);
      }
    }
    case fourcc("tfhd"):
      if (!parse_tfhd(source, c, body, box.size - box.header)) return false;
      break;
    case fourcc("trun"):
      if (c.parsed_track == track_id && !parse_trun(source, c, body, box.size - box.header)) return false;
      break;
    default:
      break;
  }
  offset = end;
  return true;
}

bool FragmentStream::parse_tfhd(ByteSource& source, FragmentCursor& c, uint64_t offset, uint64_t size) const {
  if (size < 8) return false;
  // version and flags, the track, and what the flags announce: 8 bytes, then 4 of 4 bytes.
  std::array<uint8_t, 32> b{};
  const size_t got = source.read_at(offset, std::span<uint8_t>(b).first(size_t(std::min<uint64_t>(size, b.size()))));
  if (got < 8) return false;
  const uint32_t flags = be32(&b[0]);
  if (flags & 0xff000000) return false;
  c.parsed_track = be32(&b[4]);
  if (*c.parsed_track != track_id) return true;
  c.tfhd_flags = flags;
  size_t at = 8;
  if (flags & 0x1) {
    if (got < at + 8) return false;
    c.base = be64(&b[at]);
    at += 8;
  }
  uint32_t description = 0;  // its index: there is one description per track
  const std::pair<uint32_t, uint32_t*> fields[] = {
      {0x2, &description}, {0x8, &c.default_duration}, {0x10, &c.default_size}, {0x20, &c.default_flags}};
  for (const auto& [flag, value] : fields) {
    if (!(flags & flag)) continue;
    if (got < at + 4) return false;
    *value = be32(&b[at]);
    at += 4;
  }
  if (!(flags & 0x1)) c.base = c.moof;
  c.data = 0;
  return true;
}

bool FragmentStream::parse_trun(ByteSource& source, FragmentCursor& c, uint64_t offset, uint64_t size) const {
  if (size < 8) return false;
  std::array<uint8_t, 16> b{};
  const size_t got = source.read_at(offset, std::span<uint8_t>(b).first(size_t(std::min<uint64_t>(size, b.size()))));
  if (got < 8) return false;
  const uint32_t flags = be32(&b[0]) & 0xffffff, count = be32(&b[4]);
  if ((flags & 0x4) && (flags & 0x400)) return false;
  size_t at = 8;
  uint64_t data = c.data;
  if (flags & 0x1) {
    if (got < at + 4) return false;
    const uint32_t delta = be32(&b[at]);  // signed in the standard, not there
    if (c.base > UINT64_MAX - delta) return false;
    data = c.base + delta;
    at += 4;
  }
  if (flags & 0x4) {  // the first sample's flags
    if (got < at + 4) return false;
    at += 4;
  }
  uint32_t duration = 0;
  if (!(flags & 0x100)) duration = (c.tfhd_flags & 0x8) ? c.default_duration : default_duration.value_or(0);
  uint32_t sample_size = (flags & 0x200) ? 0 : c.default_size;
  int32_t composition = 0;
  const size_t stride = 4 * (size_t((flags & 0x100) != 0) + ((flags & 0x200) != 0) + ((flags & 0x400) != 0) + ((flags & 0x800) != 0));
  if (stride != 0) {
    if (size - at < uint64_t(count) * stride) return false;
  } else if (duration == 0 || count > kMaxTrunSampleCount) {
    return false;
  }
  if (count > kMaxSamples - c.samples.size()) return false;
  std::vector<uint8_t> table;
  if (stride != 0) {
    const uint64_t end = source.size();
    if (offset + at > end || end - (offset + at) < uint64_t(count) * stride) return false;  // before room is made for it
    table.resize(count * stride);
    if (source.read_at(offset + at, table) != table.size()) return false;
  }
  c.samples.reserve(c.samples.size() + count);
  const uint8_t* p = table.data();
  const auto field = [&] { return p += 4, be32(p - 4); };
  for (uint32_t i = 0; i < count; ++i) {
    if (flags & 0x100) duration = field();
    if (flags & 0x200) sample_size = field();
    if (flags & 0x400) p += 4;  // the flags
    if (flags & 0x800) composition = int32_t(field());
    c.samples.push_back({data, sample_size, duration, composition});
    if (data > UINT64_MAX - sample_size) return false;
    data += sample_size;
  }
  c.data = data;
  return true;
}

// The seek of fragmentedRead.
bool FragmentStream::seek(ByteSource& source, FragmentCursor& c, int64_t time_us, SeekMode mode) const {
  if (elst_initial_empty_edit_ticks > 0) time_us = std::max<int64_t>(0, time_us - rescale_us(elst_initial_empty_edit_ticks, timescale));
  if (elst_shift_start_ticks > 0) {
    const int64_t shift = rescale_us(elst_shift_start_ticks, timescale);
    time_us = time_us > INT64_MAX - shift ? INT64_MAX : time_us + shift;
  }
  int64_t total = 0;  // without a sidx: to the start
  uint64_t offset = first_moof;
  for (const Segment& s : segments) {
    const int64_t end = total + s.duration_us;
    const bool within = end > time_us;
    // The next segment for the next sync sample, or for the closest one when that is its end.
    if (within && !(mode == SeekMode::kNextSync && time_us > total) &&
        !(mode == SeekMode::kClosestSync && time_us - total > end - time_us)) {
      break;
    }
    total = end;
    offset += s.size;
    if (within) break;
  }
  c.moof = offset;
  c.next_moof.reset();
  c.samples.clear();
  c.index = 0;
  if (!parse(source, c, offset, 0)) return false;
  // total * timescale / 1000000, in the 32 bits of mCurrentTime.
  c.time = uint32_t(uint64_t(total) / 1000000 * timescale + uint64_t(total) % 1000000 * timescale / 1000000);
  return true;
}

FragmentStream::Status FragmentStream::read(ByteSource& source, FragmentCursor& c, int64_t seek_us, SeekMode mode, Sample& out) const {
  if (seek_us >= 0 && !seek(source, c, seek_us, mode)) return Status::kError;
  if (c.index >= c.samples.size()) {
    if (!c.next_moof || *c.next_moof <= c.moof) return Status::kEndOfStream;
    uint64_t offset = c.moof = *c.next_moof;
    c.samples.clear();
    c.index = 0;
    if (!parse(source, c, offset, 0)) return Status::kError;
    if (c.samples.empty()) return Status::kEndOfStream;
  }
  const FragmentCursor::Entry& e = c.samples[c.index];
  // In 64 bits that wrap, as there: the shifts are the file's.
  const int64_t cts = int64_t(uint64_t(int64_t(c.time) + e.composition) + elst_initial_empty_edit_ticks - elst_shift_start_ticks);
  const bool first = c.index == 0;
  c.time += e.duration;
  const uint64_t end = source.size();
  if (e.size > max_input_size || e.offset > end || e.size > end - e.offset) return Status::kError;
  out = Sample{};
  out.offset = e.offset;
  out.size = e.size;
  out.time_us = ticks_to_us(cts, timescale);
  out.sync = first;
  if (nal_length_size != 0) {
    // Each NAL unit after a start code; one that is longer than what is left makes it malformed.
    std::vector<uint8_t> src(e.size);
    if (source.read_at(e.offset, src) != src.size()) return Status::kError;
    auto units = std::make_shared<std::vector<uint8_t>>();
    for (size_t at = 0; at < src.size();) {
      if (src.size() - at < nal_length_size) return Status::kError;
      size_t length = 0;
      for (uint32_t i = 0; i < nal_length_size; ++i) length = length << 8 | src[at + i];
      at += nal_length_size;
      if (src.size() - at < length || units->size() + 4 + length > max_input_size) return Status::kError;
      if (length == 0) continue;
      units->insert(units->end(), {0, 0, 0, 1});
      units->insert(units->end(), src.begin() + ptrdiff_t(at), src.begin() + ptrdiff_t(at + length));
      at += length;
    }
    out.size = uint32_t(units->size());
    out.bytes = std::move(units);
  }
  c.index++;
  return Status::kOk;
}

}  // namespace aa::bridge::media
