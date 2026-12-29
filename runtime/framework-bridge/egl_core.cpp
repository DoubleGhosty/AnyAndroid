// EGL over the host's OpenGL: see egl_core.h. After EGL 1.5 and Android's libEGL (eglApi.cpp).

#include "framework-bridge/egl_core.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "common/log.h"
#include "framework-bridge/egl_image.h"
#include "framework-bridge/gl_host.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"

namespace aa::bridge::egl {

using rt::Runtime;

namespace {

thread_local int32_t g_egl_error = kEglSuccess;
thread_local int64_t t_current_context = 0, t_current_draw = 0, t_current_read = 0;

}  // namespace

uint64_t fail(int32_t error) {
  g_egl_error = error;
  return 0;
}
uint64_t fail_long(int32_t error) { return fail(error); }

// The configurations offered (EGLConfig ids 1..): RGBA8888 and RGB888 with or without depth and
// stencil, RGB565 with a depth buffer, all rendering GLES 1 to 3 to windows and pbuffers.
static constexpr Config kConfigs[] = {
    {1, 8, 8, 8, 8, 24, 8}, {2, 8, 8, 8, 0, 24, 8}, {3, 8, 8, 8, 8, 0, 0},
    {4, 8, 8, 8, 0, 0, 0},  {5, 5, 6, 5, 0, 16, 0}, {6, 8, 8, 8, 8, 16, 0},
};

const Config* config_of(int64_t id) {
  for (const Config& c : kConfigs) {
    if (c.id == id) return &c;
  }
  return nullptr;
}

int32_t attribute_of(const Config& c, int32_t attribute) {
  switch (attribute) {
    case kBufferSize: return c.red + c.green + c.blue + c.alpha;
    case kRedSize: return c.red;
    case kGreenSize: return c.green;
    case kBlueSize: return c.blue;
    case kAlphaSize: return c.alpha;
    case kDepthSize: return c.depth;
    case kStencilSize: return c.stencil;
    case kConfigId: return c.id;
    case kConfigCaveat: return kNone;
    case kLevel: return 0;
    case kMaxPbufferWidth: case kMaxPbufferHeight: return 8192;
    case kMaxPbufferPixels: return 8192 * 8192;
    case kNativeRenderable: return 0;
    case kNativeVisualId: return c.alpha ? 1 : (c.red == 5 ? 4 : 2);  // HAL_PIXEL_FORMAT_*
    case kNativeVisualType: return kNone;
    case kSamples: case kSampleBuffers: return 0;
    case kSurfaceType: return kWindowBit | kPbufferBit;
    case kTransparentType: return kNone;
    case kBindToTextureRgb: case kBindToTextureRgba: return 0;
    case kMinSwapInterval: return 0;
    case kMaxSwapInterval: return 1;
    case kLuminanceSize: case kAlphaMaskSize: return 0;
    case kColorBufferType: return kRgbBuffer;
    case kRenderableType: case kConformant: return kOpenGlEsBit | kOpenGlEs2Bit | kOpenGlEs3Bit;
    case kRecordableAndroid: case kFramebufferTargetAndroid: return 1;
    default: return -1;
  }
}

namespace {

// eglChooseConfig's matching (EGL 1.4 table 3.4): at least the asked size, mask bits all
// present, exact identifiers; EGL_DONT_CARE matches anything.
bool matches(const Config& c, const Attributes& wanted) {
  for (auto [attribute, value] : wanted) {
    if (value == kDontCare) continue;
    int32_t have = attribute_of(c, attribute);
    switch (attribute) {
      case kSurfaceType: case kRenderableType: case kConformant:
        if ((have & value) != value) return false;
        break;
      case kConfigId: case kNativeVisualType: case kTransparentType: case kColorBufferType: case kConfigCaveat:
      case kLevel: case kRecordableAndroid: case kFramebufferTargetAndroid: case kNativeRenderable:
        if (have != value) return false;
        break;
      default:
        if (have < 0 || have < value) return false;
    }
  }
  return true;
}

struct EglContext {
  std::shared_ptr<gl::Context> context;
  int32_t config = 0, client_version = 1;
};

struct EglSurface {
  std::shared_ptr<gl::Surface> surface;
  int32_t config = 0;
  bool window = false;
  int64_t native_surface = 0;  // the Android Surface's native object for a window surface
  std::shared_ptr<WindowGeometry> geometry;
  std::atomic<int32_t> swap_interval{1};
  int64_t next_swap = 0;  // clock::monotonic_nanos; used by the thread the surface is current on
  std::atomic<int64_t> timestamp{0};  // eglPresentationTimeANDROID, 0 before it

  EglSurface() = default;
  EglSurface(const EglSurface&) = delete;
  EglSurface& operator=(const EglSurface&) = delete;
  // An EGLSurface holds a reference of its window.
  ~EglSurface() {
    if (native_surface) release_native_surface(native_surface);
  }
};

// The size of a window's buffers: the one native code asked for, else the Surface's.
bool window_size(const EglSurface& s, int32_t& width, int32_t& height) {
  if (!native_surface_size(s.native_surface, width, height)) return false;
  if (s.geometry && s.geometry->width > 0 && s.geometry->height > 0) {
    width = s.geometry->width, height = s.geometry->height;
  }
  return true;
}

// The image at another size, with the compositor's bilinear filter.
std::vector<uint32_t> scaled(const std::vector<uint32_t>& in, int32_t w, int32_t h, int32_t to_w, int32_t to_h) {
  std::vector<uint32_t> out(size_t(to_w) * size_t(to_h));
  for (int32_t y = 0; y < to_h; ++y) {
    const float sy = std::clamp((float(y) + 0.5f) * float(h) / float(to_h) - 0.5f, 0.0f, float(h - 1));
    const int32_t y0 = int32_t(sy), y1 = std::min(y0 + 1, h - 1);
    const uint32_t fy = uint32_t((sy - float(y0)) * 256.0f);
    const uint32_t* top = &in[size_t(y0) * size_t(w)];
    const uint32_t* bottom = &in[size_t(y1) * size_t(w)];
    for (int32_t x = 0; x < to_w; ++x) {
      const float sx = std::clamp((float(x) + 0.5f) * float(w) / float(to_w) - 0.5f, 0.0f, float(w - 1));
      const int32_t x0 = int32_t(sx), x1 = std::min(x0 + 1, w - 1);
      const uint32_t fx = uint32_t((sx - float(x0)) * 256.0f);
      uint32_t pixel = 0;
      for (int shift = 0; shift < 32; shift += 8) {
        auto channel = [shift](uint32_t p) { return (p >> shift) & 0xFF; };
        const uint32_t a = channel(top[x0]) * (256 - fx) + channel(top[x1]) * fx;
        const uint32_t b = channel(bottom[x0]) * (256 - fx) + channel(bottom[x1]) * fx;
        pixel |= ((a * (256 - fy) + b * fy + 32768) >> 16) << shift;
      }
      out[size_t(y) * size_t(to_w) + size_t(x)] = pixel;
    }
  }
  return out;
}

// A fence sync object: signalled from its creation, which waits for the commands before it.
struct EglSync {};

// Kind tags: unique across the runtime (tests/check_handle_kinds.cmake).
HandleTable<EglContext>& contexts() {
  static auto* t = new HandleTable<EglContext>(0x113C);  // never destroyed
  return *t;
}

HandleTable<EglSurface>& egl_surfaces() {
  static auto* t = new HandleTable<EglSurface>(0x113D);  // never destroyed
  return *t;
}

HandleTable<EglSync>& syncs() {
  static auto* t = new HandleTable<EglSync>(0x1140);  // never destroyed
  return *t;
}

// The rate of the images shown and what each costs, on average, for the debug log: one line every
// 60 images of the process.
class SwapMeter {
 public:
  void add(int64_t read_nanos, int64_t post_nanos) {
    const int64_t now = clock::monotonic_nanos();
    std::lock_guard<std::mutex> guard(lock_);
    if (since_ == 0) {
      since_ = now;  // the first image only starts the measure
      return;
    }
    read_ += read_nanos, post_ += post_nanos;
    if (++count_ < kImages) return;
    auto each = [](int64_t nanos) {
      const int64_t hundredths = nanos / kImages / 10000;
      const std::string cents = std::to_string(hundredths % 100);
      return std::to_string(hundredths / 100) + (cents.size() < 2 ? ",0" : ",") + cents + " ms";
    };
    log::debug("egl", std::to_string(kImages) + " images, une toutes les " + each(now - since_) + " : relecture " +
                          each(read_) + ", présentation " + each(post_) + " ; fil de l'application retenu " +
                          each(swap_.exchange(0)));
    since_ = now, count_ = 0, read_ = post_ = 0;
  }
  // What eglSwapBuffers took from the application's thread, the display's period left out.
  void add_swap(int64_t nanos) { swap_ += nanos; }

 private:
  static constexpr int kImages = 60;
  std::mutex lock_;
  int64_t since_ = 0, read_ = 0, post_ = 0;
  std::atomic<int64_t> swap_{0};
  int count_ = 0;
};

SwapMeter& swap_meter() {
  static auto* m = new SwapMeter;  // never destroyed
  return *m;
}

// Before the thread leaves its draw surface: the images still on their way are shown, so that none
// comes over what another user of the window draws next.
void finish_current() {
  gl::images_flush();
  if (auto s = egl_surfaces().get(t_current_draw)) gl::finish(*s->surface);
}

std::mutex g_display_lock;
int32_t g_init_count = 0;  // eglInitialize calls not yet terminated (getInitCount)

}  // namespace

int32_t core_take_error() {
  int32_t e = g_egl_error;
  g_egl_error = kEglSuccess;
  return e;
}

int64_t core_get_display() { return gl::available() ? kDisplay : 0; }
int64_t core_current_context() { return t_current_context; }
int64_t core_current_surface(int32_t which) { return which == kRead ? t_current_read : t_current_draw; }

bool core_display_ok(int64_t display) {
  if (display != kDisplay) {
    fail(kEglBadDisplay);
    return false;
  }
  std::lock_guard<std::mutex> guard(g_display_lock);
  if (g_init_count == 0) {
    fail(kEglNotInitialized);
    return false;
  }
  return true;
}

bool core_initialize(int64_t display) {
  if (display != kDisplay || !gl::available()) return fail(kEglBadDisplay), false;
  std::lock_guard<std::mutex> guard(g_display_lock);
  ++g_init_count;
  return true;
}

int32_t core_init_count() {
  std::lock_guard<std::mutex> guard(g_display_lock);
  return g_init_count;
}

bool core_terminate(int64_t display) {
  if (display != kDisplay) return fail(kEglBadDisplay), false;
  std::lock_guard<std::mutex> guard(g_display_lock);
  g_init_count = 0;
  return true;
}

std::vector<const Config*> core_choose(const Attributes& wanted) {
  std::vector<const Config*> found;
  for (const Config& c : kConfigs) {
    if (matches(c, wanted)) found.push_back(&c);
  }
  return found;
}

std::vector<const Config*> core_all_configs() {
  std::vector<const Config*> all;
  for (const Config& c : kConfigs) all.push_back(&c);
  return all;
}

int64_t core_create_context(int64_t config, int64_t share, const Attributes& attribs) {
  const Config* c = config_of(config);
  if (!c) return fail_long(kEglBadConfig), 0;
  auto e = std::make_shared<EglContext>();
  e->config = c->id;
  for (auto [k, v] : attribs) {
    if (k == kContextClientVersion) e->client_version = v;
  }
  std::shared_ptr<gl::Context> shared;
  if (share) {
    auto s = contexts().get(share);
    if (!s) return fail_long(kEglBadContext), 0;
    shared = s->context;
  }
  e->context = gl::create_context(shared, e->client_version);
  if (!e->context) return fail_long(kEglBadAlloc), 0;
  return contexts().add(std::move(e));
}

int64_t core_create_window(int64_t config, int64_t native, std::shared_ptr<WindowGeometry> geometry) {
  const Config* c = config_of(config);
  if (!c) return fail_long(kEglBadConfig), 0;
  int32_t w = 0, h = 0;
  auto s = std::make_shared<EglSurface>();
  s->config = c->id;
  s->window = true;
  if (!native || !retain_native_surface(native)) return fail_long(kEglBadNativeWindow), 0;
  s->native_surface = native;
  s->geometry = std::move(geometry);
  // An abandoned SurfaceTexture is still a window, but one that lets no producer connect.
  if (!window_size(*s, w, h)) return fail_long(native_surface_consumer(native) ? kEglBadAlloc : kEglBadNativeWindow), 0;
  s->surface = gl::create_surface(w, h, c->depth > 0 || c->stencil > 0);
  return egl_surfaces().add(std::move(s));
}

int64_t core_create_pbuffer(int64_t config, const Attributes& attribs) {
  const Config* c = config_of(config);
  if (!c) return fail_long(kEglBadConfig), 0;
  int32_t w = 0, h = 0;
  for (auto [k, v] : attribs) {
    if (k == kWidth) w = v;
    if (k == kHeight) h = v;
  }
  auto s = std::make_shared<EglSurface>();
  s->config = c->id;
  s->surface = gl::create_surface(std::max(1, w), std::max(1, h), c->depth > 0 || c->stencil > 0);
  return egl_surfaces().add(std::move(s));
}

bool core_make_current(int64_t draw, int64_t read, int64_t ctx) {
  if (ctx == 0) {
    if (draw || read) return fail(kEglBadMatch), false;
    finish_current();
    gl::make_current(nullptr, nullptr);
    t_current_context = t_current_draw = t_current_read = 0;
    return true;
  }
  auto c = contexts().get(ctx);
  if (!c) return fail(kEglBadContext), false;
  std::shared_ptr<gl::Surface> target;
  if (draw) {
    auto s = egl_surfaces().get(draw);
    if (!s) return fail(kEglBadSurface), false;
    target = s->surface;
  }
  if (draw != t_current_draw || ctx != t_current_context) finish_current();  // another context has another reader
  if (!gl::make_current(c->context, target)) return fail(kEglBadContext), false;
  t_current_context = ctx, t_current_draw = draw, t_current_read = read;
  return true;
}

bool core_query_context(int64_t ctx, int32_t attribute, int32_t& out) {
  auto c = contexts().get(ctx);
  if (!c) return fail(kEglBadContext), false;
  switch (attribute) {
    case kConfigId: out = c->config; return true;
    case kContextClientVersion: out = c->client_version; return true;
    case kRenderBuffer: out = kBackBuffer; return true;
    default: return fail(kEglBadAttribute), false;
  }
}

bool core_query_surface(int64_t surface, int32_t attribute, int32_t& out) {
  auto s = egl_surfaces().get(surface);
  if (!s) return fail(kEglBadSurface), false;
  switch (attribute) {
    case kWidth: out = gl::surface_width(*s->surface); return true;
    case kHeight: out = gl::surface_height(*s->surface); return true;
    case kConfigId: out = s->config; return true;
    case kRenderBuffer: out = kBackBuffer; return true;
    default: return fail(kEglBadAttribute), false;
  }
}

bool core_is_window(int64_t surface) {
  auto s = egl_surfaces().get(surface);
  return s && s->window;
}

bool core_swap(Runtime& rt, int64_t handle) {
  auto s = egl_surfaces().get(handle);
  if (!s) return fail(kEglBadSurface), false;
  if (!s->window) return true;  // a pbuffer has no back buffer to show
  if (handle != t_current_draw) return fail(kEglBadSurface), false;
  gl::images_flush();
  const int64_t start = clock::monotonic_nanos(), native = s->native_surface;
  if (!retain_native_surface(native)) return fail(kEglBadNativeWindow), false;
  std::shared_ptr<void> held(nullptr, [native](void*) { release_native_surface(native); });
  const int64_t timestamp = s->timestamp;
  const bool swapped = gl::swap(*s->surface, [&rt, native, held, timestamp](std::shared_ptr<PixelBuffer> pixels, int32_t width,
                                                                            int32_t height, int64_t read_nanos) {
    const int64_t posting = clock::monotonic_nanos();
    auto listeners = core_post({native, width, height, std::move(pixels), timestamp});
    if (log::enabled(log::Level::Debug)) swap_meter().add(read_nanos, clock::monotonic_nanos() - posting);
    if (!listeners) return;
    Runtime::Scope scope(rt, "GLReader");
    listeners(rt);
  });
  if (!swapped) return fail(kEglBadAlloc), false;
  // The framebuffer then follows the window's size (a resized SurfaceView).
  int32_t w = 0, h = 0;
  if (window_size(*s, w, h)) gl::resize_surface(*s->surface, w, h);
  const int64_t now = clock::monotonic_nanos();
  swap_meter().add_swap(now - start);
  if (s->swap_interval > 0) {
    constexpr int64_t kPeriod = 16666667;  // 60 Hz, the display's rate
    const int64_t wait = s->next_swap - now;
    if (wait > 0 && !clock::precise_sleep(wait)) std::this_thread::sleep_for(std::chrono::nanoseconds(wait));
    // A late frame starts a new period: the lost ones are not caught up.
    s->next_swap = std::max(s->next_swap, now) + kPeriod;
  }
  return true;
}

bool core_swap_interval(int32_t interval) {
  if (!t_current_context) return fail(kEglBadContext), false;
  auto s = egl_surfaces().get(t_current_draw);
  if (!s) return fail(kEglBadSurface), false;
  s->swap_interval = std::clamp(interval, 0, 1);  // EGL_MIN_SWAP_INTERVAL, EGL_MAX_SWAP_INTERVAL
  return true;
}

bool core_presentation_time(int64_t surface, int64_t nanos) {
  auto s = egl_surfaces().get(surface);
  if (!s || !s->window) return fail(kEglBadSurface), false;
  s->timestamp = nanos;
  return true;
}

std::function<void(Runtime&)> core_post(Frame frame) {
  if (auto consumer = native_surface_consumer(frame.native)) {
    while (consumer->paces_producers() && !consumer->has_room(50'000'000)) {
    }
    QueuedImage image;  // of any size: whoever takes it reads the image's own
    image.pixels = std::move(frame.pixels);
    image.width = frame.width, image.height = frame.height;
    image.timestamp = frame.timestamp ? frame.timestamp : clock::monotonic_nanos();
    return consumer->queue_image(std::move(image));
  }
  int32_t w = 0, h = 0;
  if (!frame.native || !native_surface_size(frame.native, w, h)) return nullptr;
  if (w != frame.width || h != frame.height) {
    auto resized = std::make_shared<PixelBuffer>();
    resized->data = scaled(frame.pixels->data, frame.width, frame.height, w, h);
    frame.pixels = std::move(resized);
  }
  return post_native_surface_frame(frame.native, std::move(frame.pixels), w, h);
}

bool core_destroy_context(int64_t h) {
  if (!contexts().get(h)) return fail(kEglBadContext), false;
  contexts().remove(h);  // a context current somewhere lives on (shared_ptr) until released
  return true;
}

void core_finish_images(const ImageConsumer& consumer) {
  std::vector<std::shared_ptr<gl::Surface>> drawn;
  for (const auto& s : egl_surfaces().values()) {
    if (s->window && native_surface_consumer(s->native_surface).get() == &consumer) drawn.push_back(s->surface);
  }
  for (const auto& s : drawn) gl::finish(*s);
}

bool core_destroy_surface(int64_t h) {
  auto s = egl_surfaces().get(h);
  if (!s) return fail(kEglBadSurface), false;
  egl_surfaces().remove(h);  // no image more
  gl::finish(*s->surface);
  return true;
}

void core_release_thread() {
  finish_current();
  gl::make_current(nullptr, nullptr);
  t_current_context = t_current_draw = t_current_read = 0;
}

// --- Fences (EGL_KHR_fence_sync, EGL_KHR_wait_sync, EGL 1.5). Any thread may wait for an EGL fence,
// with or without a context, while a GL sync object is only known to its share group: creating the
// fence waits for the driver instead, and every later wait finds it signalled.
int64_t core_create_sync(int32_t type, bool has_attributes) {
  if (type != kSyncFence) return fail_long(kEglBadParameter), 0;
  if (has_attributes) return fail_long(kEglBadAttribute), 0;
  if (!t_current_context) return fail_long(kEglBadMatch), 0;
  using Finish = void (*)();
  auto finish = reinterpret_cast<Finish>(gl::proc("glFinish"));
  if (!finish) return fail_long(kEglBadAlloc), 0;
  gl::images_flush();
  finish();
  return syncs().add(std::make_shared<EglSync>());
}

bool core_destroy_sync(int64_t sync) {
  if (!core_sync_ok(sync)) return false;
  syncs().remove(sync);
  return true;
}

bool core_sync_ok(int64_t sync) { return syncs().get(sync) ? true : (fail(kEglBadParameter), false); }

bool core_sync_attribute(int64_t sync, int32_t attribute, int64_t& out) {
  if (!core_sync_ok(sync)) return false;
  switch (attribute) {
    case kSyncType: out = kSyncFence; return true;
    case kSyncStatus: out = kSignaled; return true;
    case kSyncCondition: out = kSyncPriorCommandsComplete; return true;
    default: return fail(kEglBadAttribute), false;
  }
}

bool core_wait_sync(int64_t sync, int32_t flags) {
  if (!t_current_context) return fail(kEglBadMatch), false;
  if (!core_sync_ok(sync)) return false;
  if (flags != 0) return fail(kEglBadParameter), false;
  return true;
}

// Only what has its code here, among the names Android's libEGL shows to applications
// (gBuiltinExtensionString, gExtensionString), which it ends with a space.
constexpr const char* kDisplayExtensions =
    "EGL_ANDROID_get_native_client_buffer EGL_ANDROID_image_native_buffer EGL_ANDROID_presentation_time "
    "EGL_ANDROID_recordable EGL_KHR_create_context EGL_KHR_fence_sync EGL_KHR_image_base "
    "EGL_KHR_surfaceless_context EGL_KHR_wait_sync ";

const char* core_query_string(int32_t name) {
  switch (name) {
    case kVendor: return "Android";
    case kVersion: return "1.4 Android META-EGL";
    case kExtensions: return kDisplayExtensions;
    case kClientApis: return "OpenGL_ES";
    default: fail(kEglBadParameter); return nullptr;
  }
}

}  // namespace aa::bridge::egl
