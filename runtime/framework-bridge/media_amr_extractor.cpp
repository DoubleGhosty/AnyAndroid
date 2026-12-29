// AMRExtractor (media_amr.h).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_amr.h"

namespace aa::bridge::media {

namespace {

constexpr int64_t kFrameUs = 20000;
constexpr size_t kFramesPerOffset = 50;
constexpr size_t kLongestFrame = 61;

// The frames' first bytes, read 4 KiB at a time: a file can hold nothing but frames of one byte.
class HeaderReader {
 public:
  explicit HeaderReader(ByteSource& source) : source_(source) {}
  // The byte at `offset`, or null at the end of the file.
  const uint8_t* at(uint64_t offset) {
    if (offset < start_ || offset - start_ >= size_) {
      start_ = offset;
      size_ = source_.read_at(offset, block_);
      if (size_ == 0) return nullptr;
    }
    return block_ + (offset - start_);
  }

 private:
  ByteSource& source_;
  uint8_t block_[4096];
  uint64_t start_ = 0;
  size_t size_ = 0;
};

}  // namespace

size_t amr_frame_size(bool wide, uint8_t header) {
  // Speech, comfort noise, types that do not exist (0), then those that are a header alone.
  static constexpr uint8_t kNarrow[16] = {13, 14, 16, 18, 20, 21, 27, 32, 6, 7, 6, 6, 0, 0, 0, 1};
  static constexpr uint8_t kWide[16] = {18, 24, 33, 37, 41, 47, 51, 59, 61, 6, 0, 0, 0, 0, 1, 1};
  return (wide ? kWide : kNarrow)[header >> 3 & 15];
}

bool is_amr(std::span<const uint8_t, 9> head) {
  return std::memcmp(head.data(), "#!AMR\n", 6) == 0 || std::memcmp(head.data(), "#!AMR-WB\n", 9) == 0;
}

bool open_amr(ByteSource& source, Container& out, std::string* error) {
  std::string ignored;
  if (!error) error = &ignored;
  uint8_t head[9];
  if (source.read_at(0, head) < sizeof head || !is_amr(head)) {
    *error = "ce n'est pas un fichier AMR";
    return false;
  }
  auto stream = std::make_shared<AmrStream>();
  stream->wide_ = head[5] == '-';
  // Every frame counts, a last one that is cut too.
  HeaderReader headers(source);
  const uint64_t end = source.size();
  size_t frames = 0;
  for (uint64_t offset = stream->magic_size(); offset < end; ++frames) {
    const uint8_t* header = headers.at(offset);
    if (!header) break;
    const size_t size = amr_frame_size(stream->wide_, *header);
    if (size == 0) {
      *error = "trame AMR d'un type inconnu";
      return false;
    }
    if (frames % kFramesPerOffset == 0) stream->offsets_.push_back(offset);
    offset += size;
  }
  Track track;
  track.mime = stream->wide_ ? "audio/amr-wb" : "audio/3gpp";
  track.audio = true;
  Format& f = track.format;
  f.set_string("mime", track.mime);
  f.set_int32("track-id", 1);  // NuMediaExtractor::getTrackFormat: index + 1
  f.set_int32("channel-count", 1);
  f.set_int32("sample-rate", stream->wide_ ? 16000 : 8000);
  f.set_int64("durationUs", int64_t(frames) * kFrameUs);
  out.format.set_string("mime", stream->wide_ ? "audio/amr-wb" : "audio/amr");
  track.amr = std::move(stream);
  out.tracks.push_back(std::move(track));
  return true;
}

AmrStream::Status AmrStream::read(ByteSource& source, AmrCursor& cursor, int64_t seek_us, SeekMode mode, Sample& sample) const {
  if (seek_us >= 0 && !offsets_.empty()) {
    int64_t frame = seek_us / kFrameUs;
    const int64_t past = seek_us % kFrameUs;
    if ((mode == SeekMode::kNextSync && past > 0) || (mode == SeekMode::kClosestSync && past >= kFrameUs / 2)) ++frame;
    cursor.time_us = frame * kFrameUs;
    const size_t index = size_t(std::min<uint64_t>(uint64_t(frame) / kFramesPerOffset, offsets_.size() - 1));
    cursor.offset = offsets_[index];
    for (uint64_t left = uint64_t(frame) - index * kFramesPerOffset; left > 0; --left) {
      uint8_t header;
      if (source.read_at(cursor.offset, std::span(&header, 1)) < 1) return Status::kEndOfStream;
      const size_t size = amr_frame_size(wide_, header);
      if (size == 0) return Status::kError;
      cursor.offset += size;
    }
  }
  uint8_t bytes[kLongestFrame];
  const size_t n = source.read_at(cursor.offset, bytes);
  if (n == 0) return Status::kEndOfStream;
  const size_t size = amr_frame_size(wide_, bytes[0]);
  if ((bytes[0] & 0x83) != 0 || size == 0) return Status::kError;  // the padding bits are zero
  if (n < size) {
    cursor.offset += n;  // a cut frame ends the stream
    return Status::kEndOfStream;
  }
  sample = Sample{};
  sample.offset = cursor.offset;
  sample.size = uint32_t(size);
  sample.time_us = cursor.time_us;
  cursor.offset += size;
  cursor.time_us += kFrameUs;
  return Status::kOk;
}

}  // namespace aa::bridge::media
