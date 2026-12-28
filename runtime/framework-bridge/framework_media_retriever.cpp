// android.media.MediaMetadataRetriever natives (android_media_MediaMetadataRetriever.cpp and
// MetadataRetrieverClient.cpp of android-17.0.0_r1) over the retriever of media_retriever.h, in this process
// (no media server).
//
// - _setDataSource: a path or file:// URI, a file descriptor with offset and length, or a MediaDataSource
//   (copied, and closed with the retriever or by the next source). A source that nothing reads is the JNI's
//   RuntimeException with its status, and the one before stays.
// - nativeExtractMetadata, getEmbeddedPicture.
// - _getFrameAtTime (getFrameAtTime and getScaledFrameAtTime), _getFrameAtIndex: a Bitmap of the size decoded,
//   turned as the file says, then scaled by Bitmap.createScaledBitmap when its display size or the one asked for
//   differs. ARGB_8888, or RGB_565 when BitmapParams asks for it (a Bitmap here keeps 32 bits a pixel: the
//   colours are the 65536 of that format).
//
// Not done: http sources (no MediaHTTPService), the images of a HEIF file (_getImageAtIndex and
// getThumbnailImageAtIndex find none, as for a file without one), RGBA_1010102 for a 10-bit video.
//
// Handle table: 0x114E (one entry per retriever, in MediaMetadataRetriever.mNativeContext).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "common/log.h"
#include "common/text.h"
#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/media_retriever.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

constexpr const char* kIllegalArgument = "Ljava/lang/IllegalArgumentException;";
constexpr const char* kConfig = "Landroid/graphics/Bitmap$Config;";
constexpr int32_t kArgb8888 = 5, kRgb565 = 3;  // Bitmap.Config.nativeInt
constexpr uint32_t kUnknownError = 0x80000000, kBadValue = 0xFFFFFFEA;  // utils/Errors.h

struct Entry {
  std::mutex lock;  // of what follows: two threads may ask the same retriever
  std::unique_ptr<media::Retriever> retriever;  // null before a source
  rt::GlobalRef data_source;                    // a MediaDataSource, closed with it
};

HandleTable<Entry>& retrievers() {
  static auto* t = new HandleTable<Entry>(0x114E);  // never destroyed
  return *t;
}

void log_line(const std::string& line) { aa::log::write_standard(2, "E/MetadataRetrieverClient: " + line + "\n"); }

rt::Field* context_field(Runtime& rt, rt::Object& o) {
  rt::Field* f = find_field(o.klass, "mNativeContext", "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", "mNativeContext");
  return f;
}

int64_t swap_context(Runtime& rt, Handle thiz, int64_t v) {
  rt::Object& o = rt.nonnull(thiz, "MediaMetadataRetriever");
  rt::Field* f = context_field(rt, o);
  const int64_t old = int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
  o.fields.at(f->slot) = uint32_t(uint64_t(v));
  o.fields.at(f->slot + 1) = uint32_t(uint64_t(v) >> 32);
  return old;
}

// getRetriever, and what every native says of a released one.
std::shared_ptr<Entry> entry_of(Runtime& rt, Handle thiz) {
  rt::Object& o = rt.nonnull(thiz, "MediaMetadataRetriever");
  rt::Field* f = context_field(rt, o);
  auto e = retrievers().get(int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32)));
  if (!e) rt.throw_new("Ljava/lang/IllegalStateException;", "No retriever available");
  return e;
}

// process_media_retriever_call.
[[noreturn]] void failed(Runtime& rt, const char* call, uint32_t status) {
  char text[80];
  std::snprintf(text, sizeof text, "%s: status = 0x%X", call, status);
  rt.throw_new("Ljava/lang/RuntimeException;", text);
}

// The source's retriever takes the place of the one there; false when nothing reads the source.
bool attach(Runtime& rt, Entry& e, std::shared_ptr<media::ByteSource> source, Handle data_source) {
  std::string why;
  std::unique_ptr<media::Retriever> next;
  rt.run_blocking([&] { next = media::Retriever::open(std::move(source), &why); });
  if (!next) {
    log_line("setDataSource : " + why);
    return false;
  }
  rt.run_blocking([&] {
    std::lock_guard<std::mutex> guard(e.lock);
    std::swap(e.retriever, next);
  });
  rt::GlobalRef old = e.data_source;
  e.data_source = data_source == kNull ? rt::GlobalRef() : rt::GlobalRef(rt, data_source);
  if (old.get() != kNull) close_data_source(rt, old.get());
  return true;
}

void release(Runtime& rt, Handle thiz) {
  const int64_t old = swap_context(rt, thiz, 0);
  auto e = retrievers().get(old);
  if (old != 0) retrievers().remove(old);
  if (!e) return;
  rt.run_blocking([&] {
    std::lock_guard<std::mutex> guard(e->lock);
    e->retriever.reset();
  });
  const rt::GlobalRef source = std::exchange(e->data_source, rt::GlobalRef());
  if (source.get() != kNull) close_data_source(rt, source.get());
}

Handle config_object(Runtime& rt, int32_t config) {
  return Handle(rt.call_static(kConfig, "nativeToConfig", "(I)Landroid/graphics/Bitmap$Config;", {uint32_t(config)}));
}

// readColorFormatFromInputOptions: RGB_565 is the only wish that counts.
int32_t wanted_config(Runtime& rt, Handle params) {
  rt::Object* o = params == kNull ? nullptr : rt.object(params);
  rt::Field* f = o ? find_field(o->klass, "inPreferredConfig", kConfig) : nullptr;
  rt::Object* config = f ? rt.object(Handle(o->fields.at(f->slot))) : nullptr;
  rt::Field* number = config ? find_field(config->klass, "nativeInt", "I") : nullptr;
  return number && int32_t(config->fields.at(number->slot)) == kRgb565 ? kRgb565 : kArgb8888;
}

void set_actual_config(Runtime& rt, Handle params, int32_t config) {
  if (params == kNull) return;
  const Handle value = config_object(rt, config);
  rt::Object* o = rt.object(params);
  if (rt::Field* f = find_field(o->klass, "outActualConfig", kConfig)) o->fields.at(f->slot) = value;
}

int64_t native_bitmap(Runtime& rt, Handle bitmap) { return int64_t(rt.call_virtual(bitmap, "getNativeInstance", "()J")); }

// getBitmapFromVideoFrame. `width` and `height`: the box it is to fit, none when they are not positive.
Handle new_bitmap(Runtime& rt, media::VideoFrame decoded, int32_t width, int32_t height, int32_t config) {
  const media::VideoFrame frame = media::turned(std::move(decoded));
  const Handle kind = config_object(rt, config);
  rt::GlobalRef keep_kind(rt, kind);
  Handle bitmap = kNull;
  try {
    bitmap = Handle(rt.call_static("Landroid/graphics/Bitmap;", "createBitmap",
                                   "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;",
                                   {uint32_t(frame.width), uint32_t(frame.height), kind}));
  } catch (const rt::JavaThrow&) {
  }
  if (bitmap == kNull) {
    aa::log::write_standard(2, "E/MediaMetadataRetrieverJNI: getBitmapFromVideoFrame: create Bitmap failed!\n");
    return kNull;
  }
  rt::GlobalRef keep(rt, bitmap);
  {
    PixelTarget target = bitmap_pixels(rt, native_bitmap(rt, bitmap));
    std::vector<uint32_t>& pixels = target.pixels->data;
    std::copy_n(frame.pixels.begin(), std::min(frame.pixels.size(), pixels.size()), pixels.begin());
    if (config == kRgb565) {
      for (uint32_t& p : pixels) {
        const uint32_t r = p & 0xf8, g = p >> 8 & 0xfc, b = p >> 16 & 0xf8;
        p = (r | r >> 5) | (g | g >> 6) << 8 | (b | b >> 5) << 16 | 0xff000000;
      }
    }
  }
  if (width <= 0 || height <= 0) {
    width = frame.display_width;
    height = frame.display_height;
  } else {
    const float factor = std::min(float(width) / float(frame.display_width), float(height) / float(frame.display_height));
    // A file may say a width of 0: ARM's conversion takes NaN to 0, and what is too large to the largest number.
    const auto scaled = [factor](int32_t side) {
      const float to = std::round(float(side) * factor);
      return to >= 0x1p31f ? std::numeric_limits<int32_t>::max() : to > 0 ? int32_t(to) : 0;
    };
    width = scaled(frame.display_width);
    height = scaled(frame.display_height);
  }
  if (width == frame.width && height == frame.height) return bitmap;
  return Handle(rt.call_static("Landroid/graphics/Bitmap;", "createScaledBitmap",
                               "(Landroid/graphics/Bitmap;IIZ)Landroid/graphics/Bitmap;",
                               {bitmap, uint32_t(width), uint32_t(height), 1u}));
}

// One picture, with the runtime's lock free while it is read and decoded.
template <typename Get>
bool decode(Runtime& rt, Entry& e, media::VideoFrame& frame, Get get) {
  std::string why = "pas de source";
  bool ok = false;
  rt.run_blocking([&] {
    std::lock_guard<std::mutex> guard(e.lock);
    ok = e.retriever && get(*e.retriever, frame, &why);
  });
  if (!ok) log_line("failed to capture a video frame (" + why + ")");
  return ok;
}

}  // namespace

void register_framework_media_retriever(rt::NativeRegistry& r) {
  const char* me = "Landroid/media/MediaMetadataRetriever;";
  // native_init looks up the fields and methods the others use.
  r.bind(me, "native_init", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(me, "native_setup", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int64_t old = swap_context(rt, a.h(0), retrievers().add(std::make_shared<Entry>()));
    if (old != 0) retrievers().remove(old);
    return 0;
  });
  for (const char* name : {"release", "native_finalize"}) {
    r.bind(me, name, "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
      release(rt, a.h(0));
      return 0;
    });
  }

  // --- Sources --------------------------------------------------------------------------------
  r.bind(me, "_setDataSource", "(Landroid/os/IBinder;Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;)V",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    if (a.h(2) == kNull) rt.throw_new(kIllegalArgument, "Null pointer");
    std::string path = text::utf16_to_utf8(a.str(2));
    if (path.rfind("mem://", 0) == 0) rt.throw_new(kIllegalArgument, "Invalid pathname");
    if (path.rfind("file://", 0) == 0) path = path.substr(7);
    if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0) {
      log_line("[AnyAndroid] pas de source http");
      failed(rt, "setDataSource failed", kUnknownError);
    }
    int32_t fd = -1;
    std::shared_ptr<media::ByteSource> source;
    try {
      fd = libcore_vfs().open(path, 0 /* O_RDONLY */, 0);
      source = file_source(fd, 0, INT64_MAX);
    } catch (const vfs::VfsError&) {
      if (fd >= 0) libcore_vfs().close(fd);
      failed(rt, "setDataSource failed", kUnknownError);
    }
    if (!attach(rt, *e, std::move(source), kNull)) failed(rt, "setDataSource failed", kUnknownError);
    return 0;
  }, rt::ApiStatus::kPartial, "pas de source http");
  r.bind(me, "_setDataSource", "(Ljava/io/FileDescriptor;JJ)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    const int64_t offset = a.i64(2), length = a.i64(4);
    const int32_t fd = a.h(1) == kNull ? -1 : fd_of(rt, a.h(1));
    if (fd < 0 || offset < 0 || length < 0) rt.throw_new(kIllegalArgument);
    int32_t own = -1;
    std::shared_ptr<media::ByteSource> source;
    try {
      if (uint64_t(offset) < libcore_vfs().fstat(fd).size) {
        own = libcore_vfs().dup(fd);
        source = file_source(own, offset, length);
      }
    } catch (const vfs::VfsError&) {
      if (own >= 0) libcore_vfs().close(own);
    }
    if (!source) failed(rt, "setDataSource failed", kBadValue);
    if (!attach(rt, *e, std::move(source), kNull)) failed(rt, "setDataSource failed", kUnknownError);
    return 0;
  });
  r.bind(me, "_setDataSource", "(Landroid/media/MediaDataSource;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    if (a.h(1) == kNull) rt.throw_new(kIllegalArgument);
    if (!attach(rt, *e, data_source_copy(rt, a.h(1)), a.h(1))) {
      close_data_source(rt, a.h(1));
      failed(rt, "setDataSourceCallback failed", kUnknownError);
    }
    return 0;
  }, rt::ApiStatus::kPartial, "copiée en entier, 256 Mio au plus");

  // --- What the file says ---------------------------------------------------------------------
  r.bind(me, "nativeExtractMetadata", "(I)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    const int32_t key = a.i32(1);
    std::string value;
    bool found = false;
    rt.run_blocking([&] {
      std::lock_guard<std::mutex> guard(e->lock);
      const std::string* text = e->retriever ? e->retriever->metadata(key) : nullptr;
      if ((found = text != nullptr)) value = *text;
    });
    return found ? rt::ret_obj(rt.new_string_utf8(value)) : rt::ret_obj(kNull);
  });
  r.bind(me, "getEmbeddedPicture", "(I)[B", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    std::vector<uint8_t> art;
    bool found = false;
    rt.run_blocking([&] {
      std::lock_guard<std::mutex> guard(e->lock);
      const std::vector<uint8_t>* bytes = e->retriever ? e->retriever->album_art() : nullptr;
      if ((found = bytes != nullptr)) art = *bytes;
    });
    if (!found) {
      aa::log::write_standard(2, "E/MediaMetadataRetrieverJNI: getEmbeddedPicture: Call to getEmbeddedPicture failed.\n");
      return rt::ret_obj(kNull);
    }
    const Handle array = rt.new_array("[B", int32_t(art.size()));
    if (!art.empty()) std::memcpy(rt.array(array, "byte[]").data.data(), art.data(), art.size());
    return rt::ret_obj(array);
  });

  // --- What it shows --------------------------------------------------------------------------
  r.bind(me, "_getFrameAtTime", "(JIIILandroid/media/MediaMetadataRetriever$BitmapParams;)Landroid/graphics/Bitmap;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    const int64_t time = a.i64(1);
    const int32_t option = a.i32(3), width = a.i32(4), height = a.i32(5);
    const Handle params = a.h(6);
    const int32_t config = wanted_config(rt, params);
    media::VideoFrame frame;
    if (!decode(rt, *e, frame, [&](media::Retriever& from, media::VideoFrame& out, std::string* why) {
          return from.frame_at_time(time, option, out, why);
        })) {
      return rt::ret_obj(kNull);
    }
    set_actual_config(rt, params, config);
    return rt::ret_obj(new_bitmap(rt, std::move(frame), width, height, config));
  }, rt::ApiStatus::kPartial, "vidéos H.264 seulement ; pas de RGBA_1010102");
  r.bind(me, "_getFrameAtIndex", "(IILandroid/media/MediaMetadataRetriever$BitmapParams;)Ljava/util/List;",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto e = entry_of(rt, a.h(0));
    const int32_t first = a.i32(1), count = a.i32(2);
    const Handle params = a.h(3);
    const Handle list = construct(rt, "Ljava/util/ArrayList;", "()V", {});
    rt::GlobalRef keep(rt, list);
    const int32_t config = wanted_config(rt, params);
    set_actual_config(rt, params, config);
    int32_t done = 0;
    for (; done < count; ++done) {
      media::VideoFrame frame;
      if (!decode(rt, *e, frame, [&](media::Retriever& from, media::VideoFrame& out, std::string* why) {
            return from.frame_at_index(first + done, out, why);
          })) {
        break;
      }
      const Handle bitmap = new_bitmap(rt, std::move(frame), -1, -1, config);
      rt::GlobalRef keep_bitmap(rt, bitmap);
      rt.call_virtual(list, "add", "(Ljava/lang/Object;)Z", {bitmap});
    }
    if (done == 0) rt.throw_new("Ljava/lang/IllegalStateException;", "No frames from retriever");
    return rt::ret_obj(list);
  }, rt::ApiStatus::kPartial, "vidéos H.264 seulement ; pas de RGBA_1010102");
  // No extractor here takes a file of images: getImageInternal's "image track not found.".
  const auto no_image = [](Runtime& rt, NativeArgs& a) -> uint64_t {
    entry_of(rt, a.h(0));
    aa::log::write_standard(2, "E/StagefrightMetadataRetriever: image track not found.\n");
    return rt::ret_obj(kNull);
  };
  r.bind(me, "_getImageAtIndex", "(ILandroid/media/MediaMetadataRetriever$BitmapParams;)Landroid/graphics/Bitmap;", no_image,
         rt::ApiStatus::kPartial, "pas d'image HEIF ni AVIF");
  r.bind(me, "getThumbnailImageAtIndex", "(ILandroid/media/MediaMetadataRetriever$BitmapParams;II)Landroid/graphics/Bitmap;",
         no_image, rt::ApiStatus::kPartial, "pas d'image HEIF ni AVIF");
}

}  // namespace aa::bridge
