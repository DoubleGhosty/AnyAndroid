// EBML, and the blocks of a Matroska file (media_matroska.h).
#include "framework-bridge/media_matroska.h"

#include <algorithm>
#include <bit>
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

#include "framework-bridge/media_mp3.h"

namespace aa::bridge::media {

namespace {

constexpr uint32_t kCluster = 0x1f43b675, kTimestamp = 0xe7, kSimpleBlock = 0xa3, kBlockGroup = 0xa0, kBlock = 0xa1, kReferenceBlock = 0xfb;
// advance_l: "no block found after 1000 iterations, stopping".
constexpr int kMostSteps = 1000;
// Elements looked at on the way to a block of the track: more than this is no real file.
constexpr int kMostElements = 16384;
constexpr uint64_t kLargestBlock = 1u << 30;

using Position = MatroskaCursor::Position;

// The children of the Segment, one of which ends a cluster of unknown size (RFC 9559, table of 5.1).
bool is_top_level(uint32_t id) {
  switch (id) {
    case kCluster:
    case 0x114d9b74:  // SeekHead
    case 0x1549a966:  // Info
    case 0x1654ae6b:  // Tracks
    case 0x1c53bb6b:  // Cues
    case 0x1941a469:  // Attachments
    case 0x1043a770:  // Chapters
    case 0x1254c367:  // Tags
      return true;
    default:
      return false;
  }
}

__extension__ typedef __int128 Wide;
int64_t clamp64(Wide v) {
  return int64_t(std::clamp<Wide>(v, std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max()));
}

// The bytes of a block one after another, read as they come.
class Bytes {
 public:
  Bytes(ByteSource& source, uint64_t at, uint64_t end) : source_(source), at_(at), end_(end) {}
  uint64_t at() const { return at_; }
  uint64_t left() const { return end_ - at_; }
  bool next(uint8_t& b) {
    if (at_ >= end_) return false;
    if (at_ < from_ || at_ >= from_ + length_) {
      from_ = at_;
      length_ = source_.read_at(at_, std::span(window_).first(size_t(std::min<uint64_t>(sizeof window_, end_ - at_))));
      if (length_ == 0) return false;
    }
    b = window_[at_++ - from_];
    return true;
  }
  // The number of bytes it took, 0 when it is broken.
  size_t vint(uint64_t& value) {
    uint8_t b[8];
    if (!next(b[0]) || b[0] == 0) return 0;
    const auto length = size_t(std::countl_zero(b[0])) + 1;
    for (size_t i = 1; i < length; ++i) {
      if (!next(b[i])) return 0;
    }
    return read_vint({b, length}, value);
  }

 private:
  ByteSource& source_;
  uint64_t at_, end_, from_ = 0;
  size_t length_ = 0;
  uint8_t window_[64];
};

// The Block structure (RFC 9559, 10.1) between `at` and `end`; its frames only when it is of `track`.
bool parse_block(ByteSource& source, uint64_t at, uint64_t end, uint64_t cluster_time, const MatroskaSegment& segment, uint64_t track,
                 bool simple, MatroskaCursor::Block& block) {
  if (end - at > kLargestBlock) return false;
  Bytes in(source, at, end);
  uint8_t high = 0, low = 0, flags = 0;
  if (in.vint(block.track) == 0 || !in.next(high) || !in.next(low) || !in.next(flags)) return false;
  block.frames.clear();
  if (simple) block.key = flags & 0x80;
  if (block.track != track) return true;
  const auto relative = int16_t(high << 8 | low);
  block.time_us = segment.to_us(clamp64(Wide(cluster_time) + relative));

  const int lacing = flags >> 1 & 3;  // 0: none, 1: Xiph, 2: fixed size, 3: EBML
  uint8_t more = 0;
  if (lacing != 0 && !in.next(more)) return false;
  uint64_t sizes[256] = {};
  uint64_t known = 0;
  if (lacing == 1) {
    for (size_t i = 0; i < more; ++i) {
      uint8_t b = 0;
      do {
        if (!in.next(b)) return false;
        sizes[i] += b;
      } while (b == 255);
      known += sizes[i];
    }
  } else if (lacing == 3) {
    int64_t size = 0;
    for (size_t i = 0; i < more; ++i) {
      uint64_t value = 0;
      const size_t length = in.vint(value);
      if (length == 0) return false;
      // The first is the size itself, the others say how much it changes: 2^(7n-1) - 1 is no change.
      size = i == 0 ? int64_t(value) : size + int64_t(value) - ((int64_t(1) << (7 * length - 1)) - 1);
      if (size <= 0 || uint64_t(size) > kLargestBlock) return false;
      sizes[i] = uint64_t(size);
      known += sizes[i];
    }
  } else if (lacing == 2) {
    if (in.left() % (uint64_t(more) + 1) != 0) return false;
    std::fill_n(sizes, more, in.left() / (uint64_t(more) + 1));
    known = in.left() / (uint64_t(more) + 1) * more;
  }
  if (known >= in.left()) return false;  // no byte for the last one
  sizes[more] = in.left() - known;
  uint64_t offset = in.at();
  for (size_t i = 0; i <= more; ++i) {
    if (sizes[i] == 0) return false;
    block.frames.push_back({offset, uint32_t(sizes[i])});
    offset += sizes[i];
  }
  return true;
}

// Puts the cursor at the first cluster from `at` on; it is over when there is none. `left`: how many more
// elements may be looked at.
bool enter_cluster(ByteSource& source, const MatroskaSegment& segment, Position& c, uint64_t at, int& left) {
  const uint64_t before = c.cluster;
  EbmlElement e;
  while (left-- > 0 && read_ebml_element(source, at, segment.end, e)) {
    if (e.id == kCluster) {
      c.cluster = at;
      c.at = e.body;
      c.open_ended = e.unknown;
      // One cut short, or longer than the Segment: up to there.
      c.end = e.unknown || e.size > segment.end - e.body ? segment.end : e.end();
      c.time.reset();
      if (before == c.loaded || c.loaded == 0) c.loaded = std::max(c.loaded, at);
      return true;
    }
    if (e.unknown || e.size > segment.end - e.body) break;
    at = e.end();
  }
  c.over = true;
  return false;
}

// The value of an unsigned integer element.
bool read_number(ByteSource& source, const EbmlElement& e, uint64_t& value) {
  uint8_t b[8];
  if (e.size > sizeof b || source.read_at(e.body, std::span(b).first(size_t(e.size))) != e.size) return false;
  value = 0;
  for (size_t i = 0; i < e.size; ++i) value = value << 8 | b[i];
  return true;
}

// The Timestamp of the cluster just entered; it comes before the blocks.
std::optional<uint64_t> timestamp_of(ByteSource& source, const Position& c) {
  EbmlElement e;
  uint64_t at = c.at, value = 0;
  for (int i = 0; i < kMostElements && read_ebml_element(source, at, c.end, e) && !e.unknown && e.size <= c.end - e.body; ++i) {
    if (e.id == kTimestamp) return read_number(source, e, value) ? std::optional(value) : std::nullopt;
    if (e.id == kSimpleBlock || e.id == kBlockGroup || is_top_level(e.id)) break;
    at = e.end();
  }
  return std::nullopt;
}

enum class Step { kFound, kEntered, kOver };

// The next block of the cluster, of any track, or the entry into the next cluster.
Step step(ByteSource& source, const MatroskaSegment& segment, Position& c, uint64_t track, MatroskaCursor::Block& block, int& left) {
  const auto over = [&] {
    c.over = true;
    return Step::kOver;
  };
  if (c.over) return Step::kOver;
  if (c.cluster == 0) return enter_cluster(source, segment, c, segment.first_cluster, left) ? Step::kEntered : Step::kOver;
  while (left-- > 0) {
    if (c.at >= c.end) return enter_cluster(source, segment, c, c.end, left) ? Step::kEntered : Step::kOver;
    EbmlElement e;
    if (!read_ebml_element(source, c.at, c.end, e)) return over();
    if (c.open_ended && is_top_level(e.id)) return enter_cluster(source, segment, c, c.at, left) ? Step::kEntered : Step::kOver;
    if (e.unknown) return over();
    const bool fits = e.size <= c.end - e.body;
    if (e.id == kSimpleBlock || e.id == kBlockGroup || e.id == kTimestamp) {
      if (!fits) return over();
      c.at = e.end();
    } else {
      c.at = fits ? e.end() : c.end;
      continue;
    }
    if (e.id == kTimestamp) {
      uint64_t time = 0;
      if (!read_number(source, e, time)) return over();
      c.time = time;
      continue;
    }
    if (!c.time) return over();
    if (e.id == kSimpleBlock) {
      if (!parse_block(source, e.body, e.end(), *c.time, segment, track, true, block)) return over();
      return Step::kFound;
    }
    // A key block refers to no other.
    bool found = false, key = true;
    uint64_t at = e.body;
    for (EbmlElement child; at < e.end(); at = child.end()) {
      if (left-- <= 0 || !read_ebml_element(source, at, e.end(), child) || child.unknown || child.size > e.end() - child.body) return over();
      if (child.id == kReferenceBlock) key = false;
      if (child.id != kBlock || found) continue;
      if (!parse_block(source, child.body, child.end(), *c.time, segment, track, false, block)) return over();
      found = true;
    }
    if (!found) continue;
    block.key = key;
    return Step::kFound;
  }
  return over();
}

}  // namespace

// --- EBML -----------------------------------------------------------------------------------------

size_t read_vint(std::span<const uint8_t> data, uint64_t& value, bool* reserved) {
  if (data.empty() || data[0] == 0) return 0;
  const auto length = size_t(std::countl_zero(data[0])) + 1;
  if (data.size() < length) return 0;
  value = data[0] & (0xffu >> length);
  for (size_t i = 1; i < length; ++i) value = value << 8 | data[i];
  if (reserved) *reserved = value == (uint64_t(1) << (7 * length)) - 1;
  return length;
}

namespace {

// An ID (of at most four bytes) and a size; how many bytes they take, 0 when they are broken or cut.
size_t read_header(std::span<const uint8_t> data, uint32_t& id, uint64_t& size, bool& unknown) {
  if (data.empty() || data[0] < 0x10) return 0;
  const auto length = size_t(std::countl_zero(data[0])) + 1;
  if (data.size() <= length) return 0;
  id = 0;
  for (size_t i = 0; i < length; ++i) id = id << 8 | data[i];
  const size_t rest = read_vint(data.subspan(length), size, &unknown);
  return rest == 0 ? 0 : length + rest;
}

}  // namespace

bool read_ebml_element(ByteSource& source, uint64_t at, uint64_t limit, EbmlElement& e) {
  if (at >= limit) return false;
  uint8_t bytes[kMaxEbmlHeader];
  const size_t n = source.read_at(at, std::span(bytes).first(size_t(std::min<uint64_t>(sizeof bytes, limit - at))));
  const size_t header = read_header({bytes, n}, e.id, e.size, e.unknown);
  e.body = at + header;
  return header != 0;
}

bool EbmlChildren::next() {
  if (broken_ || at_ >= data_.size()) return false;
  uint64_t size = 0;
  bool unknown = false;
  const size_t header = read_header(data_.subspan(at_), id_, size, unknown);
  if (header == 0 || unknown || size > data_.size() - at_ - header) {
    broken_ = true;
    return false;
  }
  body_ = data_.subspan(at_ + header, size_t(size));
  at_ += header + size_t(size);
  return true;
}

uint64_t EbmlChildren::number(uint64_t otherwise) {
  if (body_.empty()) return otherwise;
  if (body_.size() > 8) broken_ = true;
  uint64_t v = 0;
  for (size_t i = 0; i < std::min<size_t>(body_.size(), 8); ++i) v = v << 8 | body_[i];
  return v;
}

double EbmlChildren::real(double otherwise) {
  if (body_.empty()) return otherwise;
  if (body_.size() == 4) return std::bit_cast<float>(uint32_t(number()));
  if (body_.size() == 8) return std::bit_cast<double>(number());
  broken_ = true;
  return otherwise;
}

std::string EbmlChildren::text() const { return std::string(body_.begin(), std::find(body_.begin(), body_.end(), uint8_t(0))); }

// --- The blocks of a track ------------------------------------------------------------------------

int64_t MatroskaSegment::to_ns(int64_t ticks) const { return clamp64(Wide(ticks) * ns_per_tick); }
int64_t MatroskaSegment::to_us(int64_t ticks) const { return clamp64((Wide(to_ns(ticks)) + 500) / 1000); }

bool MatroskaStream::next_block(ByteSource& source, Position& c, MatroskaCursor::Block& block) const {
  int left = kMostElements;
  for (int i = 0; i < kMostSteps; ++i) {
    const Step s = step(source, *segment, c, number, block, left);
    if (s == Step::kOver) return false;
    if (s == Step::kFound && block.track == number) return true;
  }
  c.over = true;
  return false;
}

std::vector<uint8_t> MatroskaStream::first_frame(ByteSource& source, size_t most) const {
  Position start;
  MatroskaCursor::Block block;
  if (!next_block(source, start, block)) return {};
  std::vector<uint8_t> bytes(std::min<size_t>(block.frames[0].size, most));
  bytes.resize(source.read_at(block.frames[0].offset, bytes));
  return bytes;
}

int64_t MatroskaStream::thumbnail_us(ByteSource& source) const {
  Position position;
  MatroskaCursor::Block block;
  int64_t best = 0;
  uint64_t most = 0;
  for (int keys = 0; keys < 20 && next_block(source, position, block);) {
    if (block.key) {
      ++keys;
      uint64_t size = 0;
      for (const MatroskaCursor::Frame& f : block.frames) size += f.size;
      if (size > most) {
        most = size;
        best = block.time_us;
      }
    }
    if (block.time_us > 20'000'000 && most > 0) break;
  }
  return best;
}

// --- Seeking (BlockIterator::seek) ----------------------------------------------------------------

// The position to start from: of this track when it is video, else of the first video track the cue has.
const MatroskaCue* MatroskaStream::find_cue(int64_t time_ns) const {
  const auto& cues = segment->cues;
  // The last cue point before the time, or the first of all; for video, among those of the track. They
  // are taken to be in order.
  const MatroskaCue* best = nullptr;
  for (const MatroskaCue& cue : cues) {
    if (video && cue.track != number) continue;
    if (best && segment->to_ns(clamp64(cue.time)) > time_ns) break;
    if (!best || cue.index != best->index) best = &cue;
  }
  if (video || !best) return best;
  const uint64_t point = best->index;
  for (const uint64_t track : segment->video_tracks) {
    for (const MatroskaCue* cue = best; cue < cues.data() + cues.size() && cue->index == point; ++cue) {
      if (cue->track == track) return cue;
    }
  }
  return nullptr;
}

void MatroskaStream::seek_without_cues(ByteSource& source, MatroskaCursor& c, int64_t time_us) const {
  Position& position = c.position;
  // FindCluster, among those libwebm has loaded: all of them when there are no Cues, else up to where the
  // reading went.
  const uint64_t loaded = segment->has_cues ? position.loaded : std::numeric_limits<uint64_t>::max();
  Position at, found;
  MatroskaCursor::Block block;
  at.loaded = position.loaded;
  int left = kMostElements;
  for (bool more = enter_cluster(source, *segment, at, segment->first_cluster, left); more && (!found.cluster || at.cluster <= loaded);) {
    const auto time = timestamp_of(source, at);
    if (found.cluster && (!time || segment->to_ns(clamp64(*time)) > time_us * 1000)) break;
    found = at;
    left = kMostElements;
    if (!at.open_ended) {
      more = enter_cluster(source, *segment, at, at.end, left);
      continue;
    }
    const uint64_t here = at.cluster;
    while (at.cluster == here && more) {
      left = kMostElements;
      more = step(source, *segment, at, 0, block, left) != Step::kOver;
    }
  }
  position = found;
  position.over = found.cluster == 0;
  if (position.over) return;
  // The first block is looked at without moving on: when it is the one, it is read again behind itself.
  left = kMostElements;
  if (step(source, *segment, position, number, block, left) != Step::kFound) {
    position.over = true;
    return;
  }
  bool late = block.track == number && block.time_us >= time_us;
  if (late && (!video || block.key)) {
    position = found;
    c.next = std::move(block);
    return;
  }
  // The first block from the time on; for video, then the first key one.
  while (block.track != number || !late || (video && !block.key)) {
    if (!next_block(source, position, block)) return;
    late = late || block.time_us >= time_us;
  }
  c.next = std::move(block);
}

void MatroskaStream::seek(ByteSource& source, MatroskaCursor& c, int64_t time_us) const {
  Position& position = c.position;
  const int64_t preroll = segment->seek_preroll_ns;
  // "cannot seek to": the reading goes on.
  if (time_us > std::numeric_limits<int64_t>::max() / 1000 ||
      (preroll < 0 && time_us * 1000 > std::numeric_limits<int64_t>::max() + preroll)) {
    return;
  }
  const int64_t time_ns = time_us * 1000 - preroll;
  const uint64_t loaded = position.loaded;
  c.next.reset();
  if (time_ns <= 0) {
    position = Position{};
    position.loaded = loaded;
    return;
  }
  const MatroskaCue* cue = segment->seek_head && segment->has_cues ? find_cue(time_ns) : nullptr;
  if (!cue) return seek_without_cues(source, c, time_us);

  position = Position{};
  position.over = true;
  EbmlElement e;
  if (cue->cluster >= segment->end - segment->body || cue->block == 0) return;
  const uint64_t at = segment->body + cue->cluster;
  if (!read_ebml_element(source, at, segment->end, e) || e.id != kCluster) return;
  int left = kMostElements;
  if (!enter_cluster(source, *segment, position, at, left)) return;
  position.over = false;
  position.loaded = loaded;
  MatroskaCursor::Block block;
  for (uint64_t i = 1; i < cue->block; ++i) {
    left = kMostElements;
    if (step(source, *segment, position, number, block, left) != Step::kFound) break;  // behind the last: the next cluster
  }
  // The first key block of the video; the first block of the sound that is not before the time.
  while (next_block(source, position, block)) {
    if (video ? !block.key : block.time_us < time_us) continue;
    c.next = std::move(block);
    return;
  }
}

// --- Reading (MatroskaSource) ---------------------------------------------------------------------

bool MatroskaStream::next_frame(ByteSource& source, MatroskaCursor& c, MatroskaCursor::Frame& frame) const {
  if (c.frame >= c.block.frames.size()) {
    c.frame = 0;
    c.block.frames.clear();
    if (c.next) {
      c.block = std::move(*c.next);
      c.next.reset();
    } else if (!next_block(source, c.position, c.block)) {
      c.block.frames.clear();
      return false;
    }
  }
  frame = c.block.frames[c.frame++];
  return true;
}

// The frame behind the header that was stripped from it.
bool MatroskaStream::load(ByteSource& source, const MatroskaCursor::Frame& frame, std::vector<uint8_t>& bytes) const {
  bytes = header;
  bytes.resize(header.size() + frame.size);
  return source.read_at(frame.offset, std::span(bytes).subspan(header.size())) == frame.size;
}

namespace {

// Everything of an MP3 header that must stay the same: MP3Extractor's kMask.
constexpr uint32_t kMp3Mask = 0xfffe0c00;

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// Length-prefixed NAL units behind start codes; false on an empty one, or on bytes left over.
bool to_annex_b(const std::vector<uint8_t>& in, size_t length_size, std::vector<uint8_t>& out) {
  size_t at = 0;
  while (in.size() - at >= length_size) {
    size_t n = 0;
    for (size_t i = 0; i < length_size; ++i) n = n << 8 | in[at + i];
    if (n == 0) return false;
    at += length_size;
    if (n > in.size() - at) return false;
    out.insert(out.end(), {0, 0, 0, 1});
    out.insert(out.end(), in.begin() + ptrdiff_t(at), in.begin() + ptrdiff_t(at + n));
    at += n;
  }
  return at == in.size();
}

}  // namespace

bool MatroskaStream::start(ByteSource& source, MatroskaCursor& cursor) const {
  cursor = MatroskaCursor{};
  // HEVC without its size: AOSP starts it and aborts at the first sample.
  if (kind == Kind::kLengthPrefixed) return nal_length_size >= 0;
  if (kind != Kind::kMp3) return true;
  // findMP3Header: the first header in the frames, one after another.
  uint32_t code = 0;
  MatroskaCursor c;
  MatroskaCursor::Frame frame;
  std::vector<uint8_t> bytes;
  MpegAudioFrame parsed;
  while (next_frame(source, c, frame) && load(source, frame, bytes)) {
    for (const uint8_t b : bytes) {
      code = code << 8 | b;
      if (!parse_mpeg_audio_header(code, parsed)) continue;
      cursor.mp3_header = code;
      return true;
    }
  }
  return false;
}

// mp3FrameRead.
MatroskaStream::Status MatroskaStream::read_mp3(ByteSource& source, MatroskaCursor& c, bool sought, Sample& sample) const {
  std::optional<Status> failure;
  const auto refill = [&] {
    MatroskaCursor::Frame frame;
    c.bytes.clear();
    c.used = 0;
    if (!next_frame(source, c, frame)) failure = Status::kEndOfStream;
    else if (!load(source, frame, c.bytes)) failure = Status::kError;
    if (failure) c.bytes.clear();
    return !failure;
  };
  if (c.bytes.empty() && !refill()) return *failure;
  if (sought) c.mp3_time_us = std::max<int64_t>(0, c.block.time_us);
  // The next header like the first one.
  for (;;) {
    while (c.bytes.size() - c.used >= 4 && (be32(&c.bytes[c.used]) & kMp3Mask) != (c.mp3_header & kMp3Mask)) ++c.used;
    if (c.bytes.size() - c.used >= 4) break;
    if (!refill()) return *failure;
  }
  MpegAudioFrame frame;
  if (!parse_mpeg_audio_header(be32(&c.bytes[c.used]), frame)) return Status::kError;
  // It may go on in the frames that follow.
  std::vector<uint8_t> out;
  out.reserve(frame.size);
  for (;;) {
    const size_t n = std::min(frame.size - out.size(), c.bytes.size() - c.used);
    out.insert(out.end(), c.bytes.begin() + ptrdiff_t(c.used), c.bytes.begin() + ptrdiff_t(c.used + n));
    c.used += n;
    if (out.size() == frame.size) break;
    if (!refill()) return *failure;
  }
  if (c.bytes.size() - c.used < 4) {
    c.bytes.clear();
    c.used = 0;
  }
  sample = Sample{};
  sample.size = frame.size;
  sample.time_us = c.mp3_time_us;
  sample.sync = false;  // it does not say
  sample.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(out));
  c.mp3_time_us = int64_t(uint64_t(c.mp3_time_us) + frame.size * uint64_t(8000) / frame.bitrate);
  return Status::kOk;
}

MatroskaStream::Status MatroskaStream::read(ByteSource& source, MatroskaCursor& c, int64_t seek_us, Sample& sample) const {
  if (seek_us >= 0) {
    c.block.frames.clear();
    c.frame = 0;
    c.bytes.clear();
    c.used = 0;
    seek(source, c, seek_us);
  }
  if (kind == Kind::kMp3) return read_mp3(source, c, seek_us >= 0, sample);
  MatroskaCursor::Frame frame;
  if (!next_frame(source, c, frame)) return Status::kEndOfStream;
  sample = Sample{};
  sample.offset = frame.offset;
  sample.size = frame.size;
  sample.time_us = c.block.time_us;
  sample.sync = c.block.key;
  const bool length_prefixed = kind == Kind::kLengthPrefixed && nal_length_size > 0;
  if (header.empty() && !length_prefixed && kind != Kind::kVorbis && kind != Kind::kBigEndian16) return Status::kOk;

  std::vector<uint8_t> bytes;
  if (!load(source, frame, bytes)) return Status::kError;
  if (length_prefixed) {
    std::vector<uint8_t> annex_b;
    if (!to_annex_b(bytes, size_t(nal_length_size), annex_b)) return Status::kError;
    bytes = std::move(annex_b);
  } else if (kind == Kind::kBigEndian16) {
    for (size_t i = 0; i + 1 < bytes.size(); i += 2) std::swap(bytes[i], bytes[i + 1]);
  } else if (kind == Kind::kVorbis) {
    // kKeyValidSamples, which NuMediaExtractor puts behind the packet; -1 when there is none.
    int32_t valid = -1;
    if (duration_us > sample.time_us) valid = int32_t(clamp64((Wide(duration_us) - sample.time_us) * sample_rate / 1000000));
    for (int shift = 0; shift < 32; shift += 8) bytes.push_back(uint8_t(uint32_t(valid) >> shift));
  }
  sample.size = uint32_t(bytes.size());
  sample.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
  return Status::kOk;
}

}  // namespace aa::bridge::media
