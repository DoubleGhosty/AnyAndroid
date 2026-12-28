// libnativeimages.so of the native-images sample: android/imagedecoder.h and android/bitmap.h of the NDK, built by clang
// and lld without it. draw() decodes the application's GIF image by image and its JPEG, from the APK, puts them
// enlarged into an ARGB_8888 Bitmap, which it writes to a file by AndroidBitmap_compress and reads back; then it fills
// Bitmaps of the other configurations. What it finds is logged; Java shows the Bitmap and the file.
#include <stddef.h>
#include <stdint.h>

typedef const void* const* JNIEnv;  // a pointer to the function table
typedef void* jobject;
typedef struct { uint32_t width, height, stride; int32_t format; uint32_t flags; } AndroidBitmapInfo;
typedef struct { int32_t left, top, right, bottom; } ARect;
typedef struct AAsset AAsset;
typedef struct AImageDecoder AImageDecoder;
typedef struct AImageDecoderHeaderInfo AImageDecoderHeaderInfo;
typedef struct AImageDecoderFrameInfo AImageDecoderFrameInfo;

extern int __android_log_print(int, const char*, const char*, ...);
extern int open(const char*, int, ...), close(int);
extern long write(int, const void*, size_t), lseek(int, long, int);
extern int memcmp(const void*, const void*, size_t);
extern void* malloc(size_t);
extern void free(void*);
extern void* AAssetManager_fromJava(JNIEnv*, jobject);
extern AAsset* AAssetManager_open(void*, const char*, int);
extern void AAsset_close(AAsset*);
extern int AImageDecoder_createFromAAsset(AAsset*, AImageDecoder**), AImageDecoder_createFromFd(int, AImageDecoder**);
extern void AImageDecoder_delete(AImageDecoder*);
extern const AImageDecoderHeaderInfo* AImageDecoder_getHeaderInfo(const AImageDecoder*);
extern int32_t AImageDecoderHeaderInfo_getWidth(const AImageDecoderHeaderInfo*), AImageDecoderHeaderInfo_getHeight(const AImageDecoderHeaderInfo*);
extern const char* AImageDecoderHeaderInfo_getMimeType(const AImageDecoderHeaderInfo*);
extern int AImageDecoder_setTargetSize(AImageDecoder*, int32_t, int32_t), AImageDecoder_setCrop(AImageDecoder*, ARect);
extern size_t AImageDecoder_getMinimumStride(AImageDecoder*);
extern int AImageDecoder_decodeImage(AImageDecoder*, void*, size_t, size_t);
extern int AImageDecoder_advanceFrame(AImageDecoder*), AImageDecoder_getFrameInfo(AImageDecoder*, AImageDecoderFrameInfo*);
extern int32_t AImageDecoder_getRepeatCount(AImageDecoder*);
extern AImageDecoderFrameInfo* AImageDecoderFrameInfo_create(void);
extern void AImageDecoderFrameInfo_delete(AImageDecoderFrameInfo*);
extern int64_t AImageDecoderFrameInfo_getDuration(const AImageDecoderFrameInfo*);
extern ARect AImageDecoderFrameInfo_getFrameRect(const AImageDecoderFrameInfo*);
extern const char* AImageDecoder_resultToString(int);
extern int AndroidBitmap_getInfo(JNIEnv*, jobject, AndroidBitmapInfo*), AndroidBitmap_lockPixels(JNIEnv*, jobject, void**);
extern int AndroidBitmap_unlockPixels(JNIEnv*, jobject), AndroidBitmap_getHardwareBuffer(JNIEnv*, jobject, void**);
extern int32_t AndroidBitmap_getDataSpace(JNIEnv*, jobject);
extern int AndroidBitmap_compress(const AndroidBitmapInfo*, int32_t, const void*, int32_t, int32_t, void*,
                                  _Bool (*)(void*, const void*, size_t));

#define LOG(...) __android_log_print(4, "native-images", __VA_ARGS__)
enum { JPEG = 0, PNG = 1, WEBP_LOSSY = 3, WEBP_LOSSLESS = 4 };

static AImageDecoder* open_asset(void* assets, const char* name) {
  AAsset* asset = AAssetManager_open(assets, name, 2 /* AASSET_MODE_STREAMING */);
  AImageDecoder* d = 0;
  const int result = AImageDecoder_createFromAAsset(asset, &d);
  const AImageDecoderHeaderInfo* i = AImageDecoder_getHeaderInfo(d);
  LOG("%s : %s, %s, %dx%d, %d répétitions", name, AImageDecoder_resultToString(result), AImageDecoderHeaderInfo_getMimeType(i),
      AImageDecoderHeaderInfo_getWidth(i), AImageDecoderHeaderInfo_getHeight(i), AImageDecoder_getRepeatCount(d));
  return d;  // the asset stays open: the decoder reads it
}

// The 4x4 pixels, each a square of 20, into the Bitmap from (left, top).
static void enlarge(const uint32_t* from, uint8_t* pixels, const AndroidBitmapInfo* info, int left, int top) {
  for (int y = 0; y < 80; ++y) {
    uint32_t* row = (uint32_t*)(pixels + info->stride * (size_t)(top + y)) + left;
    for (int x = 0; x < 80; ++x) row[x] = from[y / 20 * 4 + x / 20];
  }
}

static _Bool to_file(void* context, const void* data, size_t size) { return write(*(int*)context, data, size) == (long)size; }
static _Bool count(void* context, const void* data, size_t size) {
  *(size_t*)context += size;
  return 1;
}
static _Bool refuse(void* context, const void* data, size_t size) { return 0; }

static void describe(JNIEnv* env, const char* name, jobject bitmap) {
  AndroidBitmapInfo i = {0};
  void* buffer = &i;
  const int result = AndroidBitmap_getInfo(env, bitmap, &i);
  LOG("%s : %d, %ux%u, pas %u, format %d, alpha %u, espace %d, tampon matériel %d", name, result, i.width, i.height, i.stride, i.format,
      i.flags, AndroidBitmap_getDataSpace(env, bitmap), AndroidBitmap_getHardwareBuffer(env, bitmap, &buffer));
}

__attribute__((visibility("default"))) void Java_com_anyandroid_samples_nativeimages_MainActivity_draw(
    JNIEnv* env, jobject class, jobject java_assets, jobject picture, jobject colors, jobject mask, jobject half, jobject path) {
  void* assets = AAssetManager_fromJava(env, java_assets);
  AndroidBitmapInfo info;
  void* pixels = 0;
  describe(env, "ARGB_8888", picture);
  AndroidBitmap_getInfo(env, picture, &info);
  if (AndroidBitmap_lockPixels(env, picture, &pixels)) return;
  for (size_t i = 0; i < (size_t)info.stride * info.height / 4; ++i) ((uint32_t*)pixels)[i] = 0xFFFFFFFF;

  AImageDecoder* d = open_asset(assets, "anim.gif");
  AImageDecoderFrameInfo* f = AImageDecoderFrameInfo_create();
  uint32_t canvas[16];
  int n = 0, result;
  do {
    AImageDecoder_getFrameInfo(d, f);
    const ARect r = AImageDecoderFrameInfo_getFrameRect(f);
    result = AImageDecoder_decodeImage(d, canvas, 16, sizeof canvas);
    LOG("image %d : %d ms, %d,%d,%d,%d, %s", n, (int)(AImageDecoderFrameInfo_getDuration(f) / 1000000), r.left, r.top, r.right, r.bottom,
        AImageDecoder_resultToString(result));
    enlarge(canvas, pixels, &info, 10 + 100 * n++, 10);
    result = AImageDecoder_advanceFrame(d);
  } while (result == 0 && n < 5);
  LOG("après la dernière : %s", AImageDecoder_resultToString(result == 0 ? AImageDecoder_advanceFrame(d) : result));
  AImageDecoderFrameInfo_delete(f);
  AImageDecoder_delete(d);

  // The photograph, upright, straight into the Bitmap: whole at 80 x 160, then a part of it.
  d = open_asset(assets, "photo.jpg");
  const size_t rest = (size_t)info.stride * (info.height - 120);
  const int whole = AImageDecoder_setTargetSize(d, 80, 160);
  const int decoded = AImageDecoder_decodeImage(d, (uint8_t*)pixels + 120 * (size_t)info.stride + 40, info.stride, rest - 40);
  const ARect lower = {0, 100, 60, 140};
  const int crop = AImageDecoder_setCrop(d, lower);
  LOG("photo : taille %d, décodage %d, recadrage %d, pas %d, décodage %d", whole, decoded, crop, (int)AImageDecoder_getMinimumStride(d),
      AImageDecoder_decodeImage(d, (uint8_t*)pixels + 120 * (size_t)info.stride + 800, info.stride, rest - 800));
  AImageDecoder_delete(d);

  // To the file, and back.
  const char* name = ((const char* (*)(JNIEnv*, jobject, void*))(*env)[169])(env, path, 0);  // GetStringUTFChars
  int fd = open(name, 02 | 0100 | 01000, 0600);
  const int32_t space = AndroidBitmap_getDataSpace(env, picture);
  const int written = AndroidBitmap_compress(&info, space, pixels, PNG, 100, &fd, to_file);
  lseek(fd, 0, 0);
  uint8_t* back = malloc((size_t)info.stride * info.height);
  d = 0;
  const int reopened = AImageDecoder_createFromFd(fd, &d);
  result = AImageDecoder_decodeImage(d, back, info.stride, (size_t)info.stride * info.height);
  LOG("PNG : écrit %d, rouvert %d, relu %d, identique %d", written, reopened, result, !memcmp(back, pixels, (size_t)info.stride * info.height));
  AImageDecoder_delete(d);
  free(back);
  close(fd);
  ((void (*)(JNIEnv*, jobject, const char*))(*env)[170])(env, path, name);  // ReleaseStringUTFChars
  size_t sizes[3] = {0};
  const int jpeg = AndroidBitmap_compress(&info, space, pixels, JPEG, 90, &sizes[0], count);
  const int lossy = AndroidBitmap_compress(&info, space, pixels, WEBP_LOSSY, 90, &sizes[1], count);
  const int lossless = AndroidBitmap_compress(&info, space, pixels, WEBP_LOSSLESS, 90, &sizes[2], count);
  LOG("JPEG %d, WebP %d et %d, tous écrits %d ; refus de l'application %d, format inconnu %d", jpeg, lossy, lossless,
      sizes[0] > 100 && sizes[1] > 100 && sizes[2] > 100, AndroidBitmap_compress(&info, space, pixels, PNG, 90, 0, refuse),
      AndroidBitmap_compress(&info, space, pixels, 2, 90, sizes, count));
  AndroidBitmap_unlockPixels(env, picture);

  describe(env, "RGB_565", colors);
  if (!AndroidBitmap_lockPixels(env, colors, &pixels)) {
    static const uint16_t values[4] = {0xF800, 0x07E0, 0x001F, 0xFFE0};
    for (int i = 0; i < 4; ++i) ((uint16_t*)pixels)[i] = values[i];
    void* again = 0;
    AndroidBitmap_lockPixels(env, colors, &again);  // a second lock: the same pixels
    LOG("RGB_565 : verrou double, mêmes pixels %d, %d puis %d", again == pixels, AndroidBitmap_unlockPixels(env, colors),
        AndroidBitmap_unlockPixels(env, colors));
  }
  describe(env, "ALPHA_8", mask);
  if (!AndroidBitmap_lockPixels(env, mask, &pixels)) {
    for (int i = 0; i < 4; ++i) ((uint8_t*)pixels)[i] = (uint8_t)(i * 85);
    AndroidBitmap_unlockPixels(env, mask);
  }
  describe(env, "RGBA_F16", half);
  if (!AndroidBitmap_lockPixels(env, half, &pixels)) {
    static const uint16_t magenta[4] = {0x3C00, 0, 0x3C00, 0x3C00};
    for (int i = 0; i < 4; ++i) ((uint16_t*)pixels)[i] = magenta[i];
    AndroidBitmap_unlockPixels(env, half);
  }
}
