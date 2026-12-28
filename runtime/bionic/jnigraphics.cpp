// libjnigraphics (G4, NDK android/bitmap.h and android/imagedecoder.h), after
// frameworks/base/native/graphics/jni/{bitmap,imagedecoder}.cpp and libs/hwui/apex/android_bitmap.cpp
// at android-17.0.0_r1: what each function checks of its arguments, in the same order, and the
// result it gives. The Bitmaps, the decoders and the encoders are the bridge's (Process::bitmap,
// image_decoder, compress_image), which Java uses too.
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <span>
#include <vector>

#include "internal.h"

namespace aa::bionic {

namespace {

// --- android/bitmap.h ----------------------------------------------------------------------------

constexpr int kResultSuccess = 0, kResultBadParameter = -1, kResultJniException = -2;
constexpr int32_t kDataSpaceUnknown = 0;  // ADATASPACE_UNKNOWN

struct AndroidBitmapInfo {
  uint32_t width, height, stride;
  int32_t format;
  uint32_t flags;
};

int AA_SYSV bi_get_info(void* env, void* bitmap, AndroidBitmapInfo* info) {
  if (!env || !bitmap) return kResultBadParameter;
  BitmapPixels p;
  if (!process().bitmap || !process().bitmap(env, bitmap, false, &p)) return kResultBadParameter;
  if (info) *info = {p.width, p.height, p.stride, p.format, p.flags};
  return kResultSuccess;
}

int32_t AA_SYSV bi_get_data_space(void* env, void* bitmap) {
  BitmapPixels p;
  if (!env || !bitmap || !process().bitmap || !process().bitmap(env, bitmap, false, &p) || !p.valid) return kDataSpaceUnknown;
  return p.data_space;
}

int AA_SYSV bi_lock_pixels(void* env, void* bitmap, void** address) {
  if (!env || !bitmap) return kResultBadParameter;
  BitmapPixels p;
  if (!process().bitmap || !process().bitmap(env, bitmap, true, &p)) return kResultJniException;
  if (address) *address = p.pixels;
  return kResultSuccess;
}

int AA_SYSV bi_unlock_pixels(void* env, void* bitmap) {
  if (!env || !bitmap) return kResultBadParameter;
  if (!process().unlock_bitmap || !process().unlock_bitmap(env, bitmap)) return kResultJniException;
  return kResultSuccess;
}

// The buffer of a HARDWARE Bitmap. The runtime has none (its windows are drawn in software, and
// asking for that Config gives ARGB_8888): the result Android has for the others.
int AA_SYSV bi_get_hardware_buffer(void* env, void* bitmap, void** buffer) {
  if (!env || !bitmap || !buffer) return kResultBadParameter;
  BitmapPixels p;
  if (!process().bitmap || !process().bitmap(env, bitmap, false, &p) || !p.valid) return kResultJniException;
  *buffer = nullptr;
  return kResultBadParameter;
}

using CompressWrite = bool(AA_SYSV*)(void* context, const void* data, size_t size);

int AA_SYSV bi_compress(const AndroidBitmapInfo* info, int32_t data_space, const void* pixels, int32_t format,
                        int32_t quality, void* context, CompressWrite write) {
  if (!info || !pixels || !write || quality < 0 || quality > 100) return kResultBadParameter;
  BitmapPixels p;
  p.width = info->width, p.height = info->height, p.stride = info->stride;
  p.format = info->format, p.flags = info->flags;
  p.data_space = data_space;
  p.pixels = const_cast<void*>(pixels);
  if (!process().compress_image) return kResultJniException;
  return process().compress_image(p, format, quality, [&](const void* data, size_t size) { return write(context, data, size); });
}

// --- android/imagedecoder.h ----------------------------------------------------------------------

using R = ImageDecoder::Result;
using Decoder = ImageDecoder;
using Frame = ImageDecoder::Frame;

struct Rect {  // ARect: two integer registers, as argument and as result, for both ABIs
  int32_t left, top, right, bottom;
};

const char* AA_SYSV id_result_text(int result) {
  switch (result) {
#define AA_RESULT(name, value) \
  case R::value: return "ANDROID_IMAGE_DECODER_" name
    AA_RESULT("SUCCESS", kSuccess);
    AA_RESULT("INCOMPLETE", kIncomplete);
    AA_RESULT("ERROR", kError);
    AA_RESULT("INVALID_CONVERSION", kInvalidConversion);
    AA_RESULT("INVALID_SCALE", kInvalidScale);
    AA_RESULT("BAD_PARAMETER", kBadParameter);
    AA_RESULT("INVALID_INPUT", kInvalidInput);
    AA_RESULT("SEEK_ERROR", kSeekError);
    AA_RESULT("INTERNAL_ERROR", kInternalError);
    AA_RESULT("UNSUPPORTED_FORMAT", kUnsupportedFormat);
    AA_RESULT("FINISHED", kFinished);
    AA_RESULT("INVALID_STATE", kInvalidState);
#undef AA_RESULT
    default: return nullptr;
  }
}

// No C++ exception may cross the .so's frames: one (no memory for the image) is
// ANDROID_IMAGE_DECODER_INTERNAL_ERROR, "for example, an internal allocation failed".
template <typename F>
int guarded(F f) {
  try {
    return f();
  } catch (const std::exception&) {
    return R::kInternalError;
  }
}

int create(std::span<const uint8_t> file, Decoder** out) {
  return guarded([&]() -> int {
    if (!process().image_decoder) return R::kUnsupportedFormat;
    std::unique_ptr<Decoder> decoder;
    const int result = process().image_decoder(file, decoder);
    if (result == R::kSuccess) *out = decoder.release();
    return result;
  });
}

int AA_SYSV id_from_asset(void* asset, Decoder** out) {
  if (!asset || !out) return R::kBadParameter;
  *out = nullptr;
  if (!process().symbols) return R::kInternalError;
  const auto buffer = reinterpret_cast<const void*(AA_SYSV*)(void*)>(process().symbols("AAsset_getBuffer"));
  const auto length = reinterpret_cast<int64_t(AA_SYSV*)(void*)>(process().symbols("AAsset_getLength64"));
  if (!buffer || !length) return R::kInternalError;
  const auto* bytes = static_cast<const uint8_t*>(buffer(asset));
  const int64_t size = length(asset);
  return create({bytes, bytes && size > 0 ? size_t(size) : 0}, out);
}

// The file from its current offset, which does not move (SkFILEStream reads with pread).
int AA_SYSV id_from_fd(int fd, Decoder** out) {
  if (fd <= 0 || !out) return R::kBadParameter;
  const int64_t start = fd_seek(fd, 0, 1 /* SEEK_CUR */);
  if (start < 0) return R::kBadParameter;  // closed, or cannot seek
  return guarded([&]() -> int {
    std::vector<uint8_t> file;
    constexpr size_t kBlock = size_t(1) << 18;
    while (true) {
      const size_t had = file.size();
      file.resize(had + kBlock);
      const int64_t n = on_vfs(int64_t(-1), [&](vfs::Vfs& v) {
        return int64_t(v.pread(fd, std::span<uint8_t>(file).subspan(had), start + int64_t(had)));
      });
      file.resize(had + (n > 0 ? size_t(n) : 0));
      if (n <= 0) break;
    }
    return create(file, out);
  });
}

int AA_SYSV id_from_buffer(const void* buffer, size_t length, Decoder** out) {
  if (!buffer || !length || !out) return R::kBadParameter;
  *out = nullptr;
  return create({static_cast<const uint8_t*>(buffer), length}, out);
}

void AA_SYSV id_delete(Decoder* d) { delete d; }

int AA_SYSV id_set_format(Decoder* d, int32_t format) {
  constexpr int32_t kNone = 0, kRgba1010102 = 10;  // ANDROID_BITMAP_FORMAT_*
  if (!d || format < kNone || format > kRgba1010102) return R::kBadParameter;
  return d->set_format(format);
}
int AA_SYSV id_set_data_space(Decoder* d, int32_t data_space) {
  return d && data_space != kDataSpaceUnknown ? d->set_data_space(data_space) : int(R::kBadParameter);
}
int AA_SYSV id_set_unpremultiplied(Decoder* d, bool required) { return d ? d->set_unpremultiplied(required) : int(R::kBadParameter); }
int AA_SYSV id_set_target_size(Decoder* d, int32_t width, int32_t height) {
  return d ? d->set_target_size(width, height) : int(R::kBadParameter);
}
int AA_SYSV id_sampled_size(const Decoder* d, int sample, int32_t* width, int32_t* height) {
  if (!d || !width || !height || sample < 1) return R::kBadParameter;
  d->sampled_size(sample, *width, *height);
  return R::kSuccess;
}
int AA_SYSV id_set_crop(Decoder* d, Rect r) { return d ? d->set_crop(r.left, r.top, r.right, r.bottom) : int(R::kBadParameter); }

// The header is the decoder, as Android's.
const Decoder* AA_SYSV id_header(const Decoder* d) { return d; }
int32_t AA_SYSV hi_width(const Decoder* d) { return d ? d->width() : 0; }
int32_t AA_SYSV hi_height(const Decoder* d) { return d ? d->height() : 0; }
const char* AA_SYSV hi_mime(const Decoder* d) { return d ? d->mime() : nullptr; }
int32_t AA_SYSV hi_data_space(const Decoder* d) { return d ? d->data_space() : int(R::kBadParameter); }
int32_t AA_SYSV hi_format(const Decoder* d) { return d ? d->format() : 0 /* ANDROID_BITMAP_FORMAT_NONE */; }
int AA_SYSV hi_alpha_flags(const Decoder* d) { return d ? d->alpha_flags() : int(R::kBadParameter); }

size_t AA_SYSV id_minimum_stride(Decoder* d) { return d ? d->minimum_stride() : 0; }
int AA_SYSV id_decode(Decoder* d, void* pixels, size_t stride, size_t size) {
  if (!d || !pixels || !stride) return R::kBadParameter;
  return guarded([&] { return d->decode(pixels, stride, size); });
}

bool AA_SYSV id_animated(Decoder* d) { return d && d->animated(); }
int32_t AA_SYSV id_repeat_count(Decoder* d) { return d ? d->repeat_count() : int(R::kBadParameter); }
int AA_SYSV id_advance(Decoder* d) { return d ? d->advance() : int(R::kBadParameter); }
int AA_SYSV id_rewind(Decoder* d) { return d ? d->rewind() : int(R::kBadParameter); }
void AA_SYSV id_handle_dispose_previous(Decoder* d, bool handle) {
  if (d) d->handle_dispose_previous(handle);
}

Frame* AA_SYSV fi_create() { return new Frame; }
void AA_SYSV fi_delete(Frame* f) { delete f; }
int AA_SYSV id_frame(Decoder* d, Frame* f) { return d && f ? d->frame(*f) : int(R::kBadParameter); }
// Android multiplies two ints, which overflows from 2148 ms on; this gives what its header promises.
int64_t AA_SYSV fi_duration(const Frame* f) { return f ? int64_t(f->duration_ms) * 1'000'000 : int(R::kBadParameter); }
Rect AA_SYSV fi_rect(const Frame* f) { return f ? Rect{f->left, f->top, f->right, f->bottom} : Rect{}; }
bool AA_SYSV fi_alpha(const Frame* f) { return f && f->alpha_within_bounds; }
int32_t AA_SYSV fi_dispose(const Frame* f) { return f ? f->dispose : int(R::kBadParameter); }
int32_t AA_SYSV fi_blend(const Frame* f) { return f ? f->blend : int(R::kBadParameter); }

}  // namespace

void add_jnigraphics(Table& t) {
  t["AndroidBitmap_getInfo"] = addr(&bi_get_info);
  t["AndroidBitmap_getDataSpace"] = addr(&bi_get_data_space);
  t["AndroidBitmap_lockPixels"] = addr(&bi_lock_pixels);
  t["AndroidBitmap_unlockPixels"] = addr(&bi_unlock_pixels);
  t["AndroidBitmap_getHardwareBuffer"] = addr(&bi_get_hardware_buffer);
  t["AndroidBitmap_compress"] = addr(&bi_compress);
  t["AImageDecoder_resultToString"] = addr(&id_result_text);
  t["AImageDecoder_createFromAAsset"] = addr(&id_from_asset);
  t["AImageDecoder_createFromFd"] = addr(&id_from_fd);
  t["AImageDecoder_createFromBuffer"] = addr(&id_from_buffer);
  t["AImageDecoder_delete"] = addr(&id_delete);
  t["AImageDecoder_setAndroidBitmapFormat"] = addr(&id_set_format);
  t["AImageDecoder_setDataSpace"] = addr(&id_set_data_space);
  t["AImageDecoder_setUnpremultipliedRequired"] = addr(&id_set_unpremultiplied);
  t["AImageDecoder_setTargetSize"] = addr(&id_set_target_size);
  t["AImageDecoder_computeSampledSize"] = addr(&id_sampled_size);
  t["AImageDecoder_setCrop"] = addr(&id_set_crop);
  t["AImageDecoder_getHeaderInfo"] = addr(&id_header);
  t["AImageDecoder_getMinimumStride"] = addr(&id_minimum_stride);
  t["AImageDecoder_decodeImage"] = addr(&id_decode);
  t["AImageDecoder_isAnimated"] = addr(&id_animated);
  t["AImageDecoder_getRepeatCount"] = addr(&id_repeat_count);
  t["AImageDecoder_advanceFrame"] = addr(&id_advance);
  t["AImageDecoder_rewind"] = addr(&id_rewind);
  t["AImageDecoder_getFrameInfo"] = addr(&id_frame);
  t["AImageDecoder_setInternallyHandleDisposePrevious"] = addr(&id_handle_dispose_previous);
  t["AImageDecoderHeaderInfo_getWidth"] = addr(&hi_width);
  t["AImageDecoderHeaderInfo_getHeight"] = addr(&hi_height);
  t["AImageDecoderHeaderInfo_getMimeType"] = addr(&hi_mime);
  t["AImageDecoderHeaderInfo_getAlphaFlags"] = addr(&hi_alpha_flags);
  t["AImageDecoderHeaderInfo_getAndroidBitmapFormat"] = addr(&hi_format);
  t["AImageDecoderHeaderInfo_getDataSpace"] = addr(&hi_data_space);
  t["AImageDecoderFrameInfo_create"] = addr(&fi_create);
  t["AImageDecoderFrameInfo_delete"] = addr(&fi_delete);
  t["AImageDecoderFrameInfo_getDuration"] = addr(&fi_duration);
  t["AImageDecoderFrameInfo_getFrameRect"] = addr(&fi_rect);
  t["AImageDecoderFrameInfo_hasAlphaWithinBounds"] = addr(&fi_alpha);
  t["AImageDecoderFrameInfo_getDisposeOp"] = addr(&fi_dispose);
  t["AImageDecoderFrameInfo_getBlendOp"] = addr(&fi_blend);
}

}  // namespace aa::bionic
