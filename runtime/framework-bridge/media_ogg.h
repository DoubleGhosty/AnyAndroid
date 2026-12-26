#pragma once
// Ogg for MediaExtractor (media_extractor.h): OggExtractor of AOSP at android-17.0.0_r1
// (media/module/extractors/ogg/OggExtractor.cpp), Vorbis and Opus.
//
// The first page is read, the headers' packets, then the header of every page, for the duration and
// the table of positions (512 entries at most). The packets are read as they are asked for: one
// can span pages, so a Sample holds its bytes. A Vorbis one ends, as NuMediaExtractor hands it
// over, with the samples of its page as an int32 (the first packet of a page: C2SoftVorbisDec
// cuts the stream's end by it) or -1.
//
// As there: the pages' checksums, serial numbers and sequence are not looked at, a seek goes to the
// page the table gives whatever its mode, and an Ogg file that is neither Vorbis nor Opus (FLAC,
// Theora) opens without a track.
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "framework-bridge/media_extractor.h"
#include "framework-bridge/media_vorbis.h"

namespace aa::bridge::media {

// The one track of an Ogg file: MyVorbisExtractor or MyOpusExtractor, but for where it stands
// (OggCursor).
class OggStream {
 public:
  enum class Codec { kVorbis, kOpus };
  enum class Status { kOk, kEndOfStream, kError };

  explicit OggStream(Codec codec) : codec_(codec) {}

  const OggCursor& start() const { return start_; }
  // The packet at `cursor`, which moves past it, or first where `seek_us` leads (negative: no seek).
  Status read(ByteSource& source, OggCursor& cursor, int64_t seek_us, Sample& sample) const;

 private:
  friend bool open_ogg(ByteSource& source, Container& out, std::string* error);

  struct Packet {
    std::vector<uint8_t> bytes;
    std::optional<int32_t> valid_samples;
    std::optional<int64_t> time_us;
  };
  struct Position {
    int64_t page = 0;
    int64_t time_us = 0;
  };

  bool init(ByteSource& source, Format& format, Format& metadata);
  bool verify_header(size_t index, const std::vector<uint8_t>& packet, ByteSource& source, Format& format, Format& metadata);
  void set_channel_mask(int32_t channels, Format& format, const Format& metadata) const;
  void build_table(ByteSource& source);
  int64_t time_of(uint64_t granule) const;
  bool seek_to_time(ByteSource& source, OggCursor& cursor, int64_t time_us) const;
  bool seek_to_offset(ByteSource& source, OggCursor& cursor, int64_t offset) const;
  Status next_packet(ByteSource& source, OggCursor& cursor, bool vorbis_times, Packet& packet) const;
  Status next_opus_packet(ByteSource& source, OggCursor& cursor, Packet& packet) const;

  Codec codec_;
  OggCursor start_;  // behind the headers
  int64_t first_data_ = -1;
  std::vector<Position> table_;
  VorbisInfo vorbis_;
  uint16_t codec_delay_ = 0;  // Opus
};

// OggExtractor's sniffing and constructor. False with the reason (French) when the source is not Ogg.
bool open_ogg(ByteSource& source, Container& out, std::string* error);

}  // namespace aa::bridge::media
