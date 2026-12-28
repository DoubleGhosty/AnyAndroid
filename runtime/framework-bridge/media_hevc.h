#pragma once
// c2.android.hevc.decoder: C2SoftHevcDec of AOSP at android-17.0.0_r1
// (media/codec2/components/hevc/C2SoftHevcDec.cpp) on AOSP's libhevc (runtime/third_party/libhevc).
//
// As there:
// - an input is an access unit in Annex B form; the parameter sets (csd-0, or a codec config buffer)
//   go through the decoder like one. libhevc takes it bit by bit; what is left behind the picture is
//   not looked at;
// - the pictures come in their display order, each at the time of the input that held it;
// - when the sequence parameter set changes, the pictures before come out, the decoder starts over and
//   reads the same input again;
// - an unsupported stream or size, no memory or a fatal error is an error, for good, even behind a flush;
//   a damaged picture is not: libhevc conceals it;
// - the colours are the VUI's; up to four processors decode.
// Main and Main Still Picture only: libhevc has no 10-bit profile.
#include <memory>

#include "framework-bridge/media_codec_mf.h"

namespace aa::bridge::media {

std::unique_ptr<Decoder> create_hevc_decoder(const CodecConfig& config);  // null when libhevc does not start

}  // namespace aa::bridge::media
