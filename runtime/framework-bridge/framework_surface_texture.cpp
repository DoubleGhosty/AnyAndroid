// android.graphics.SurfaceTexture: images of a producer (a video decoder, a Canvas, OpenGL ES) as an
// external texture of the application's OpenGL ES context. After android_graphics_SurfaceTexture.cpp,
// SurfaceTexture.cpp and EGLConsumer.cpp (libs/nativedisplay) and BufferQueueProducer::queueBuffer of
// Android 17 (android-17.0.0_r1).
//
// Each producer draws into a Surface of the queue made here (new Surface(surfaceTexture),
// eglCreateWindowSurface, ANativeWindow_fromSurface); queue_image takes its images. As both ends
// belong to the application, an image still waiting is replaced by the next one, and only an image
// that found the queue empty is announced (onFrameAvailable); a decoder may ask that none be dropped
// (KEY_ALLOW_FRAME_DROP), and then waits for room. updateTexImage copies the oldest image into the
// texture, where Android binds the producer's buffer itself: a copy to the GPU for each image.
//
// Not done: single buffer mode (its images are copied like the others), SurfaceTexture shown by a
// TextureView (hardware view rendering, ADR-006), crops, onSetFrameRate.
//
// Handle table: 0x1142 (one entry per SurfaceTexture, in mSurfaceTexture).
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>

#include "common/log.h"
#include "dex-engine/jni.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/egl_core.h"
#include "framework-bridge/gles_host.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr const char* kClass = "Landroid/graphics/SurfaceTexture;";
// utils/Errors.h.
constexpr int32_t kOk = 0, kNoInit = -19, kInvalidOperation = -38;
constexpr uint32_t kTextureExternal = 0x8D65;

// Images queued without being taken beyond which a producer that drops none waits: the buffers a
// decoder can have in the queue while it fills the others.
constexpr size_t kQueued = 3;

// A column-major 4x4 matrix (ui/mat4.h).
using Matrix = std::array<float, 16>;
constexpr Matrix kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
constexpr Matrix kFlipH{-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1};
constexpr Matrix kFlipV{1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 0, 1, 0, 1};
constexpr Matrix kRot90{0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1};

Matrix product(const Matrix& a, const Matrix& b) {
  Matrix out{};
  for (size_t column = 0; column < 4; ++column) {
    for (size_t row = 0; row < 4; ++row) {
      for (size_t k = 0; k < 4; ++k) out[column * 4 + row] += a[k * 4 + row] * b[column * 4 + k];
    }
  }
  return out;
}

// SurfaceTexture::computeTransformMatrix, for a whole image (no crop).
Matrix transform_matrix(uint32_t transform) {
  Matrix m = kIdentity;
  if (transform & 1) m = product(m, kFlipH);  // NATIVE_WINDOW_TRANSFORM_FLIP_H
  if (transform & 2) m = product(m, kFlipV);  // ..._FLIP_V
  if (transform & 4) m = product(m, kRot90);  // ..._ROT_90
  return product(kFlipV, m);                  // the image's first row is its top one
}

// What a released texture shows (EGLConsumer's debug texture, drawn with the index it uses).
QueuedImage released_image() {
  constexpr int32_t kWidth = 15, kHeight = 12;
  QueuedImage image;
  image.pixels = std::make_shared<PixelBuffer>();
  image.width = kWidth, image.height = kHeight;
  for (int32_t y = 0; y < kHeight; ++y) {
    for (int32_t x = 0; x < kWidth; ++x) {
      const int32_t at = x + y;
      const bool drawn = at == 20 || at == 21 || at == 23 || at == 24;
      image.pixels->data.push_back(drawn ? 0xFF000000u : 0xFFFFFFFFu);
    }
  }
  return image;
}

// Puts an image into the external texture `name` of the current context, and leaves it bound.
void upload(uint32_t name, const QueuedImage& image) {
  using gl::GlProc;
  static GlProc<void (*)(uint32_t, uint32_t)> bind_texture("glBindTexture");
  static GlProc<void (*)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void*)> texture(
      "glTexImage2D");
  constexpr uint32_t kTexture2d = 0x0DE1, kRgba = 0x1908, kUnsignedByte = 0x1401;
  gl::PlainRows rows(gl::PlainRows::Way::kUnpack);
  bind_texture(kTextureExternal, name);
  texture(kTexture2d, 0, int32_t(kRgba), image.width, image.height, 0, kRgba, kUnsignedByte, image.pixels->data.data());
}

class SurfaceTexture final : public ImageConsumer, public std::enable_shared_from_this<SurfaceTexture> {
 public:
  SurfaceTexture(bool detached, uint32_t texture) : attached_(!detached), texture_(detached ? 0 : texture) {}

  // --- The producers' side ---

  bool default_size(int32_t& width, int32_t& height) override {
    std::lock_guard<std::mutex> guard(lock_);
    width = width_, height = height_;
    return !abandoned_;
  }

  std::function<void(Runtime&)> queue_image(QueuedImage image) override {
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (abandoned_ || !image.pixels || image.width <= 0 || image.height <= 0) return nullptr;
      if (!queue_.empty() && queue_.back().droppable) {
        queue_.back() = std::move(image);  // onFrameReplaced: nobody is told
        return nullptr;
      }
      queue_.push_back(std::move(image));
    }
    return [self = shared_from_this()](Runtime& rt) {
      // Held by the runtime's lock, as the calls that let it go are made with it.
      const std::shared_ptr<rt::GlobalRef> weak = self->java_;
      if (weak) rt.call_static(kClass, "postEventFromNative", "(Ljava/lang/ref/WeakReference;)V", {weak->get()});
    };
  }

  bool has_room(int64_t nanos) override {
    std::unique_lock<std::mutex> guard(lock_);
    return taken_.wait_for(guard, std::chrono::nanoseconds(nanos), [&] { return abandoned_ || queue_.size() < kQueued; });
  }

  // --- The application's side: the natives of SurfaceTexture ---

  // With the runtime's lock: the WeakReference onFrameAvailable is told through, null for nobody.
  void listen(std::shared_ptr<rt::GlobalRef> java) { java_ = std::move(java); }

  int32_t set_default_size(int32_t width, int32_t height) {
    std::lock_guard<std::mutex> guard(lock_);
    if (abandoned_) return kNoInit;
    if (width <= 0 || height <= 0) return kOk;  // BufferQueueConsumer refuses it, and the size stays
    width_ = width, height_ = height;
    return kOk;
  }

  // Without the runtime's lock, on the thread of the OpenGL ES context: so are the four below.
  int32_t update() {
    std::lock_guard<std::mutex> one(gl_lock_);
    QueuedImage image;
    bool fresh = false;
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (abandoned_) return error("updateTexImage: SurfaceTexture is abandoned!", kNoInit);
      if (!attached_) return error("updateTexImage: SurfaceTexture is not attached!", kInvalidOperation);
      if (!same_context()) return kInvalidOperation;
      if (!queue_.empty()) {
        image = std::move(queue_.front());
        queue_.pop_front();
        fresh = true;
      }
    }
    if (!fresh) {
      static gl::GlProc<void (*)(uint32_t, uint32_t)> bind("glBindTexture");
      bind(kTextureExternal, texture_);  // bound even when nothing is new
      return kOk;
    }
    taken_.notify_all();
    upload(texture_, image);
    std::lock_guard<std::mutex> guard(lock_);
    matrix_ = transform_matrix(image.transform);
    timestamp_ = image.timestamp;
    data_space_ = image.data_space;
    current_ = std::move(image);
    released_ = false;
    return kOk;
  }

  int32_t release_image() {
    std::lock_guard<std::mutex> one(gl_lock_);
    bool attached = false;
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (abandoned_) return error("releaseTexImage: SurfaceTexture is abandoned!", kNoInit);
      if (attached_ && !same_context(true)) return kInvalidOperation;
      if (!current_.pixels) return kOk;
      current_ = {};
      released_ = true;
      timestamp_ = 0;
      data_space_ = 0;
      attached = attached_;
    }
    if (attached) upload(texture_, released_image());
    return kOk;
  }

  int32_t detach() {
    std::lock_guard<std::mutex> one(gl_lock_);
    std::lock_guard<std::mutex> guard(lock_);
    if (abandoned_) return error("detachFromContext: abandoned SurfaceTexture", kNoInit);
    if (!attached_) return error("detachFromContext: SurfaceTexture is not attached to a GL context", kInvalidOperation);
    const int64_t current = egl::core_current_context();
    if (context_ != 0 && context_ != current) return error("detachFromContext: invalid current EGLContext", kInvalidOperation);
    if (current != 0) {
      static gl::GlProc<void (*)(int32_t, const uint32_t*)> remove("glDeleteTextures");
      remove(1, &texture_);
    }
    context_ = 0;
    attached_ = false;
    return kOk;
  }

  int32_t attach(uint32_t texture) {
    std::lock_guard<std::mutex> one(gl_lock_);
    QueuedImage image;
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (abandoned_) return error("attachToContext: abandoned SurfaceTexture", kNoInit);
      if (attached_) return error("attachToContext: SurfaceTexture is already attached to a context", kInvalidOperation);
      const int64_t current = egl::core_current_context();
      if (current == 0) return error("attachToContext: invalid current EGLContext", kInvalidOperation);
      context_ = current;
      texture_ = texture;
      attached_ = true;
      image = current_;
      if (!image.pixels && released_) image = released_image();
    }
    if (image.pixels) {
      upload(texture, image);
    } else {
      static gl::GlProc<void (*)(uint32_t, uint32_t)> bind("glBindTexture");
      bind(kTextureExternal, texture);
    }
    return kOk;
  }

  // release(): the producers' images go nowhere from now on.
  void abandon() {
    {
      std::lock_guard<std::mutex> guard(lock_);
      abandoned_ = true;
      queue_.clear();
      current_ = {};
    }
    taken_.notify_all();
  }

  bool abandoned() {
    std::lock_guard<std::mutex> guard(lock_);
    return abandoned_;
  }
  Matrix matrix() {
    std::lock_guard<std::mutex> guard(lock_);
    return matrix_;
  }
  int64_t timestamp() {
    std::lock_guard<std::mutex> guard(lock_);
    return timestamp_;
  }
  int32_t data_space() {
    std::lock_guard<std::mutex> guard(lock_);
    return data_space_;
  }

 private:
  static int32_t error(const char* message, int32_t status) {
    log::error("SurfaceTexture", message);
    return status;
  }

  // checkAndUpdateEglStateLocked: always in the context of the first call.
  bool same_context(bool only_check = false) {
    const int64_t current = egl::core_current_context();
    if (!only_check && context_ == 0) context_ = current;
    if (current != 0 && context_ == current) return true;
    log::error("SurfaceTexture", "checkAndUpdateEglState: invalid current EGLContext");
    return false;
  }

  std::mutex gl_lock_;  // one call at a time that touches the texture; taken before lock_
  std::mutex lock_;
  std::condition_variable taken_;
  std::deque<QueuedImage> queue_;
  QueuedImage current_;    // the texture's, for attachToGLContext
  bool released_ = false;  // releaseTexImage was the last to change the texture
  bool attached_ = true, abandoned_ = false;
  uint32_t texture_ = 0;
  int64_t context_ = 0;
  int32_t width_ = 1, height_ = 1;
  Matrix matrix_ = kIdentity;
  int64_t timestamp_ = 0;
  int32_t data_space_ = 0;
  std::shared_ptr<rt::GlobalRef> java_;  // with the runtime's lock
};

HandleTable<SurfaceTexture>& textures() {
  static auto* t = new HandleTable<SurfaceTexture>(0x1142);  // never destroyed
  return *t;
}

int64_t get_long(Runtime& rt, Handle thiz, const char* name) {
  rt::Object& o = rt.nonnull(thiz, "SurfaceTexture");
  rt::Field* f = find_field(o.klass, name, "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", name);
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

int64_t swap_long(Runtime& rt, Handle thiz, const char* name, int64_t v) {
  const int64_t old = get_long(rt, thiz, name);
  rt::Object& o = *rt.object(thiz);
  rt::Field* f = find_field(o.klass, name, "J");
  o.fields.at(f->slot) = uint32_t(uint64_t(v));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(v) >> 32);
  return old;
}

// The natives crash without their native object; an exception here.
std::shared_ptr<SurfaceTexture> texture_of(Runtime& rt, Handle thiz) {
  auto t = textures().get(get_long(rt, thiz, "mSurfaceTexture"));
  if (!t) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] SurfaceTexture sans objet natif");
  return t;
}

int32_t without_lock(Runtime& rt, const std::function<int32_t()>& call) {
  int32_t status = kOk;
  rt.run_blocking([&] { status = call(); });
  return status;
}

// --- libandroid (native/android/surface_texture_jni.cpp, libs/nativedisplay/surfacetexture/surface_texture.cpp) ---

// ASurfaceTexture: its own hold of the consumer and of the producer's Surface.
struct NativeTexture {
  std::shared_ptr<SurfaceTexture> consumer;
  int64_t producer = 0;  // one reference
  NativeTexture(std::shared_ptr<SurfaceTexture> c, int64_t p) : consumer(std::move(c)), producer(retain_native_surface(p) ? p : 0) {}
  ~NativeTexture() {
    if (producer) release_native_surface(producer);
  }
  NativeTexture(const NativeTexture&) = delete;
  NativeTexture& operator=(const NativeTexture&) = delete;
};

NativeTexture* AA_SYSV st_from_java(JNIEnv* env, jobject object) {
  if (!env || !object) return nullptr;
  const JNINativeInterface* f = env->functions;
  jclass cls = f->FindClass(env, "android/graphics/SurfaceTexture");
  if (!cls) return f->ExceptionClear(env), nullptr;
  std::shared_ptr<SurfaceTexture> consumer;
  int64_t producer = 0;
  if (f->IsInstanceOf(env, object, cls)) {
    if (jfieldID id = f->GetFieldID(env, cls, "mSurfaceTexture", "J")) consumer = textures().get(f->GetLongField(env, object, id));
    if (jfieldID id = f->GetFieldID(env, cls, "mProducer", "J")) producer = f->GetLongField(env, object, id);
  }
  f->DeleteLocalRef(env, cls);
  if (!consumer) return nullptr;  // finalized: Android keeps a null consumer, and crashes when it is used
  return new NativeTexture{std::move(consumer), producer};
}

void AA_SYSV st_release(NativeTexture* t) { delete t; }
void* AA_SYSV st_window(NativeTexture* t) { return t ? native_window_of(t->producer) : nullptr; }
int32_t AA_SYSV st_attach(NativeTexture* t, uint32_t texture) { return t->consumer->attach(texture); }
int32_t AA_SYSV st_detach(NativeTexture* t) { return t->consumer->detach(); }
int32_t AA_SYSV st_update(NativeTexture* t) { return t->consumer->update(); }
void AA_SYSV st_matrix(NativeTexture* t, float* out) {
  const Matrix m = t->consumer->matrix();
  std::memcpy(out, m.data(), sizeof m);
}
int64_t AA_SYSV st_timestamp(NativeTexture* t) { return t->consumer->timestamp(); }

template <typename Fn>
void* addr(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}

}  // namespace

void* surface_texture_symbol(std::string_view name) {
  static const std::pair<std::string_view, void*> all[] = {
      {"ASurfaceTexture_fromSurfaceTexture", addr(&st_from_java)}, {"ASurfaceTexture_release", addr(&st_release)},
      {"ASurfaceTexture_acquireANativeWindow", addr(&st_window)},  {"ASurfaceTexture_attachToGLContext", addr(&st_attach)},
      {"ASurfaceTexture_detachFromGLContext", addr(&st_detach)},   {"ASurfaceTexture_updateTexImage", addr(&st_update)},
      {"ASurfaceTexture_getTransformMatrix", addr(&st_matrix)},    {"ASurfaceTexture_getTimestamp", addr(&st_timestamp)},
  };
  for (const auto& [known, fn] : all) {
    if (known == name) return fn;
  }
  return nullptr;
}

int64_t surface_texture_producer(Runtime& rt, Handle surface_texture) {
  return get_long(rt, surface_texture, "mProducer");
}

void register_framework_surface_texture(rt::NativeRegistry& r) {
  using S = rt::ApiStatus;
  r.bind(kClass, "nativeInit", "(ZIZLjava/lang/ref/WeakReference;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = std::make_shared<SurfaceTexture>(a.z(1), uint32_t(a.i32(2)));
    t->listen(std::make_shared<rt::GlobalRef>(rt, a.h(4)));
    swap_long(rt, a.h(0), "mProducer", consumer_surface(t));
    swap_long(rt, a.h(0), "mSurfaceTexture", textures().add(std::move(t)));
    return 0;
  }, S::kPartial, "images copiées dans la texture ; mode à un tampon servi comme l'autre");
  r.bind(kClass, "nativeFinalize", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (auto t = textures().get(get_long(rt, a.h(0), "mSurfaceTexture"))) {
      t->listen(nullptr);
      t->abandon();
    }
    const int64_t texture = swap_long(rt, a.h(0), "mSurfaceTexture", 0), producer = swap_long(rt, a.h(0), "mProducer", 0);
    if (texture) textures().remove(texture);
    if (producer) release_native_surface(producer);
    return 0;
  });
  r.bind(kClass, "nativeSetDefaultBufferSize", "(II)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    texture_of(rt, a.h(0))->set_default_size(a.i32(1), a.i32(2));
    return 0;
  });
  r.bind(kClass, "nativeUpdateTexImage", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = texture_of(rt, a.h(0));
    const int32_t status = without_lock(rt, [&] { return t->update(); });
    if (status == kInvalidOperation) {
      rt.throw_new("Ljava/lang/IllegalStateException;", "Unable to update texture contents (see logcat for details)");
    }
    if (status < 0) rt.throw_new("Ljava/lang/RuntimeException;", "Error during updateTexImage (see logcat for details)");
    return 0;
  });
  r.bind(kClass, "nativeReleaseTexImage", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = texture_of(rt, a.h(0));
    const int32_t status = without_lock(rt, [&] { return t->release_image(); });
    if (status == kInvalidOperation) {
      rt.throw_new("Ljava/lang/IllegalStateException;", "Unable to release texture contents (see logcat for details)");
    }
    if (status < 0) rt.throw_new("Ljava/lang/RuntimeException;", "Error during updateTexImage (see logcat for details)");
    return 0;
  });
  r.bind(kClass, "nativeDetachFromGLContext", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = texture_of(rt, a.h(0));
    return rt::ret_int(without_lock(rt, [&] { return t->detach(); }));
  });
  r.bind(kClass, "nativeAttachToGLContext", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto t = texture_of(rt, a.h(0));
    const uint32_t name = uint32_t(a.i32(1));
    return rt::ret_int(without_lock(rt, [&] { return t->attach(name); }));
  });
  r.bind(kClass, "nativeGetTransformMatrix", "([F)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const Matrix m = texture_of(rt, a.h(0))->matrix();
    std::memcpy(rt.array(a.h(1), "float[]").data.data(), m.data(), sizeof m);  // 16 values: checked by getTransformMatrix
    return 0;
  });
  r.bind(kClass, "nativeGetTimestamp", "()J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_long(texture_of(rt, a.h(0))->timestamp());
  });
  r.bind(kClass, "nativeGetDataSpace", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(texture_of(rt, a.h(0))->data_space());
  });
  r.bind(kClass, "nativeRelease", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    texture_of(rt, a.h(0))->abandon();
    return 0;
  });
  r.bind(kClass, "nativeIsReleased", "()Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(texture_of(rt, a.h(0))->abandoned());
  });
}

}  // namespace aa::bridge
