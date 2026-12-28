#pragma once
// c2.android.av1-dav1d.decoder: C2SoftDav1dDec of AOSP at android-17.0.0_r1
// (media/codec2/components/dav1d/C2SoftDav1dDec.cpp) on AOSP's dav1d (runtime/third_party/libdav1d).
//
// As there:
// - an input is a temporal unit; a temporal delimiter is put in front when it has none (the
//   containers leave it out); the codec config (av1C) is not looked at;
// - half the processors decode, up to four frames at a time: the pictures come some inputs later, in
//   order, each at the time of its own input; when the sequence header changes the size, all those
//   before come first;
// - a unit dav1d finds invalid is skipped; a size out of 2 to 4096, or any other failure, is an error,
//   until a flush;
// - 8 and 10 bits, without chroma, in 4:2:0, 4:2:2 or 4:4:4, all given in 4:2:0 (media_picture.h); the
//   colours are the sequence header's.
// HDR10's static and dynamic metadata (KEY_HDR_STATIC_INFO, KEY_HDR10_PLUS_INFO) are not reported.
#include <memory>

#include "framework-bridge/media_codec_mf.h"

namespace aa::bridge::media {

std::unique_ptr<Decoder> create_dav1d_decoder(const CodecConfig& config);  // null when dav1d does not start

}  // namespace aa::bridge::media
