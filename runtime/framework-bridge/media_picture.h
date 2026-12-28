#pragma once
// What the video decoders of AOSP's own libraries (media_vpx.h, media_dav1d.h, media_hevc.h,
// media_mpeg4.h) share: a
// decoded picture as the codec hands it out, the colours of a stream, and the inputs a decoder still
// has to answer. After SimpleC2Component.cpp and Codec2BufferUtils.cpp (media/codec2),
// ColorUtils.cpp (media/libstagefright/foundation) and libyuv's scale.cc and convert.cc at
// android-17.0.0_r1.
//
// The pictures come out in 8 bits and 4:2:0, whatever the stream: ten bits lose their two lowest
// (convertYUV420Planar16ToYV12), a stream without chroma gets 128, 4:2:2 and 4:4:4 are averaged as
// libyuv does it on ARM. Android gives P010 or RGBA_1010102 to an application that asks for them
// (COLOR_FormatYUVP010, COLOR_Format32bitABGR2101010); they are not produced here.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <vector>

#include "framework-bridge/media_codec_mf.h"

namespace aa::bridge::media {

// The sizes the C2 components take (C2_PARAMKEY_PICTURE_SIZE); a stream of another one is an error.
constexpr int32_t kLeastPictureSide = 2, kMostPictureSide = 4096;
constexpr bool picture_size_allowed(int64_t width, int64_t height) {
  return width >= kLeastPictureSide && height >= kLeastPictureSide && width <= kMostPictureSide && height <= kMostPictureSide;
}

enum class Chroma { k400, k420, k422, k444 };

// A picture in the decoder's memory: planes Y, Cb and Cr, their strides in bytes. More than 8 bits
// take two bytes a sample, in the machine's order.
struct PictureView {
  const uint8_t* planes[3] = {};
  ptrdiff_t strides[3] = {};
  int32_t width = 0, height = 0;
  int32_t depth = 8;  // 8 or 10
  Chroma chroma = Chroma::k420;
};

// The picture with its rows packed: I420, or NV12 for COLOR_FormatYUV420SemiPlanar.
std::vector<uint8_t> pack_picture(const PictureView& picture, int32_t color_format);

// convertIsoColorAspectsToPlatformAspects: the code points of ISO/IEC 23091-2 as MediaFormat's
// KEY_COLOR_STANDARD, KEY_COLOR_RANGE and KEY_COLOR_TRANSFER; 0 for what has no number there.
struct PlatformColors {
  int32_t standard = 0, range = 0, transfer = 0;
};
PlatformColors platform_colors(int primaries, int transfer, int matrix, bool full_range);

// A decoder whose pictures are PictureViews.
class PictureDecoder : public Decoder {
 public:
  OutputFormat initial_format() const override;

 protected:
  explicit PictureDecoder(const CodecConfig& config);

  // The colours the next pictures carry, as the bitstream codes them. Those of a stream that says
  // nothing (2, 2, 2, limited) stay unknown, as the components only pass on what differs from that.
  void set_colors(int primaries, int transfer, int matrix, bool full_range);

  // Each input has a number, which comes back with its picture. finish answers it: a picture whose
  // input is not known, or was answered already, is dropped, as SimpleC2Component::finish does.
  uint32_t begin(int64_t pts_us);
  bool finish(uint32_t index, const PictureView& picture, std::deque<DecodedBuffer>& out);
  void forget(uint32_t index) { waiting_.erase(index); }  // it gave no picture
  void forget_all() { waiting_.clear(); }
  // The end of the stream: on `index`'s picture when that is the last one out, else on its own.
  void end(uint32_t index, int64_t pts_us, std::deque<DecodedBuffer>& out);

  CodecConfig config_;

 private:
  int32_t output_color() const;

  OutputFormat format_;
  bool format_reported_ = false;
  std::map<uint32_t, int64_t> waiting_;
  uint32_t next_index_ = 0;
  std::optional<uint32_t> last_out_;  // the input of the last picture given out
};

}  // namespace aa::bridge::media
