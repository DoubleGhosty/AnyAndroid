#pragma once
// The PC's camera, for aa.host.CameraDevice: the part of a phone's camera sensor, under CameraService.
//
// One source, the webcam through Media Foundation (host_camera_windows.cpp). It opens with a Capture and closes with it:
// while no application holds the camera and asks for pictures, nothing is watched. It works on a thread of its own,
// which never enters the runtime. A picture is never written to a log, a trace or a file.
//
// AA_HOST_CAMERA replaces Windows:
//   none                       no camera (what makes no sense is "none" too)
//   webcam [front|back]        Windows' own, said to look that way: front when nothing says so
//   pattern [front|back] [WxH] [colors=RRGGBB,RRGGBB,RRGGBB,RRGGBB] [fps=N] [busy=N] [deny] [unplug=MS]
//       a picture of four colours (top left, top right, bottom left, bottom right) around a white square whose side is
//       a quarter of the height; 1280x720, red, green, blue, yellow, 30 a second and back when nothing says so.
//       busy=N: another program holds it for the first N openings of the process; deny: Windows refuses it;
//       unplug=MS: gone for good, that long after its first opening.
// The tests never open the webcam, nor ask Windows whether there is one.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "framework-bridge/video_output.h"

namespace aa::bridge::camera {

// Why there are no pictures; the values are aa.host.HostCamera's.
enum class Status { kOk = 0, kAbsent = 1, kBusy = 2, kDenied = 3, kFailed = 4, kWaiting = 5 };

struct Frame {
  int32_t width = 0, height = 0;  // even
  std::vector<uint8_t> nv12;      // rows packed
  VideoColors colors;
  int64_t when = 0;               // clock::monotonic_nanos
  uint64_t number = 0;            // from 1, in the order of the capture
};

class Source {
 public:
  virtual ~Source() = default;
  // The next picture. Waits for it as long as `wanted` is true: then, kWaiting.
  virtual Status read(Frame& frame, const std::function<bool()>& wanted) = 0;
};

// The webcam, its pictures as near to width x height and `fps` as it can; null, and why.
std::unique_ptr<Source> open_webcam(int32_t width, int32_t height, int32_t fps, const std::function<bool()>& wanted,
                                    Status& status);
// Whether there is one, without opening it.
bool webcam_present();
void forget_webcam_present();  // asks Windows again the next time

struct Options {
  enum class Kind { kWebcam, kNone, kPattern };
  Kind kind = Kind::kWebcam;
  bool front = true;
  int32_t width = 1280, height = 720, fps = 30;
  uint32_t colors[4] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00};  // RRGGBB
  int32_t busy = 0;
  bool deny = false;
  int64_t unplug_ms = -1;
};
Options parse_options(const char* text);
const Options& options();
// Replaces what the environment says, as at the start of a process; no Capture may be left (unit tests).
void configure(const Options& options);
bool present();
// What another process saw of it, a webcam pulled out: `present` looks again, and a made-up camera that is to be unplugged is.
void gone();

// The pictures of the camera, as long as it lives. Two at once are refused as busy, as Windows would.
class Capture {
 public:
  Capture();
  ~Capture();  // the source closes at once, or as soon as Windows gives the hand back
  Capture(const Capture&) = delete;
  Capture& operator=(const Capture&) = delete;
  // The last picture if its number is above `after`, or else the next one; `ms` at most, then kWaiting. After a
  // failure, always that failure.
  Status next(uint64_t after, int ms, std::shared_ptr<const Frame>& frame);
  // Wakes up those who wait in next, for good.
  void stop();

 private:
  struct State;
  std::shared_ptr<State> state_;  // shared with the thread, which may outlive this
};
// How many sources are open or opening (unit tests).
int open_sources();

// What a webcam gives, as NV12 of even sizes. `stride` is that of the first plane, negative for rows from the bottom
// up, `data` being then the first byte of the buffer all the same. False when `bytes` cannot hold such a picture.
enum class PixelFormat { kNv12, kI420, kYv12, kYuy2, kUyvy, kRgb24, kRgb32 };
bool to_nv12(PixelFormat format, const uint8_t* data, size_t bytes, int64_t stride, int32_t width, int32_t height,
             const VideoColors& colors, std::vector<uint8_t>& out);

}  // namespace aa::bridge::camera
