// The pictures of the host's camera for Java, aa.host.CameraPictures: for a surface or as a JPEG, the part of a camera HAL and
// of camera3's output streams under aa.host.CameraDevice.
//
// The host gives the scene as the PC sees it, upright. The sensor of a phone is fixed to it, most often on its side, and
// turns with it: the scene is turned and cropped into the sensor's own shape first (compose), so that an application that
// follows Android's rules (SENSOR_ORIENTATION, the rotation of the display) shows it upright again. Then each stream takes
// the part its request asks for.
//
// The natives are called on the camera's thread of the application, but for nativeStop. The surfaces and the pictures are
// worked on without the runtime's lock; no descriptor is touched here.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/camera_exif.h"
#include "framework-bridge/camera_pictures.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/host_camera.h"
#include "framework-bridge/image_planes.h"
#include "framework-bridge/image_queue.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/video_input.h"
#include "framework-bridge/video_output.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr const char* kPictures = "Laa/host/CameraPictures;";
constexpr const char* kIllegalState = "Ljava/lang/IllegalStateException;";

struct Feed {
  camera::Capture capture;
  PixelBufferPool scenes, sensors, streams, windows;
  std::shared_ptr<PixelBuffer> sensor;  // the last picture, as the sensor has it
  int32_t width = 0, height = 0;
  int64_t when = 0;
};

// A surface the camera gives pictures to, one reference taken.
struct Output {
  explicit Output(int64_t s) : surface(s) {}
  Output(const Output&) = delete;
  Output& operator=(const Output&) = delete;
  ~Output() { release_native_surface(surface); }
  const int64_t surface;
};

// The bytes of a JPEG in a buffer of their own, for a reader of that format.
struct Blob final : LentBuffer {};

HandleTable<Feed>& feeds() {
  static auto* t = new HandleTable<Feed>(0x1158);  // never destroyed
  return *t;
}
HandleTable<Output>& outputs() {
  static auto* t = new HandleTable<Output>(0x1159);
  return *t;
}

std::shared_ptr<Feed> feed_of(Runtime& rt, int64_t handle) {
  auto f = feeds().get(handle);
  if (!f) rt.throw_new(kIllegalState, "the camera is closed");
  return f;
}
std::shared_ptr<Output> output_of(Runtime& rt, int64_t handle) {
  auto o = outputs().get(handle);
  if (!o) rt.throw_new(kIllegalState, "the stream is released");
  return o;
}

CropRect crop_of(Runtime& rt, Handle ints) {
  const auto& a = rt.array(ints, "int[]");
  CropRect c;
  if (a.length < 4) rt.throw_new("Ljava/lang/IllegalArgumentException;", "crop");
  std::memcpy(&c, a.data.data(), sizeof c);
  return c;
}

// A size the application chose: refused before anything is allocated.
void check_size(Runtime& rt, int32_t width, int32_t height) {
  if (width <= 0 || height <= 0 || width > 8192 || height > 8192) {
    rt.throw_new("Ljava/lang/IllegalArgumentException;", "size " + std::to_string(width) + "x" + std::to_string(height));
  }
}

uint64_t next(Runtime& rt, NativeArgs& a) {
  const auto f = feed_of(rt, a.i64(0));
  const uint64_t after = uint64_t(a.i64(2));
  const int32_t ms = a.i32(4), turn = a.i32(5), width = a.i32(6), height = a.i32(7);
  check_size(rt, width, height);
  int64_t result = 0;
  rt.run_blocking([&] {
    std::shared_ptr<const camera::Frame> frame;
    const camera::Status status = f->capture.next(after, ms, frame);
    if (status != camera::Status::kOk) {
      result = -int64_t(status);
      return;
    }
    auto scene = f->scenes.take(size_t(frame->width) * size_t(frame->height));
    yuv_to_rgba(frame->nv12.data(), frame->width, frame->height, true, frame->colors, scene->data.data());
    if (turn != 0 || frame->width != width || frame->height != height) {
      auto sensor = f->sensors.take(size_t(width) * size_t(height));
      fit_picture(scene->data.data(), frame->width, frame->height, turn, true, sensor->data.data(), width, height);
      scene = std::move(sensor);
    }
    f->sensor = std::move(scene);
    f->width = width, f->height = height;
    f->when = frame->when;
    result = int64_t(frame->number);
  });
  return rt::ret_long(result);
}

std::shared_ptr<PixelBuffer> stream_picture(Feed& f, const CropRect& crop, int32_t width, int32_t height) {
  if (!f.sensor) return nullptr;
  if (width == f.width && height == f.height && crop.left == 0 && crop.top == 0 && crop.right == width && crop.bottom == height) {
    return f.sensor;
  }
  auto out = f.streams.take(size_t(width) * size_t(height));
  camera::crop_picture(f.sensor->data.data(), f.width, f.height, crop, out->data.data(), width, height);
  return out;
}

// nativeShow(feed, output, crop, width, height, transform, turn, mirror): a picture of that size, which the consumer turns by
// `transform`; to a window, turned by `turn` degrees and mirrored here, since SurfaceFlinger does it on a phone.
uint64_t show(Runtime& rt, NativeArgs& a) {
  const auto f = feed_of(rt, a.i64(0));
  const auto o = output_of(rt, a.i64(2));
  const CropRect crop = crop_of(rt, a.h(4));
  const int32_t width = a.i32(5), height = a.i32(6), transform = a.i32(7), turn = a.i32(8);
  const bool mirror = a.z(9);
  check_size(rt, width, height);
  bool shown = false;
  std::function<void(Runtime&)> listeners;
  rt.run_blocking([&] {
    auto picture = stream_picture(*f, crop, width, height);
    if (!picture) return;
    if (const auto consumer = native_surface_consumer(o->surface)) {
      int32_t w = 0, h = 0;
      if (!consumer->default_size(w, h)) return;  // abandoned
      QueuedImage image;
      image.pixels = std::move(picture);
      image.width = width, image.height = height;
      image.timestamp = f->when;
      image.transform = uint32_t(transform);
      // As camera3 with a texture's consumer (asynchronous mode); a reader has all those there was room for.
      image.droppable = consumer->defaults().format == kBufferRgba8888 && !consumer->paces_producers();
      listeners = consumer->queue_image(std::move(image));
      shown = true;
      return;
    }
    int32_t w = 0, h = 0;
    if (!native_surface_size(o->surface, w, h) || w <= 0 || h <= 0) return;
    auto window = f->windows.take(size_t(w) * size_t(h));
    fit_picture(picture->data.data(), width, height, turn, false, window->data.data(), w, h);
    if (mirror) camera::mirror_picture(window->data.data(), w, h);
    listeners = post_native_surface_frame(o->surface, std::move(window), w, h);
    shown = true;
  });
  if (listeners) listeners(rt);
  return shown ? 1 : 0;
}

// nativeJpeg(feed, crop, {width, height, quality, orientation, thumbnail width, height, quality}, {latitude, longitude,
// altitude} or null, its time, its method, date, milliseconds, {focal length, aperture}).
uint64_t jpeg(Runtime& rt, NativeArgs& a) {
  const auto f = feed_of(rt, a.i64(0));
  const CropRect crop = crop_of(rt, a.h(2));
  int32_t how[7] = {};
  {
    const auto& ints = rt.array(a.h(3), "int[]");
    if (ints.length < 7) rt.throw_new("Ljava/lang/IllegalArgumentException;", "jpeg");
    std::memcpy(how, ints.data.data(), sizeof how);
  }
  check_size(rt, how[0], how[1]);
  camera::ExifInfo exif;
  exif.width = how[0], exif.height = how[1];
  exif.orientation = how[3];
  if (a.h(4)) {
    double place[3] = {};
    const auto& values = rt.array(a.h(4), "double[]");
    if (values.length < 3) rt.throw_new("Ljava/lang/IllegalArgumentException;", "gps");
    std::memcpy(place, values.data.data(), sizeof place);
    exif.place = camera::ExifInfo::Place{place[0], place[1], place[2], a.i64(5), a.h(7) ? rt.string_utf8(a.h(7)) : std::string()};
  }
  if (a.h(8)) exif.date = rt.string_utf8(a.h(8));
  exif.milliseconds = a.i32(9);
  exif.focal_length = a.f32(10);
  exif.aperture = a.f32(11);
  std::vector<uint8_t> out;
  rt.run_blocking([&] {
    const auto encoded = [&](int32_t width, int32_t height, int32_t quality) {
      std::vector<uint8_t> none;
      const auto picture = stream_picture(*f, crop, width, height);
      if (!picture) return none;
      std::vector<uint32_t> argb(size_t(width) * size_t(height));
      for (size_t i = 0; i < argb.size(); ++i) {
        const uint32_t c = picture->data[i];
        argb[i] = 0xFF000000u | (c & 0xFF) << 16 | (c & 0xFF00) | (c >> 16 & 0xFF);
      }
      return encode_with_platform_codec(EncodedFormat::kJpeg, quality, uint32_t(width), uint32_t(height), argb.data());
    };
    if (how[4] > 0 && how[5] > 0 && how[4] <= 1024 && how[5] <= 1024) exif.thumbnail = encoded(how[4], how[5], how[6]);
    out = camera::with_exif(encoded(how[0], how[1], how[2]), exif);
  });
  if (out.empty()) return rt::ret_obj(kNull);
  const Handle array = rt.new_array("[B", int32_t(out.size()));
  std::memcpy(rt.array(array, "byte[]").data.data(), out.data(), out.size());
  return rt::ret_obj(array);
}

// nativeFrame(feed, crop, width, height, yv12, into).
uint64_t frame(Runtime& rt, NativeArgs& a) {
  const auto f = feed_of(rt, a.i64(0));
  const CropRect crop = crop_of(rt, a.h(2));
  const int32_t width = a.i32(3), height = a.i32(4);
  const bool yv12 = a.z(5);
  check_size(rt, width, height);
  if (width % 2 != 0 || height % 2 != 0) rt.throw_new("Ljava/lang/IllegalArgumentException;", "odd size");
  std::vector<uint8_t> bytes;
  rt.run_blocking([&] {
    const auto picture = stream_picture(*f, crop, width, height);
    if (!picture) return;
    bytes.resize(camera::preview_frame(picture->data.data(), width, height, yv12, nullptr, 0));
    camera::preview_frame(picture->data.data(), width, height, yv12, bytes.data(), bytes.size());
  });
  auto& into = rt.array(a.h(6), "byte[]");
  if (bytes.empty() || size_t(into.length) < bytes.size()) return 0;
  std::memcpy(into.data.data(), bytes.data(), bytes.size());
  return 1;
}

// nativeQueueJpeg(output, bytes, width, height, timestamp).
uint64_t queue_jpeg(Runtime& rt, NativeArgs& a) {
  const auto o = output_of(rt, a.i64(0));
  std::vector<uint8_t> bytes;
  {
    const auto& array = rt.array(a.h(2), "byte[]");
    bytes.assign(array.data.begin(), array.data.begin() + array.length);
  }
  const auto consumer = native_surface_consumer(o->surface);
  if (!consumer || bytes.empty() || !consumer->takes_buffer(kBufferBlob)) return 0;
  HardwareBuffer* b = nullptr;
  if (allocate_buffer({uint32_t(bytes.size()), 1, 1, kBufferBlob, kUsageCpuRead | kUsageCpuWrite, 0, 0, 0}, &b) != 0) return 0;
  auto blob = std::make_shared<Blob>();
  blob->buffer = hold_buffer(b);
  release_buffer(b);
  std::memcpy(blob->buffer->pixels(), bytes.data(), bytes.size());
  blob->buffer->data_space = kDataSpaceJfif;
  QueuedImage image;
  image.lent = std::move(blob);
  image.width = a.i32(3), image.height = a.i32(4);
  image.timestamp = a.i64(5);
  image.data_space = kDataSpaceJfif;
  image.droppable = false;
  if (auto listeners = consumer->queue_image(std::move(image))) listeners(rt);
  return 1;
}

}  // namespace

namespace camera {

void crop_picture(const uint32_t* in, int32_t width, int32_t height, CropRect crop, uint32_t* out, int32_t to_width,
                  int32_t to_height) {
  crop.left = std::clamp(crop.left, 0, width - 1), crop.top = std::clamp(crop.top, 0, height - 1);
  crop.right = std::clamp(crop.right, crop.left + 1, width), crop.bottom = std::clamp(crop.bottom, crop.top + 1, height);
  const int32_t w = crop.right - crop.left, h = crop.bottom - crop.top;
  if (w == width && h == height) return fit_picture(in, width, height, 0, true, out, to_width, to_height);
  std::vector<uint32_t> part(size_t(w) * size_t(h));
  for (int32_t y = 0; y < h; ++y) {
    std::memcpy(part.data() + size_t(y) * size_t(w), in + size_t(crop.top + y) * size_t(width) + crop.left, size_t(w) * 4);
  }
  fit_picture(part.data(), w, h, 0, true, out, to_width, to_height);
}

size_t preview_frame(const uint32_t* rgba, int32_t width, int32_t height, bool yv12, uint8_t* out, size_t room) {
  const size_t w = size_t(width), h = size_t(height);
  const size_t stride = yv12 ? (w + 15) & ~size_t(15) : w, chroma = yv12 ? (stride / 2 + 15) & ~size_t(15) : w;
  const size_t bytes = stride * h + (yv12 ? 2 * chroma * (h / 2) : chroma * (h / 2));
  if (room < bytes) return bytes;
  std::vector<uint8_t> nv12(w * h * 3 / 2);
  rgba_to_nv12(rgba, width, height, VideoColors{4, 1, 3}, nv12.data());  // BT.601, full range
  const uint8_t* uv = nv12.data() + w * h;
  for (size_t y = 0; y < h; ++y) std::memcpy(out + y * stride, nv12.data() + y * w, w);
  uint8_t* v_plane = out + stride * h;
  for (size_t y = 0; y < h / 2; ++y) {
    for (size_t x = 0; x < w / 2; ++x) {
      const uint8_t u = uv[y * w + 2 * x], v = uv[y * w + 2 * x + 1];
      if (yv12) {
        v_plane[y * chroma + x] = v;
        v_plane[(h / 2 + y) * chroma + x] = u;
      } else {
        v_plane[y * w + 2 * x] = v;
        v_plane[y * w + 2 * x + 1] = u;
      }
    }
  }
  return bytes;
}

void mirror_picture(uint32_t* pixels, int32_t width, int32_t height) {
  for (int32_t y = 0; y < height; ++y) std::reverse(pixels + size_t(y) * size_t(width), pixels + size_t(y + 1) * size_t(width));
}

}  // namespace camera

void register_framework_camera(rt::NativeRegistry& r) {
  r.bind(kPictures, "nativeOpen", "()J", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_long(feeds().add(std::make_shared<Feed>()));
  });
  // Any thread's: who waits in nativeNext comes back.
  r.bind(kPictures, "nativeStop", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    if (const auto f = feeds().get(a.i64(0))) f->capture.stop();
    return 0;
  });
  // Returns once the source is closed, so that another process may open it; after three seconds all the same.
  r.bind(kPictures, "nativeClose", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (const auto f = feeds().get(a.i64(0))) f->capture.stop();
    feeds().remove(a.i64(0));
    rt.run_blocking([] {
      const int64_t until = clock::monotonic_nanos() + 3'000'000'000;
      while (camera::open_sources() > 0 && clock::monotonic_nanos() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    });
    return 0;
  });
  r.bind(kPictures, "nativeNext", "(JJIIII)J", next);
  r.bind(kPictures, "nativeTime", "(J)J",
         [](Runtime& rt, NativeArgs& a) -> uint64_t { return rt::ret_long(feed_of(rt, a.i64(0))->when); });
  r.bind(kPictures, "nativeShow", "(JJ[IIIIIZ)Z", show);
  r.bind(kPictures, "nativeJpeg", "(J[I[I[DJLjava/lang/String;Ljava/lang/String;IFF)[B", jpeg);
  r.bind(kPictures, "nativeFrame", "(J[IIIZ[B)Z", frame);
  r.bind(kPictures, "nativeQueueJpeg", "(J[BIIJ)Z", queue_jpeg);
  // {format, width, height, 1 for a window, 1 for the input of an encoder}; null when the surface
  // is gone.
  r.bind(kPictures, "nativeDescribe", "(Landroid/view/Surface;)[I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (!a.h(0)) return rt::ret_obj(kNull);
    const int64_t surface = image_long(rt, a.h(0), "mNativeObject");
    QueueDefaults defaults;
    int32_t info[5] = {};
    if (!surface || !native_surface_defaults(surface, defaults) || !native_surface_size(surface, info[1], info[2])) {
      return rt::ret_obj(kNull);
    }
    info[0] = int32_t(defaults.format);
    const auto consumer = native_surface_consumer(surface);
    info[3] = consumer ? 0 : 1;
    info[4] = consumer && consumer->paces_producers() ? 1 : 0;
    const Handle array = rt.new_array("[I", 5);
    std::memcpy(rt.array(array, "int[]").data.data(), info, sizeof info);
    return rt::ret_obj(array);
  });
  r.bind(kPictures, "nativeOutput", "(Landroid/view/Surface;)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int64_t surface = a.h(0) ? image_long(rt, a.h(0), "mNativeObject") : 0;
    if (!surface || !retain_native_surface(surface)) return 0;
    return rt::ret_long(outputs().add(std::make_shared<Output>(surface)));
  });
  r.bind(kPictures, "nativeRelease", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    outputs().remove(a.i64(0));
    return 0;
  });
  // Whether a picture may be queued now, after `ms` at most; true too for a surface nobody reads any more.
  r.bind(kPictures, "nativeRoom", "(JI)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto o = output_of(rt, a.i64(0));
    const int32_t ms = a.i32(2);
    bool room = true;
    rt.run_blocking([&] {
      const auto consumer = native_surface_consumer(o->surface);
      if (!consumer) return;
      const bool waits = consumer->defaults().format != kBufferRgba8888 || consumer->paces_producers();
      if (waits) room = consumer->has_room(int64_t(ms) * 1'000'000);
    });
    return room ? 1 : 0;
  });

  // The queue of the results, which CameraDevice does not use: it gives each in its callback.
  const char* device = "Landroid/hardware/camera2/impl/CameraDeviceImpl;";
  r.bind(device, "nativeCreateFMQReader", "(Landroid/os/Parcel;)J", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(device, "nativeReadResultMetadata", "(JJ)J", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(device, "nativeClose", "(J)V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
}

}  // namespace aa::bridge
