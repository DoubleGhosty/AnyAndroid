// libjnigraphics (G4, NDK android/bitmap.h): AndroidBitmap_getInfo, AndroidBitmap_lockPixels and
// AndroidBitmap_unlockPixels on the Bitmaps of the runtime (Process::bitmap, filled by the
// bridge). After frameworks/base/native/graphics/jni/bitmap.cpp at android-17.0.0_r1: null
// arguments are ANDROID_BITMAP_RESULT_BAD_PARAMETER, an object that is no Bitmap
// ANDROID_BITMAP_RESULT_JNI_EXCEPTION when locking.
#include <cstdint>

#include "internal.h"

namespace aa::bionic {

namespace {

constexpr int kResultSuccess = 0, kResultBadParameter = -1, kResultJniException = -2;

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

}  // namespace

void add_jnigraphics(Table& t) {
  t["AndroidBitmap_getInfo"] = addr(&bi_get_info);
  t["AndroidBitmap_lockPixels"] = addr(&bi_lock_pixels);
  t["AndroidBitmap_unlockPixels"] = addr(&bi_unlock_pixels);
}

}  // namespace aa::bionic
