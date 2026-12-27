#pragma once
// c2.android.opus.decoder: C2SoftOpusDec of AOSP at android-17.0.0_r1
// (media/codec2/components/opus/C2SoftOpusDec.cpp, media/libstagefright/foundation/OpusHeader.cpp) on
// AOSP's libopus (runtime/third_party/libopus). The packets of a stream of 1 to 8 channels, always
// decoded at 48 kHz in 16 bits; the extractors (Ogg: media_ogg.h) hand them over.
//
// As there:
// - the first three buffers are the OpusHead (csd-0), the codec delay and the seek pre-roll (csd-1 and
//   csd-2: nanoseconds, a little-endian 64-bit integer each), whatever their flags; one buffer may hold
//   all three, each behind a marker and its length ("AOPUSHDR", "AOPUSDLY", "AOPUSPRL");
// - the delay is dropped from the start of the stream and in front of any packet at time 0, the
//   pre-roll after a flush; OpusHead's own pre-skip is not looked at;
// - the times go on from the first packet's, by the samples that came out, so that they do not count
//   those dropped; nothing is cut at the end of the stream, whose last page may ask for it;
// - a packet that cannot be decoded is an error, for good, even behind a flush.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

#include "framework-bridge/media_codec_mf.h"

namespace aa::bridge::media {

// OpusHeader.
struct OpusHeader {
  int32_t channels = 0;
  int32_t streams = 0, coupled = 0;
  int16_t gain = 0;  // in 256ths of a dB
  uint8_t map[8] = {};
};
// ParseOpusHeader: false when the OpusHead is broken or has more than 8 channels.
bool parse_opus_header(std::span<const uint8_t> data, OpusHeader& header);

// GetOpusHeaderBuffers: where the parts of csd-0 are.
struct OpusConfig {
  std::span<const uint8_t> head;
  std::optional<uint64_t> codec_delay_ns, seek_preroll_ns;
};
bool split_opus_config(std::span<const uint8_t> data, OpusConfig& config);

std::unique_ptr<Decoder> create_opus_decoder(const CodecConfig& config);

}  // namespace aa::bridge::media
