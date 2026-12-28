#pragma once
// What an MP4, M4A, 3GP or MOV file says of itself, after MPEG4Extractor.cpp at android-17.0.0_r1
// (parseITunesMetaData, parse3GPPMetaData, parseID3v2MetaData, parseQTMetaKey and parseQTMetaVal, and the
// boxes mvhd, covr and ©xyz of parseChunk): the tags of moov/udta/meta/ilst, those of 3GPP, an ID32 box,
// the place and the date of the recording, under the MediaFormat keys the extractor gives them.
//
// A box that is not what it should be is ERROR_MALFORMED there, and so is the whole file: the functions
// that say so return false.
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

class Mp4Tags {
 public:
  explicit Mp4Tags(Format& metadata) : metadata_(metadata) {}

  // The data box of `tag` (©nam, trkn, gnre...) in ilst.
  bool itunes(uint32_t tag, std::span<const uint8_t> data);
  // covr: the picture behind the header of its first data box.
  bool cover(std::span<const uint8_t> body);
  // titl, perf, auth, gnre, albm and yrrc.
  bool third_generation(uint32_t tag, std::span<const uint8_t> body);
  // ©xyz: "+48.8577+002.2950/" (ISO 6709).
  bool location(std::span<const uint8_t> body);
  bool id32(std::span<const uint8_t> body);
  // mvhd's creation time, in seconds since 1904.
  void date(uint64_t created);
  // QuickTime's names (moov/meta/keys), and the value of the `id`th (moov/meta/ilst).
  bool keys(std::span<const uint8_t> body);
  bool key_value(uint32_t id, std::span<const uint8_t> body);

 private:
  Format& metadata_;
  std::vector<std::string> keys_;  // by number, from 1
};

}  // namespace aa::bridge::media
