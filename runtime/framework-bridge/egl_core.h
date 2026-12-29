#pragma once
// EGL over the host's OpenGL (ADR-014): one display, a few configurations, contexts, window
// surfaces and pbuffers, fences. The bindings of the framework (framework_egl.cpp) and libEGL.so
// for native code (gles_native.cpp) share it; an object is the 64-bit value both hold. A function
// that fails leaves its error to eglGetError (core_take_error). None of them needs the runtime's
// lock; those that wait for images on their way (core_swap, core_make_current,
// core_destroy_surface, core_release_thread) must be called without it.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "dex-engine/runtime.h"

namespace aa::bridge {
class ImageConsumer;  // internal.h
struct PixelBuffer;
}

namespace aa::bridge::egl {

// EGL 1.4 values (egl.h, eglext.h).
constexpr int32_t kEglSuccess = 0x3000, kEglNotInitialized = 0x3001, kEglBadAlloc = 0x3003,
                  kEglBadAttribute = 0x3004, kEglBadConfig = 0x3005, kEglBadContext = 0x3006,
                  kEglBadDisplay = 0x3008, kEglBadMatch = 0x3009, kEglBadNativeWindow = 0x300B,
                  kEglBadParameter = 0x300C, kEglBadSurface = 0x300D;
constexpr int32_t kBufferSize = 0x3020, kAlphaSize = 0x3021, kBlueSize = 0x3022, kGreenSize = 0x3023,
                  kRedSize = 0x3024, kDepthSize = 0x3025, kStencilSize = 0x3026, kConfigCaveat = 0x3027,
                  kConfigId = 0x3028, kLevel = 0x3029, kMaxPbufferHeight = 0x302A, kMaxPbufferPixels = 0x302B,
                  kMaxPbufferWidth = 0x302C, kNativeRenderable = 0x302D, kNativeVisualId = 0x302E,
                  kNativeVisualType = 0x302F, kSamples = 0x3031, kSampleBuffers = 0x3032, kSurfaceType = 0x3033,
                  kTransparentType = 0x3034, kNone = 0x3038, kBindToTextureRgb = 0x3039,
                  kBindToTextureRgba = 0x303A, kMinSwapInterval = 0x303B, kMaxSwapInterval = 0x303C,
                  kLuminanceSize = 0x303D, kAlphaMaskSize = 0x303E, kColorBufferType = 0x303F,
                  kRenderableType = 0x3040, kConformant = 0x3042, kRgbBuffer = 0x308E, kHeight = 0x3056,
                  kWidth = 0x3057, kContextClientVersion = 0x3098, kRenderBuffer = 0x3086,
                  kBackBuffer = 0x3084, kVendor = 0x3053, kVersion = 0x3054, kExtensions = 0x3055,
                  kClientApis = 0x308D, kRead = 0x305A, kOpenGlEsApi = 0x30A0, kRecordableAndroid = 0x3142, kFramebufferTargetAndroid = 0x3147,
                  kDontCare = -1;
// EGL 1.5 (sync objects, platform displays).
constexpr int32_t kPlatformAndroid = 0x3141, kSyncPriorCommandsComplete = 0x30F0, kSyncStatus = 0x30F1,
                  kSignaled = 0x30F2, kConditionSatisfied = 0x30F6, kSyncType = 0x30F7, kSyncCondition = 0x30F8,
                  kSyncFence = 0x30F9;
constexpr int32_t kWindowBit = 0x4, kPbufferBit = 0x1, kOpenGlEsBit = 0x1, kOpenGlEs2Bit = 0x4,
                  kOpenGlEs3Bit = 0x40;

constexpr int64_t kDisplay = 1;
using Attributes = std::vector<std::pair<int32_t, int32_t>>;

// The configurations offered (EGLConfig ids 1..).
struct Config {
  int32_t id, red, green, blue, alpha, depth, stencil;
};
const Config* config_of(int64_t id);
int32_t attribute_of(const Config& c, int32_t attribute);  // -1: no such attribute

// Sets the thread's error; 0, the failure of every EGL function.
uint64_t fail(int32_t error);
uint64_t fail_long(int32_t error);
int32_t core_take_error();  // eglGetError: resets it

int64_t core_get_display();  // the default display, 0 without an OpenGL driver
bool core_display_ok(int64_t display);
bool core_initialize(int64_t display);
bool core_terminate(int64_t display);
int32_t core_init_count();
const char* core_query_string(int32_t name);
constexpr const char* kClientExtensions = "EGL_EXT_client_extensions EGL_KHR_platform_android ";

std::vector<const Config*> core_choose(const Attributes& wanted);
std::vector<const Config*> core_all_configs();

int64_t core_create_context(int64_t config, int64_t share, const Attributes& attribs);
bool core_destroy_context(int64_t h);
bool core_query_context(int64_t ctx, int32_t attribute, int32_t& out);

// The size native code gives the buffers of its window (ANativeWindow_setBuffersGeometry), 0 for
// the window's own; the compositor scales them.
struct WindowGeometry {
  std::atomic<int32_t> width{0}, height{0};
};
// `native`: the Android Surface's native object; `geometry` may be null.
int64_t core_create_window(int64_t config, int64_t native, std::shared_ptr<WindowGeometry> geometry = nullptr);
int64_t core_create_pbuffer(int64_t config, const Attributes& attribs);
bool core_destroy_surface(int64_t h);
bool core_query_surface(int64_t surface, int32_t attribute, int32_t& out);
bool core_is_window(int64_t surface);

bool core_make_current(int64_t draw, int64_t read, int64_t ctx);
int64_t core_current_context();
int64_t core_current_surface(int32_t which);  // kRead, or the draw surface
void core_release_thread();

// eglSwapBuffers, without the runtime's lock: the image goes to the context's reader thread, which
// posts it to the Android Surface, and the application draws the next one meanwhile. A pbuffer has
// nothing to show. Waits for the surface's next frame period when its swap interval is 1 (the
// default): a render loop draws at the display's rate, as Android's buffer queue makes it.
bool core_swap(rt::Runtime& rt, int64_t surface);
bool core_swap_interval(int32_t interval);  // of the thread's current draw surface
// eglPresentationTimeANDROID: the timestamp of a window's images from the next one on, which a
// SurfaceTexture gives back; a window shows them at once.
bool core_presentation_time(int64_t surface, int64_t nanos);

// An image for an Android Surface (its native object), at the size of its buffers or not: scaled
// then. As post_native_surface_frame for the runtime's lock and what it returns.
struct Frame {
  int64_t native = 0;
  int32_t width = 0, height = 0;
  std::shared_ptr<PixelBuffer> pixels;
  int64_t timestamp = 0;  // of the image (eglPresentationTimeANDROID), 0: when it is posted
};
std::function<void(rt::Runtime&)> core_post(Frame frame);

// Waits, without the runtime's lock, until the images that eglSwapBuffers has taken for this consumer are in
// its queue: on Android they are when it returns.
void core_finish_images(const ImageConsumer& consumer);

int64_t core_create_sync(int32_t type, bool has_attributes);
bool core_destroy_sync(int64_t sync);
bool core_sync_ok(int64_t sync);
bool core_sync_attribute(int64_t sync, int32_t attribute, int64_t& out);
bool core_wait_sync(int64_t sync, int32_t flags);

}  // namespace aa::bridge::egl
