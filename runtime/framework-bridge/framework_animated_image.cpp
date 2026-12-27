// android.graphics.drawable.AnimatedImageDrawable (jni/AnimatedImageDrawable.cpp) and
// android.graphics.Movie (jni/Movie.cpp) of Android 17, over animated_image.h. Each signature is
// checked against framework.jar.
//
// The windows here are drawn in software: nDraw gives the delay until the next image and the
// framework's Java schedules the next drawing (scheduleSelf, invalidateSelf) and posts
// onAnimationEnd, on the application's own thread. No thread of the host takes part.
//
// Handle tables: 0x1143 (AnimatedImageDrawable), 0x1144 (Movie).
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/animated_image.h"
#include "framework-bridge/framework_images.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/skia_bridge.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkImage.h"
#include "include/core/SkRect.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;
using S = rt::ApiStatus;

struct MovieState {
  std::mutex lock;
  std::unique_ptr<GifMovie> movie;
};

HandleTable<AnimatedImage>& animated_images() {
  static auto* t = new HandleTable<AnimatedImage>(0x1143);  // never destroyed
  return *t;
}
HandleTable<MovieState>& movies() {
  static auto* t = new HandleTable<MovieState>(0x1144);  // never destroyed
  return *t;
}

std::shared_ptr<AnimatedImage> animated_image(Runtime& rt, int64_t handle) {
  auto image = animated_images().get(handle);
  if (!image) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] AnimatedImageDrawable invalide");
  return image;
}

// GraphicsJNI::jrect_to_irect.
SkIRect rect_of(Runtime& rt, Handle rect) {
  rt::Object& o = rt.nonnull(rect, "Rect");
  auto side = [&](const char* name) { return int32_t(o.fields.at(find_field(o.klass, name, "I")->slot)); };
  return SkIRect::MakeLTRB(side("left"), side("top"), side("right"), side("bottom"));
}

// AnimatedImageDrawable_nCreate.
uint64_t create_animated_image(Runtime& rt, NativeArgs& a) {
  auto io_exception = [&](const char* message) { rt.throw_new("Ljava/io/IOException;", message); };
  const int64_t decoder_handle = a.i64(0);
  const Handle java_decoder = a.h(2);
  const int32_t width = a.i32(3), height = a.i32(4);
  if (decoder_handle == 0) io_exception("Cannot create AnimatedImageDrawable from null!");
  std::shared_ptr<EncodedImage> codec = image_decoder_codec(rt, decoder_handle);
  if (!codec) io_exception("Failed to create drawable");
  const SkIRect crop = a.h(8) == kNull ? SkIRect::MakeWH(width, height) : rect_of(rt, a.h(8));
  sk_sp<SkColorSpace> color_space = skia_color_space(rt, a.i64(5));
  sk_sp<SkPicture> picture;
  if (java_decoder != kNull) {
    picture = record_picture(rt, crop.width(), crop.height(), [&](int64_t canvas) {
      const uint64_t bits = uint64_t(canvas);
      Handle java_canvas = construct(rt, "Landroid/graphics/Canvas;", "(J)V", {uint32_t(bits), uint32_t(bits >> 32)});
      post_process_and_release(rt, java_decoder, java_canvas);
    });
  }
  std::shared_ptr<AnimatedImage> image =
      AnimatedImage::make(*codec, width, height, crop, std::move(picture), std::move(color_space), a.z(7));
  if (!image) io_exception("Failed to create drawable");
  return rt::ret_long(animated_images().add(std::move(image)));
}

// A native that reads or changes one drawable.
template <typename Fn>
rt::NativeFn with_image(Fn fn) {
  return [fn](Runtime& rt, NativeArgs& a) -> uint64_t { return fn(*animated_image(rt, a.i64(0)), a); };
}

void register_animated_image_drawable(rt::NativeRegistry& r) {
  const char* ai = "Landroid/graphics/drawable/AnimatedImageDrawable;";
  static const int64_t free_function = register_free_function([](int64_t h) { animated_images().remove(h); });

  r.bind(ai, "nCreate", "(JLandroid/graphics/ImageDecoder;IIJZLandroid/graphics/Rect;)J", create_animated_image);
  r.bind(ai, "nGetNativeFinalizer", "()J",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(free_function); });
  r.bind(ai, "nDraw", "(JJ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const auto image = animated_image(rt, a.i64(0));
    const bool display_list = canvas_is_display_list(rt, a.i64(2));
    int64_t next = 0;
    with_skia_canvas(rt, a.i64(2), [&](SkCanvas* canvas) {
      if (display_list) image->draw_still(canvas);
      else next = image->draw(canvas, clock::monotonic_nanos());
    });
    return rt::ret_long(next);
  }, S::kPartial, "dans un RenderNode de l'application, l'image du moment, sans animation");
  r.bind(ai, "nSetAlpha", "(JI)V", with_image([](AnimatedImage& image, NativeArgs& a) -> uint64_t {
    image.set_alpha(a.i32(2));
    return 0;
  }));
  r.bind(ai, "nGetAlpha", "(J)I",
         with_image([](AnimatedImage& image, NativeArgs&) -> uint64_t { return rt::ret_int(image.alpha()); }));
  r.bind(ai, "nSetColorFilter", "(JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    animated_image(rt, a.i64(0))->set_color_filter(skia_color_filter(rt, a.i64(2)));
    return 0;
  });
  r.bind(ai, "nIsRunning", "(J)Z",
         with_image([](AnimatedImage& image, NativeArgs&) -> uint64_t { return rt::ret_bool(image.running()); }));
  r.bind(ai, "nStart", "(J)Z",
         with_image([](AnimatedImage& image, NativeArgs&) -> uint64_t { return rt::ret_bool(image.start()); }));
  r.bind(ai, "nStop", "(J)Z",
         with_image([](AnimatedImage& image, NativeArgs&) -> uint64_t { return rt::ret_bool(image.stop()); }));
  r.bind(ai, "nGetRepeatCount", "(J)I", with_image([](AnimatedImage& image, NativeArgs&) -> uint64_t {
    return rt::ret_int(image.repetition_count());
  }));
  r.bind(ai, "nSetRepeatCount", "(JI)V", with_image([](AnimatedImage& image, NativeArgs& a) -> uint64_t {
    image.set_repetition_count(a.i32(2));
    return 0;
  }));
  // HWUI's listener is only called by the render thread, for an image in a display list; on a
  // software canvas Java learns the end from nDraw. The condition on the thread is the same.
  r.bind(ai, "nSetOnAnimationEndListener", "(JLjava/lang/ref/WeakReference;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           animated_image(rt, a.i64(0));
           if (a.h(2) != kNull && current_message_queue() == 0) {
             rt.throw_new("Ljava/lang/IllegalStateException;",
                          "Must set AnimatedImageDrawable's AnimationCallback on a thread with a looper!");
           }
           return 0;
         });
  // JniFrameRateHintListener: callOnFrameRateHint on the Looper of the thread that set it.
  r.bind(ai, "nSetOnFrameRateHintListener", "(JLjava/lang/ref/WeakReference;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           const auto image = animated_image(rt, a.i64(0));
           if (a.h(2) == kNull) {
             image->set_frame_rate_listener(nullptr);
             return 0;
           }
           const int64_t queue = current_message_queue();
           if (queue == 0) {
             rt.throw_new("Ljava/lang/IllegalStateException;",
                          "Must set AnimatedImageDrawable's OnFrameRateHintListener on a thread with a looper!");
           }
           image->set_frame_rate_listener([&rt, queue, drawable = rt::GlobalRef(rt, a.h(2))](float fps) {
             try {
               post_queue_callback(rt, queue, clock::monotonic_nanos(), [drawable, fps](Runtime& rt2) {
                 uint32_t bits;
                 static_assert(sizeof bits == sizeof fps);
                 std::memcpy(&bits, &fps, sizeof bits);
                 rt2.call_static("Landroid/graphics/drawable/AnimatedImageDrawable;", "callOnFrameRateHint",
                                 "(Ljava/lang/ref/WeakReference;F)V", {drawable.get(), bits});
               });
             } catch (const rt::JavaThrow&) {
               // The Looper of that thread has quit: nobody is left to be told.
             }
           });
           return 0;
         });
  r.bind(ai, "nNativeByteSize", "(J)J", with_image([](AnimatedImage& image, NativeArgs&) -> uint64_t {
    return rt::ret_long(int64_t(image.byte_size()));
  }));
  r.bind(ai, "nSetMirrored", "(JZ)V", with_image([](AnimatedImage& image, NativeArgs& a) -> uint64_t {
    image.set_mirrored(a.z(2));
    return 0;
  }));
  r.bind(ai, "nSetBounds", "(JLandroid/graphics/Rect;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    animated_image(rt, a.i64(0))->set_bounds(SkRect::Make(rect_of(rt, a.h(2))));
    return 0;
  });
  r.bind(ai, "nSetFilterBitmap", "(JZ)Z", with_image([](AnimatedImage& image, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(image.set_filter_bitmap(a.z(2)));
  }));
  r.bind(ai, "nGetFilterBitmap", "(J)Z", with_image([](AnimatedImage& image, NativeArgs&) -> uint64_t {
    return rt::ret_bool(image.filter_bitmap());
  }));
}

// --- Movie ---------------------------------------------------------------------------------------

// create_jmovie.
Handle new_movie(Runtime& rt, std::vector<uint8_t> data) {
  auto state = std::make_shared<MovieState>();
  state->movie = GifMovie::open(std::move(data));
  if (!state->movie) return kNull;
  const uint64_t handle = uint64_t(movies().add(std::move(state)));
  return construct(rt, "Landroid/graphics/Movie;", "(J)V", {uint32_t(handle), uint32_t(handle >> 32)});
}

// A native of a Movie object: fn(movie, args), the object being the first of them.
template <typename Fn>
rt::NativeFn with_movie(Fn fn) {
  return [fn](Runtime& rt, NativeArgs& a) -> uint64_t {
    rt::Object& o = rt.nonnull(a.h(0), "Movie");
    const uint32_t slot = find_field(o.klass, "mNativeMovie", "J")->slot;
    const auto state = movies().get(int64_t(uint64_t(o.fields.at(slot)) | (uint64_t(o.fields.at(slot + 1)) << 32)));
    if (!state) rt.throw_new("Ljava/lang/IllegalStateException;", "[AnyAndroid] Movie invalide");
    std::lock_guard<std::mutex> guard(state->lock);
    return fn(rt, *state->movie, a);
  };
}

void register_movie(rt::NativeRegistry& r) {
  const char* mv = "Landroid/graphics/Movie;";
  r.bind(mv, "decodeByteArray", "([BII)Landroid/graphics/Movie;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(0) == kNull) rt.throw_npe("data");
    const rt::ArrayObject& array = rt.array(a.h(0), "byte[]");
    const int64_t offset = a.i32(1), length = a.i32(2);
    if (offset < 0 || length < 0 || offset + length > int64_t(array.length)) {
      rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "");
    }
    return new_movie(rt, std::vector<uint8_t>(array.data.data() + offset, array.data.data() + offset + length));
  });
  r.bind(mv, "nativeDecodeAsset", "(J)Landroid/graphics/Movie;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const std::vector<uint8_t>* bytes = asset_data(a.i64(0));
    return bytes ? new_movie(rt, *bytes) : kNull;
  });
  r.bind(mv, "nativeDecodeStream", "(Ljava/io/InputStream;)Landroid/graphics/Movie;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           if (a.h(0) == kNull) rt.throw_npe("istream");
           return new_movie(rt, read_input_stream(rt, a.h(0)));
         });
  r.bind(mv, "nativeDestructor", "(J)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    movies().remove(a.i64(0));
    return 0;
  });
  r.bind(mv, "width", "()I", with_movie([](Runtime&, GifMovie& m, NativeArgs&) { return rt::ret_int(m.width()); }));
  r.bind(mv, "height", "()I", with_movie([](Runtime&, GifMovie& m, NativeArgs&) { return rt::ret_int(m.height()); }));
  // "how to compute?": false, whatever the file.
  r.bind(mv, "isOpaque", "()Z", with_movie([](Runtime&, GifMovie&, NativeArgs&) { return rt::ret_bool(false); }));
  r.bind(mv, "duration", "()I",
         with_movie([](Runtime&, GifMovie& m, NativeArgs&) { return rt::ret_int(int32_t(m.duration())); }));
  r.bind(mv, "setTime", "(I)Z", with_movie([](Runtime&, GifMovie& m, NativeArgs& a) {
    return rt::ret_bool(m.set_time(uint32_t(a.i32(1))));
  }));
  r.bind(mv, "nDraw", "(JFFJ)V", with_movie([](Runtime& rt, GifMovie& m, NativeArgs& a) -> uint64_t {
    const SkBitmap& bitmap = m.bitmap();
    if (!bitmap.readyToDraw()) return 0;
    // A copy: the movie draws its next image into the same pixels, and the canvas may be recorded.
    draw_canvas_image(rt, a.i64(1), SkImages::RasterFromPixmapCopy(bitmap.pixmap()), a.f32(3), a.f32(4), a.i64(5));
    return 0;
  }));
}

}  // namespace

void register_framework_animated_images(rt::NativeRegistry& r) {
  register_animated_image_drawable(r);
  register_movie(r);
}

}  // namespace aa::bridge
