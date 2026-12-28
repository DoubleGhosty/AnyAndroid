#pragma once
// The pictures a video decoder shows on an Android Surface: what releaseOutputBuffer(render) and
// releaseOutputBuffer(renderTimestampNs) do for MediaCodec (framework_media_codec.cpp) and AMediaCodec
// (mediandk_native.cpp). After MediaCodec::onReleaseOutputBuffer, CCodecBufferChannel::renderOutputBuffer
// and ColorUtils.cpp (frameworks/av) and SurfaceFlinger's transaction readiness of Android 17
// (android-17.0.0_r1).
//
// A thread of its own turns the pictures into RGBA, in the order they are given, and hands them to the
// Surface: at their size for a SurfaceTexture, which has its own transform; turned (KEY_ROTATION) and
// scaled to the window for a window. A window shows a picture at its time, when that is less than a
// second ahead, and skips one whose successor is due as well.
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "framework-bridge/media_codec_mf.h"

namespace aa::rt {
class Runtime;
}

namespace aa::bridge {

// Colours as MediaFormat names them (KEY_COLOR_STANDARD, KEY_COLOR_RANGE, KEY_COLOR_TRANSFER).
struct VideoColors {
  int32_t standard = 0;  // 1 BT.709, 2 BT.601 PAL, 4 BT.601 NTSC, 6 BT.2020; 0 unknown
  int32_t range = 0;     // 1 full, 2 limited
  int32_t transfer = 0;  // 3 SDR video
};
// ColorUtils::setDefaultCodecColorAspectsIfNeeded: what is unknown, from the picture's size.
VideoColors with_default_colors(VideoColors colors, int32_t width, int32_t height);
// The colours a picture is shown with: the stream's, else the application's, else the default ones.
VideoColors picture_colors(const media::OutputFormat& format, const VideoColors& wanted);
// The output format a decoder with a Surface reports (CCodecConfig::getFormatForDomain):
// COLOR_FormatSurface unless the application asked for another color format, and those colours.
media::OutputFormat surface_format(media::OutputFormat format, int32_t color_format, const VideoColors& wanted);
// The one a decoder without a Surface reports: the stream's colours, else the application's, else none.
media::OutputFormat buffer_format(media::OutputFormat format, const VideoColors& wanted);

// A decoded picture (YUV420Planar or YUV420SemiPlanar, rows packed) as opaque RGBA bytes, `out`
// holding width x height pixels.
void yuv_to_rgba(const uint8_t* yuv, int32_t width, int32_t height, bool semi_planar, const VideoColors& colors,
                 uint32_t* out);

// A picture turned `rotation` degrees clockwise (0, 90, 180, 270) and scaled to out_width x
// out_height: whole, or, when `crop`, as much of its middle as has that shape.
void fit_picture(const uint32_t* in, int32_t in_width, int32_t in_height, int32_t rotation, bool crop, uint32_t* out,
                 int32_t out_width, int32_t out_height);

class VideoOutput {
 public:
  struct Options {
    int32_t rotation = 0;    // KEY_ROTATION: clockwise degrees, a multiple of 90
    bool crop = false;       // VIDEO_SCALING_MODE_SCALE_TO_FIT_WITH_CROPPING
    bool may_drop = true;    // KEY_ALLOW_FRAME_DROP: a SurfaceTexture may replace a picture it did not take
    VideoColors colors;      // the application's, for what the stream does not say
  };
  // Called on the output's thread once the picture is out of its hands, without the runtime's lock:
  // when it was shown (System.nanoTime), -1 for a picture that never was.
  using Done = std::function<void(int64_t shown_at)>;

  // Takes a reference of the Surface's native object; null when that is not one. 0 is the detached
  // surface (CONFIGURE_FLAG_DETACHED_SURFACE), which shows nothing.
  static std::shared_ptr<VideoOutput> open(rt::Runtime& rt, int64_t surface, const Options& options);
  // The pictures given are still shown, as Android's buffer queue shows them after the codec is gone.
  ~VideoOutput();
  VideoOutput(const VideoOutput&) = delete;
  VideoOutput& operator=(const VideoOutput&) = delete;

  // MediaCodec.setOutputSurface and detachOutputSurface (0), for the next pictures; false when the
  // Surface has no native object.
  bool set_surface(int64_t surface);
  void set_crop(bool crop);
  // `when`: the picture's time (System.nanoTime), also its timestamp for a SurfaceTexture.
  void show(std::vector<uint8_t> picture, const media::OutputFormat& format, int64_t when, Done done);

 private:
  struct State;
  explicit VideoOutput(std::shared_ptr<State> state) : state_(std::move(state)) {}
  std::shared_ptr<State> state_;  // shared with the thread, which may outlive this
};

}  // namespace aa::bridge
