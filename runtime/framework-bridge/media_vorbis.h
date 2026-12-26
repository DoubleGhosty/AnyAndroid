#pragma once
// Vorbis for the Ogg extractor (media_ogg.h) and for MediaCodec (media_codec_mf.h), on Tremolo
// (runtime/third_party/tremolo, AOSP's libvorbisidec).
//
// - VorbisInfo: the identification and setup headers, unpacked by Tremolo. What it takes on trust
//   is checked first: a setup header of a few bytes can announce 256 codebooks of eight million
//   entries, tens of megabytes each. Those of a real encoder have some thousands.
// - parse_vorbis_comments and add_vorbis_comment: the comment header, and parseVorbisComment of
//   media/module/metadatautils/MetaDataUtils.cpp (android-17.0.0_r1).
// - The decoder is C2SoftVorbisDec (media/codec2/components/vorbis): it takes the headers and the
//   packets with the four bytes NuMediaExtractor puts behind them. It does not need Media
//   Foundation.
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_extractor.h"

struct vorbis_info;

namespace aa::bridge::media {

class VorbisInfo {
 public:
  VorbisInfo();
  ~VorbisInfo();
  VorbisInfo(const VorbisInfo&) = delete;
  VorbisInfo& operator=(const VorbisInfo&) = delete;

  // The bodies of the headers of type 1 and 5, behind their seven bytes of type and "vorbis"; the
  // books after the identification. False when they are broken: nothing else may be asked then.
  bool unpack_info(std::span<const uint8_t> body);
  bool unpack_books(std::span<const uint8_t> body);

  uint32_t sample_rate() const;
  int32_t channels() const;
  uint32_t nominal_bitrate() const;
  // approxBitrate: the nominal one, else the middle of the limits.
  uint64_t approximate_bitrate() const;
  // vorbis_packet_blocksize: negative for a packet that is not sound. Needs the books.
  int32_t packet_block_size(std::span<const uint8_t> packet) const;

  vorbis_info* get() const { return info_.get(); }

 private:
  std::unique_ptr<vorbis_info> info_;
};

// Whether `packet` is a Vorbis header of that type (1, 3 or 5).
bool is_vorbis_header(std::span<const uint8_t> packet, uint8_t type);

// Each comment ("TAG=value") behind the vendor's name; false when the header is broken, which may
// show after some of them. `framing`: a set bit must follow them (Vorbis; Opus has none).
bool parse_vorbis_comments(std::span<const uint8_t> body, bool framing, const std::function<void(const std::string&)>& each);

// The key of a file's metadata a comment gives, if any.
void add_vorbis_comment(Format& metadata, const std::string& comment);

// c2.android.vorbis.decoder.
std::unique_ptr<Decoder> create_vorbis_decoder(const CodecConfig& config);

}  // namespace aa::bridge::media
