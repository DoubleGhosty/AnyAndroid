// FLACExtractor (media_flac.h).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "common/hash.h"
#include "framework-bridge/media_flac.h"
#include "framework-bridge/media_vorbis.h"

namespace aa::bridge::media {

namespace {

constexpr uint32_t kMaxBlocks = 65536;            // metadata blocks: a file of nothing else
constexpr uint32_t kSeekPoint = 18;               // bytes of a point of the SEEKTABLE block (8.5)
constexpr size_t kMinWindow = 16 * 1024;          // what a frame is first looked for in
constexpr size_t kMaxWindow = 4 * 1024 * 1024;    // more than the largest one, verbatim, of 8 channels of 32 bits
constexpr uint64_t kMaxEffort = 16 * 1024 * 1024;  // bytes and samples of what looked like frames and was none

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// The bytes at `at`, `want` of them at least unless the file ends before.
std::span<const uint8_t> view(ByteSource& source, FlacCursor& c, uint64_t at, size_t want) {
  const uint64_t size = source.size();
  if (at >= size) return {};
  want = size_t(std::min<uint64_t>(want, size - at));
  if (at < c.window_offset || at - c.window_offset > c.window.size() || c.window.size() - size_t(at - c.window_offset) < want) {
    c.window.resize(size_t(std::min<uint64_t>(uint64_t(want) * 2, size - at)));
    c.window_offset = at;
    c.window.resize(std::min(source.read_at(at, c.window), c.window.size()));
  }
  return std::span<const uint8_t>(c.window).subspan(size_t(at - c.window_offset));
}

// The PICTURE block (RFC 9639, 8.8): its picture, or nothing when a length is wrong.
std::span<const uint8_t> picture_data(std::span<const uint8_t> b) {
  size_t at = 4;  // the type
  const auto skip = [&](size_t more) {  // a length, what has it, and `more`
    if (b.size() < at + 4) return false;
    const uint32_t n = be32(&b[at]);
    at += 4;
    if (n > b.size() - at || more > b.size() - at - n) return false;
    at += n + more;
    return true;
  };
  if (!skip(0) || !skip(16) || b.size() < at + 4) return {};  // MIME type; description, then sizes and colours
  const uint32_t n = be32(&b[at]);
  at += 4;
  if (n > b.size() - at) return {};
  return b.subspan(at, n);
}

}  // namespace

bool FlacStream::next(ByteSource& source, FlacCursor& c, uint64_t& effort, FlacFrame& frame) const {
  if (c.state != FlacCursor::State::kSearch) return false;
  c.offset = std::max(c.offset, first_frame_);
  const size_t least = std::clamp<size_t>(info_.max_frame, kMinWindow, kMaxWindow);
  size_t want = least;
  for (;;) {
    const auto data = view(source, c, c.offset, want);
    if (data.empty()) break;
    if (const size_t skip = next_flac_sync(data, 0); skip != 0) {
      c.offset += skip;
      want = least;
      continue;
    }
    const FlacResult result = decode_flac_frame(data, info_, frame);
    if (result == FlacResult::kFrame) {
      frame.offset = c.offset;
      c.offset += frame.size;
      c.samples = frame.first + frame.block;
      c.channels = frame.channels;
      c.bits = frame.bits;
      return true;
    }
    if (result != FlacResult::kNoFrame && data.size() >= want && want < kMaxWindow) {
      want = std::min(std::max(want, data.size()) * 2, kMaxWindow);
      if (want > data.size()) continue;
    }
    if (result == FlacResult::kCutHeader) break;
    effort += 64 + frame.size + uint64_t(frame.channels) * frame.block;
    if (effort > kMaxEffort) break;
    want = least;
    c.offset += frame.resume;
  }
  c.state = FlacCursor::State::kEndOfStream;
  return false;
}

bool FlacStream::next(ByteSource& source, FlacCursor& cursor, FlacFrame& frame) const {
  uint64_t effort = 0;
  if (!next(source, cursor, effort, frame)) return false;
  if (cursor.last.misses(frame)) {
    cursor.state = FlacCursor::State::kDead;  // the second block written in one call
    return false;
  }
  cursor.last.keep(frame);
  return true;
}

// Its arithmetic is libFLAC's: which frames of a broken file it meets depends on it.
bool FlacStream::seek(ByteSource& source, FlacCursor& c, uint64_t target, FlacFrame& frame) const {
  const auto fail = [&] {
    c.state = FlacCursor::State::kDead;
    return false;
  };
  const uint32_t channels = c.channels ? c.channels : info_.channels, bits = c.bits ? c.bits : info_.bits;
  uint32_t per_frame = info_.max_frame > 0 ? (info_.max_frame + info_.min_frame) / 2 + 1
                       : info_.min_block == info_.max_block && info_.min_block > 0 ? info_.min_block * channels * bits / 8 + 64
                                                                                   : 4096 * channels * bits / 8 + 64;
  uint64_t low = first_frame_, low_sample = 0, high = source.size(), high_sample = info_.total > 0 ? info_.total : target;
  if (c.state == FlacCursor::State::kSearch && c.samples != 0) {
    if (target < c.samples) high = c.offset, high_sample = c.samples;
    else low = c.offset, low_sample = c.samples;
  }
  if (!seek_table_.empty()) {
    const auto usable = [&](const SeekPoint& p) { return p.sample != UINT64_MAX && p.samples > 0 && (info_.total == 0 || p.sample < info_.total); };
    const auto below = std::find_if(seek_table_.rbegin(), seek_table_.rend(), [&](const SeekPoint& p) { return usable(p) && p.sample <= target; });
    const auto above = std::find_if(seek_table_.begin(), seek_table_.end(), [&](const SeekPoint& p) { return usable(p) && p.sample > target; });
    const uint64_t new_low = below != seek_table_.rend() ? first_frame_ + below->offset : low;
    const uint64_t new_high = above != seek_table_.end() ? first_frame_ + above->offset : high;
    if (new_high >= new_low) {
      low = new_low, high = new_high;
      if (below != seek_table_.rend()) low_sample = below->sample;
      if (above != seek_table_.end()) high_sample = above->sample;
    }
  }
  if (high_sample == low_sample) {
    if (info_.total != 0) return fail();
    ++high_sample;
  }
  uint64_t effort = 0;
  for (bool first = true, from_low = false;;) {
    if (low_sample >= high_sample || low > high || high >= uint64_t(INT64_MAX) || target > high_sample) return fail();
    auto at = int64_t(low);
    if (!from_low) {
      at += int64_t(double(target - low_sample) / double(high_sample - low_sample) * double(high - low)) - int64_t(per_frame);
    }
    if (at >= int64_t(high)) at = int64_t(high) - 1;
    at = std::max(at, int64_t(low));
    // FLAC__stream_decoder_flush.
    c.state = FlacCursor::State::kSearch;
    c.offset = uint64_t(at);
    c.samples = 0;
    c.last = {};
    if (!next(source, c, effort, frame)) {
      if (from_low || effort > kMaxEffort) return fail();
      from_low = true;
      continue;
    }
    from_low = false;
    c.last.keep(frame);
    if (frame.first <= target && target - frame.first < frame.block) return true;
    // Every step costs something, so that numbers in no order do not make it go on.
    effort += 4096 + frame.size + uint64_t(frame.channels) * frame.block / 8;
    if (effort > kMaxEffort) return fail();
    const uint64_t behind = frame.first + frame.block;
    if (behind >= high_sample && !first) {
      if (at == int64_t(low)) return fail();
      per_frame = per_frame > high - low ? uint32_t(high - low) : per_frame ? per_frame * 2 : 16;
      continue;
    }
    first = false;
    if (frame.first < low_sample) return fail();
    if (target < frame.first) high_sample = behind, high = c.offset;
    else low_sample = behind, low = c.offset;
    per_frame = uint32_t(2 * (c.offset - uint64_t(at)) / 3 + 16);
  }
}

FlacStream::Status FlacStream::read(ByteSource& source, FlacCursor& cursor, int64_t seek_us, Sample& sample) const {
  FlacFrame frame;
  if (seek_us >= 0) {
    // seekTimeUs * rate / 1000000, without its overflow.
    const uint64_t us = uint64_t(seek_us), rate = info_.sample_rate;
    const uint64_t target = std::min(us / 1000000 * rate + us % 1000000 * rate / 1000000, info_.total);
    if (cursor.state == FlacCursor::State::kDead || (info_.total != 0 && target == info_.total) || !seek(source, cursor, target, frame)) {
      return Status::kEndOfStream;
    }
    if (target > frame.first) {
      // FLAC__stream_decoder_seek_absolute gives the frame from that very sample on.
      const auto skipped = uint32_t(target - frame.first), left = frame.block - skipped;
      std::vector<int32_t> rest;
      rest.reserve(size_t(left) * frame.channels);
      for (uint32_t c = 0; c < frame.channels; ++c) {
        const auto from = frame.samples.begin() + ptrdiff_t(size_t(frame.block) * c + skipped);
        rest.insert(rest.end(), from, from + ptrdiff_t(left));
      }
      frame.samples = std::move(rest);
      frame.block = left;
      frame.first = target;
      cursor.last.keep(frame);
    }
  } else if (!next(source, cursor, frame)) {
    return Status::kEndOfStream;
  }
  // readBuffer gives nothing for a frame that is not what STREAMINFO says; the decoder is behind it.
  if (!flac_frame_fits(frame, info_)) return Status::kEndOfStream;
  const uint64_t first = frame.first;
  auto pcm = std::make_shared<const std::vector<uint8_t>>(flac_pcm(frame, false));
  sample = Sample{};
  sample.offset = frame.offset;
  sample.size = uint32_t(pcm->size());
  sample.time_us = int64_t(first / info_.sample_rate * 1000000 + first % info_.sample_rate * 1000000 / info_.sample_rate);
  sample.bytes = std::move(pcm);
  return Status::kOk;
}

bool is_flac(const uint8_t* head) {
  static constexpr uint8_t kStreamInfo[] = {0, 0, 0x22};
  return std::memcmp(head, "fLaC", 4) == 0 && (head[4] & 0x7F) == 0 && std::memcmp(head + 5, kStreamInfo, 3) == 0;
}

bool open_flac(ByteSource& source, uint64_t offset, Container& out, std::string* error) {
  const auto refuse = [&](std::string why) {
    if (error) *error = std::move(why);
    return false;
  };
  uint8_t head[8 + 34];
  if (source.read_at(offset, head) != sizeof head || !is_flac(head)) return refuse("ce n'est pas un fichier FLAC");
  auto stream = std::make_shared<FlacStream>();
  FlacInfo& info = stream->info_;
  info = parse_flac_info(head + 8);
  if (!flac_bits_allowed(info.bits)) return refuse("fichier FLAC de " + std::to_string(info.bits) + " bits, non pris en charge");
  if (info.sample_rate < 8000 || info.sample_rate > 192000) {
    return refuse("fichier FLAC à " + std::to_string(info.sample_rate) + " Hz, non pris en charge");
  }
  // The other metadata blocks, up to the one that says it is the last.
  bool last = head[4] & 0x80;
  uint64_t at = offset + sizeof head;
  for (uint32_t blocks = 1; !last; ++blocks) {
    uint8_t h[4];
    if (blocks == kMaxBlocks || source.read_at(at, h) != sizeof h) return refuse("métadonnées du fichier FLAC tronquées");
    at += sizeof h;
    last = h[0] & 0x80;
    const uint32_t type = h[0] & 0x7F, size = uint32_t(h[1]) << 16 | uint32_t(h[2]) << 8 | h[3];
    if (at > source.size() || size > source.size() - at) return refuse("métadonnées du fichier FLAC tronquées");
    if (type == 3) {  // SEEKTABLE
      if (size % kSeekPoint != 0) return refuse("table de recherche du fichier FLAC invalide");
      std::vector<uint8_t> body(size);
      if (source.read_at(at, body) != body.size()) return refuse("métadonnées du fichier FLAC illisibles");
      stream->seek_table_.clear();
      for (size_t i = 0; i < size; i += kSeekPoint) {
        const uint8_t* p = &body[i];
        stream->seek_table_.push_back({uint64_t(be32(p)) << 32 | be32(p + 4), uint64_t(be32(p + 8)) << 32 | be32(p + 12), uint32_t(p[16]) << 8 | p[17]});
      }
    } else if (type == 4 || type == 6) {
      std::vector<uint8_t> body(size);
      if (source.read_at(at, body) != body.size()) return refuse("métadonnées du fichier FLAC illisibles");
      if (type == 4) {
        parse_vorbis_comments(body, false, [&](const std::string& comment) { add_vorbis_comment(out.metadata, comment); });
      } else if (const auto picture = picture_data(body); !picture.empty()) {
        out.metadata.set_buffer("albumart", {picture.begin(), picture.end()});
      }
    }
    at += size;
  }
  stream->first_frame_ = at;

  Track track;
  track.mime = "audio/raw";
  track.audio = true;
  Format& f = track.format;
  f.set_string("mime", track.mime);
  f.set_int32("channel-count", int32_t(info.channels));
  f.set_int32("sample-rate", int32_t(info.sample_rate));
  f.set_int32("bits-per-sample", int32_t(info.bits));
  f.set_int64("durationUs", int64_t(info.total * 1000000 / info.sample_rate));  // 36 bits and 20
  f.set_int32("max-input-size", int32_t(info.max_block * info.channels * 2));
  f.set_int32("pcm-encoding", 2);  // kAudioEncodingPcm16bit
  track.flac = std::move(stream);
  out.format.set_string("mime", "audio/flac");
  out.tracks.push_back(std::move(track));
  return true;
}

std::optional<bool> flac_md5_matches(ByteSource& source, const Track& track) {
  if (!track.flac) return std::nullopt;
  const FlacInfo& info = track.flac->info();
  if (std::all_of(info.md5.begin(), info.md5.end(), [](uint8_t b) { return b == 0; })) return std::nullopt;
  // 8.2: the samples interleaved, signed and little-endian, in whole bytes.
  hash::Digest digest(hash::Algorithm::kMd5);
  const uint32_t width = (info.bits + 7) / 8;
  FlacCursor cursor;
  FlacFrame frame;
  std::vector<uint8_t> bytes;
  while (track.flac->next(source, cursor, frame)) {
    bytes.clear();
    for (uint32_t i = 0; i < frame.block; ++i) {
      for (uint32_t c = 0; c < frame.channels; ++c) {
        const auto v = uint32_t(frame.samples[size_t(frame.block) * c + i]);
        for (uint32_t b = 0; b < width; ++b) bytes.push_back(uint8_t(v >> (8 * b)));
      }
    }
    digest.update(bytes);
  }
  const std::vector<uint8_t> md5 = digest.finish();
  return std::equal(md5.begin(), md5.end(), info.md5.begin(), info.md5.end());
}

}  // namespace aa::bridge::media
