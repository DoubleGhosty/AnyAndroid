#pragma once
// The ID3 tags of a file (MP3, the ID32 box of MP4), after media/module/id3/ID3.cpp at android-17.0.0_r1:
// version 2 (2.2, 2.3, 2.4) at its beginning, else version 1 at its end.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

class Id3 {
 public:
  // False when the source has no tag that can be read.
  bool parse(ByteSource& source, bool ignore_v1);

  // The value of the comment described as `description`, whatever its language. Only in the 8-bit
  // encodings: a UTF-16 one starts after the three letters of the language, which ID3::Iterator
  // reads as part of it, so that MP3Extractor never recognises it.
  std::optional<std::string> comment(const char* description) const;

  // Iterator::getString of the first frame called `id` ("TIT2", or "TT2" for versions 2.2 and 1); nothing without
  // one. Its 8-bit text is as stored, whatever it says of its encoding: media_tag_encoding.h finds it out.
  std::optional<std::string> text(const char* id) const;

  // getAlbumArt: the first picture; empty without one.
  std::span<const uint8_t> album_art() const;

 private:
  struct Frame {
    const char* id = nullptr;  // not terminated
    std::span<const uint8_t> body;
    size_t offset = 0;  // version 1: where it stands
  };
  size_t id_size() const { return version_ == 2 || version_ == 1 ? 3 : 4; }
  // The frame at `at`, which moves behind it; compressed and encrypted ones are passed over.
  bool next(size_t& at, Frame& frame) const;
  bool find(const char* id, Frame& frame) const;
  bool parse_v2(ByteSource& source);
  bool parse_v1(ByteSource& source);
  bool clean_frames(bool plain_sizes, bool unsynchronized, std::vector<uint8_t>& out) const;

  int version_ = 0;    // 1 to 4
  bool track_ = false;  // version 1.1: its comment ends with the track's number
  size_t first_ = 0;   // the first frame, after an extended header
  std::vector<uint8_t> data_;
};

// MP3Extractor::getMetaData and MPEG4Extractor::parseID3v2MetaData: the tags under their MediaFormat keys (title,
// artist, album, albumart...). `keep`: a text that is already there stays.
void add_id3_metadata(const Id3& tags, Format& metadata, bool keep);

}  // namespace aa::bridge::media
