#pragma once
// What a track's codec configuration becomes in its MediaFormat (convertMetaDataToMessage,
// media/libstagefright/Utils.cpp at android-17.0.0_r1), for the containers of media_extractor.h and
// media_matroska.h.
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

// ABitReader; zeros behind the end.
class BitReader {
 public:
  explicit BitReader(std::span<const uint8_t> data) : data_(data) {}
  size_t left() const { return pos_ >= data_.size() * 8 ? 0 : data_.size() * 8 - pos_; }
  uint32_t get(size_t n) {
    uint32_t v = 0;
    for (size_t i = 0; i < n; ++i) {
      uint32_t bit = 0;
      if (pos_ < data_.size() * 8) bit = (data_[pos_ / 8] >> (7 - pos_ % 8)) & 1;
      ++pos_;
      v = v << 1 | bit;
    }
    return v;
  }
  void skip(size_t n) { pos_ += n; }

 private:
  std::span<const uint8_t> data_;
  size_t pos_ = 0;
};

// An avcC: csd-0 and csd-1 (each parameter set after a start code), profile and level. False when it
// is broken, and getTrackFormat fails.
bool set_avc_config(const std::vector<uint8_t>& avcc, Format& f);
// An hvcC: csd-0, profile and level.
bool set_hevc_config(const std::vector<uint8_t>& hvcc, Format& f);
// The profile and level a vpcC (as MakeVP9CodecPrivateFromVpcC and the first frame give it) or a CodecPrivate
// of VP9 says (parseVp9ProfileLevelFromCsd), and an av1C (parseAV1ProfileLevelFromCsd). After the
// colours: HDR10 has profiles of its own.
void set_vp9_profile(const std::vector<uint8_t>& csd, Format& f);
void set_av1_profile(const std::vector<uint8_t>& csd, Format& f);
// The same for a HEVC track: Main 10 becomes HEVCProfileMain10HDR10.
void set_hevc_hdr10(Format& f);
// The profile and level behind an MPEG-4 csd-0's visual_object_sequence_start_code.
void set_mpeg4_profile(const std::vector<uint8_t>& csd, Format& f);
// convertIsoColorAspectsToPlatformAspects into "color-range", "color-standard" and "color-transfer".
void set_colors(int primaries, int transfer, int matrix, bool full_range, Format& f);
// The profile an AudioSpecificConfig says.
void set_aac_profile(const std::vector<uint8_t>& csd, Format& f);

// reassembleESDS's fixed DecoderConfigDescriptor values: what a csd-0 alone becomes.
constexpr uint32_t kReassembledEsdsBitrate = 0xfa00;

}  // namespace aa::bridge::media
