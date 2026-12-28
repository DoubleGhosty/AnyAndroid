#pragma once
// c2.android.vp8.decoder and c2.android.vp9.decoder: C2SoftVpxDec of AOSP at android-17.0.0_r1
// (media/codec2/components/vpx/C2SoftVpxDec.cpp) on AOSP's libvpx (runtime/third_party/libvpx).
//
// As there:
// - an input is a frame, or a VP9 superframe; it gives one picture at most, at its own time (a frame
//   that is not shown gives none);
// - VP9's codec config is not looked at, VP8's goes to the decoder as if it were a frame;
// - VP9 in 4:2:0 only, of 8 or 10 bits: a picture of another kind, or a frame that cannot be decoded,
//   is an error, until a flush;
// - the bitstream's colours are not looked at: the container's stand.
#include <memory>

#include "framework-bridge/media_codec_mf.h"

namespace aa::bridge::media {

std::unique_ptr<Decoder> create_vpx_decoder(const CodecConfig& config);  // null when libvpx does not start

}  // namespace aa::bridge::media
