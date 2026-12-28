#pragma once
// c2.android.mpeg4.decoder and c2.android.h263.decoder: C2SoftMpeg4Dec of AOSP at android-17.0.0_r1
// (media/codec2/components/mpeg4_h263/C2SoftMpeg4Dec.cpp) on AOSP's m4v_h263 decoder
// (runtime/third_party/libm4vh263).
//
// As there:
// - an input is a picture, and gives one at once: what is left behind it is not looked at;
// - MPEG-4's headers are the codec config's (csd-0), or those of an input that begins with a visual object
//   sequence, which starts the decoder over; H.263 has none;
// - the simple profile, without B pictures, up to 1920x1920; H.263 up to 352x288;
// - a picture that cannot be decoded is an error, until a flush;
// - the bitstream's colours are not looked at: the container's stand.
#include <memory>

#include "framework-bridge/media_codec_mf.h"

namespace aa::bridge::media {

std::unique_ptr<Decoder> create_mpeg4_decoder(const CodecConfig& config);

}  // namespace aa::bridge::media
