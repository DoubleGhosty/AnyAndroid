#pragma once
// The input surface of a video encoder: what MediaCodec.createInputSurface and
// createPersistentInputSurface, AMediaCodec_createInputSurface and MediaRecorder.getSurface give an
// application to draw into. After GraphicBufferSource.inc (frameworks/av/media/module/bqhelper) and
// CCodec::setupInputSurface of android-17.0.0_r1.
//
// Canvas, EGL, ImageWriter and the video decoders queue RGBA images; a thread of its own turns each into
// NV12 at the encoder's size, and hands it to the encoder with its time (eglPresentationTimeANDROID). The
// queue is short and drops nothing: a producer that is ahead of the encoder waits, as with a buffer queue.
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "framework-bridge/internal.h"
#include "framework-bridge/media_encoder.h"
#include "framework-bridge/video_output.h"

namespace aa::bridge {

// An RGBA picture (even sizes) as NV12 of these colours; the alpha is not looked at.
void rgba_to_nv12(const uint32_t* rgba, int32_t width, int32_t height, const VideoColors& colors, uint8_t* out);

class VideoInput final : public ImageConsumer {
 public:
  struct Options {
    int32_t width = 0, height = 0;   // the encoder's
    VideoColors colors;              // with_default_colors
    int64_t repeat_after_us = 0;     // "repeat-previous-frame-after"
    float max_fps = 0;               // "max-fps-to-encoder"
    float capture_fps = 0;           // "capture-rate": time lapse, slow motion
    float frame_rate = 0;            // "frame-rate", with it
    bool suspended = false;          // "create-input-buffers-suspended"
  };
  // The encoder: a picture (NV12, rows packed) and its time, or the end of the stream (no picture). Called on
  // the input's thread without a lock; it returns once the encoder is ready for the next one.
  using Sink = std::function<void(std::vector<uint8_t> nv12, int64_t time_us, bool end)>;

  static std::shared_ptr<VideoInput> create();
  ~VideoInput() override;
  VideoInput(const VideoInput&) = delete;
  VideoInput& operator=(const VideoInput&) = delete;

  // Before start: the size and the colours. An image that came before stays in the queue.
  void configure(const Options& options);
  // The encoder runs: the queued images go to `sink`.
  void start(Sink sink);
  // The encoder stopped: its sink is called no more, once the call in progress returns. The images waiting go.
  void stop();
  // Nobody will take images any more: the surface is abandoned.
  void close();
  // MediaCodec.signalEndOfInputStream, after the images already queued; false when it was already.
  bool signal_end();
  // Before it: the images still on their way to the queue (core_finish_images) enter it even when it is full,
  // as their producer may be who asks for the end.
  void expect_end();
  // "drop-input-frames", from the images of `since_us` on (System.nanoTime / 1000), or at once when negative.
  void suspend(bool suspended, int64_t since_us);
  void set_time_offset(int64_t offset_us);     // "time-offset-us"
  void skip_frames_before(int64_t time_us);    // "skip-frames-before"

  // ImageConsumer
  bool default_size(int32_t& width, int32_t& height) override;
  std::function<void(rt::Runtime&)> queue_image(QueuedImage image) override;
  bool has_room(int64_t nanos) override;
  bool paces_producers() override { return true; }

 private:
  struct State;
  explicit VideoInput(std::shared_ptr<State> state);
  std::shared_ptr<State> state_;  // shared with the thread, which may outlive this
};

// The options an encoder's format gives its input surface (CCodec's mISConfig).
VideoInput::Options video_input_options(const media::EncoderConfig& config, const media::EncoderRequest& request);
// CCodec::signalSetParameters: "video-bitrate", "request-sync", and the input surface's keys when there is one. Not
// while another thread is in the encoder.
void set_encoder_parameters(media::Encoder& encoder, VideoInput* input, const media::EncoderRequest& request);

}  // namespace aa::bridge
