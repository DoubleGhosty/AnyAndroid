// libjnigraphics (jnigraphics.cpp, framework-bridge/native_image_decoder.cpp and image_compress.cpp), used as an
// NDK library uses it: android/imagedecoder.h and AndroidBitmap_compress. The files are those of make_images.py,
// whose pixels are known; the results are android-17.0.0_r1's (native/graphics/jni, libs/hwui). Each function
// returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#include "ndk_images_data.h"

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
#define FILE_OF(name) k_##name, sizeof k_##name

extern void* memset(void*, int, size_t);
extern void* memcpy(void*, const void*, size_t);
extern int memcmp(const void*, const void*, size_t), strcmp(const char*, const char*);
extern int open(const char*, int, ...), close(int), pipe(int[2]);
extern long write(int, const void*, size_t), read(int, void*, size_t), lseek(int, long, int);

typedef struct decoder decoder;
typedef struct header header;
typedef struct frame_info frame_info;
typedef struct { int32_t left, top, right, bottom; } ARect;
typedef struct { uint32_t width, height, stride; int32_t format; uint32_t flags; } bitmap_info;
typedef _Bool (*write_function)(void*, const void*, size_t);

extern const char* AImageDecoder_resultToString(int);
extern int AImageDecoder_createFromAAsset(void*, decoder**), AImageDecoder_createFromFd(int, decoder**);
extern int AImageDecoder_createFromBuffer(const void*, size_t, decoder**);
extern void AImageDecoder_delete(decoder*);
extern int AImageDecoder_setAndroidBitmapFormat(decoder*, int32_t), AImageDecoder_setDataSpace(decoder*, int32_t);
extern const header* AImageDecoder_getHeaderInfo(const decoder*);
extern int32_t AImageDecoderHeaderInfo_getWidth(const header*), AImageDecoderHeaderInfo_getHeight(const header*);
extern const char* AImageDecoderHeaderInfo_getMimeType(const header*);
extern int32_t AImageDecoderHeaderInfo_getAndroidBitmapFormat(const header*), AImageDecoderHeaderInfo_getDataSpace(const header*);
extern int AImageDecoderHeaderInfo_getAlphaFlags(const header*);
extern int AImageDecoder_setUnpremultipliedRequired(decoder*, _Bool), AImageDecoder_setTargetSize(decoder*, int32_t, int32_t);
extern int AImageDecoder_computeSampledSize(const decoder*, int, int32_t*, int32_t*), AImageDecoder_setCrop(decoder*, ARect);
extern size_t AImageDecoder_getMinimumStride(decoder*);
extern int AImageDecoder_decodeImage(decoder*, void*, size_t, size_t);
extern _Bool AImageDecoder_isAnimated(decoder*);
extern int32_t AImageDecoder_getRepeatCount(decoder*);
extern int AImageDecoder_advanceFrame(decoder*), AImageDecoder_rewind(decoder*), AImageDecoder_getFrameInfo(decoder*, frame_info*);
extern void AImageDecoder_setInternallyHandleDisposePrevious(decoder*, _Bool);
extern frame_info* AImageDecoderFrameInfo_create(void);
extern void AImageDecoderFrameInfo_delete(frame_info*);
extern int64_t AImageDecoderFrameInfo_getDuration(const frame_info*);
extern ARect AImageDecoderFrameInfo_getFrameRect(const frame_info*);
extern _Bool AImageDecoderFrameInfo_hasAlphaWithinBounds(const frame_info*);
extern int32_t AImageDecoderFrameInfo_getDisposeOp(const frame_info*), AImageDecoderFrameInfo_getBlendOp(const frame_info*);
extern int AndroidBitmap_getInfo(void*, void*, bitmap_info*), AndroidBitmap_lockPixels(void*, void*, void**);
extern int AndroidBitmap_unlockPixels(void*, void*), AndroidBitmap_getHardwareBuffer(void*, void*, void**);
extern int32_t AndroidBitmap_getDataSpace(void*, void*);
extern int AndroidBitmap_compress(const bitmap_info*, int32_t, const void*, int32_t, int32_t, void*, write_function);

enum { SUCCESS = 0, INCOMPLETE = -1, ERROR = -2, INVALID_CONVERSION = -3, INVALID_SCALE = -4, BAD_PARAMETER = -5,
       INVALID_INPUT = -6, SEEK_ERROR = -7, INTERNAL_ERROR = -8, UNSUPPORTED_FORMAT = -9, FINISHED = -10, INVALID_STATE = -11 };
enum { RGBA_8888 = 1, RGB_565 = 4, RGBA_4444 = 7, A_8 = 8, RGBA_F16 = 9, RGBA_1010102 = 10 };
enum { SRGB = 142671872, SCRGB = 411107328, DISPLAY_P3 = 143261696, BT2020_PQ = 163971072 };
enum { JPEG = 0, PNG = 1, WEBP_LOSSY = 3, WEBP_LOSSLESS = 4 };

// Pixels between two margins that nothing may touch.
enum { MARGIN = 64, SPACE = 1 << 16 };
static uint8_t arena[SPACE + 2 * MARGIN];
static uint8_t* const pixels = arena + MARGIN;
static void clear(void) { memset(arena, 0xA5, sizeof arena); }
// Whether nothing was written outside of `rows` rows of `row` bytes, `stride` apart.
static int kept(size_t rows, size_t row, size_t stride) {
  for (size_t i = 0; i < sizeof arena; ++i) {
    const size_t at = i - MARGIN;
    if (i >= MARGIN && at / stride < rows && at % stride < row) continue;
    if (arena[i] != 0xA5) return 0;
  }
  return 1;
}

static uint8_t muldiv(unsigned c, unsigned a) { return (uint8_t)((c * a * 2 + 255) / 510); }  // rounded c * a / 255
static int near(int a, int b, int by) { return a - b <= by && b - a <= by; }
static uint8_t color(int x, int y, int c) {  // make_images.py's rgba
  return (uint8_t)(c == 0 ? x * 50 : c == 1 ? y * 60 : c == 2 ? (x + y) * 20 : 255 - x * 40);
}

int texts(void) {
  static const char* const names[] = {"SUCCESS", "INCOMPLETE", "ERROR", "INVALID_CONVERSION", "INVALID_SCALE", "BAD_PARAMETER",
                                      "INVALID_INPUT", "SEEK_ERROR", "INTERNAL_ERROR", "UNSUPPORTED_FORMAT", "FINISHED", "INVALID_STATE"};
  for (int i = 0; i < 12; ++i) {
    const char* text = AImageDecoder_resultToString(-i);
    CHECK(text && !memcmp(text, "ANDROID_IMAGE_DECODER_", 22) && !strcmp(text + 22, names[i]));
  }
  CHECK(!AImageDecoder_resultToString(1) && !AImageDecoder_resultToString(-12));
  return 0;
}

static int check_header(const uint8_t* file, size_t size, const char* mime, int w, int h, int format, int space, int alpha) {
  decoder* d = 0;
  CHECK(AImageDecoder_createFromBuffer(file, size, &d) == SUCCESS && d);
  const header* i = AImageDecoder_getHeaderInfo(d);
  CHECK(i && !strcmp(AImageDecoderHeaderInfo_getMimeType(i), mime));
  CHECK(AImageDecoderHeaderInfo_getWidth(i) == w && AImageDecoderHeaderInfo_getHeight(i) == h);
  CHECK(AImageDecoderHeaderInfo_getAndroidBitmapFormat(i) == format);
  CHECK(AImageDecoderHeaderInfo_getDataSpace(i) == space);
  CHECK(AImageDecoderHeaderInfo_getAlphaFlags(i) == alpha);
  CHECK(AImageDecoder_getMinimumStride(d) == (size_t)w * (format == RGBA_F16 ? 8 : 4));
  AImageDecoder_delete(d);
  return 0;
}
int headers(void) {
  int line = 0;
  if (!line) line = check_header(FILE_OF(png), "image/png", 5, 4, RGBA_8888, SRGB, 0);
  if (!line) line = check_header(FILE_OF(opaque), "image/png", 4, 4, RGBA_8888, SRGB, 1);
  if (!line) line = check_header(FILE_OF(gray), "image/png", 4, 2, RGBA_8888, SRGB, 1);
  if (!line) line = check_header(FILE_OF(deep), "image/png", 2, 2, RGBA_F16, SCRGB, 1);
  if (!line) line = check_header(FILE_OF(p3), "image/png", 2, 1, RGBA_8888, DISPLAY_P3, 1);
  if (!line) line = check_header(FILE_OF(huge), "image/png", 100000, 90000, RGBA_8888, SRGB, 0);
  if (!line) line = check_header(FILE_OF(gif), "image/gif", 4, 4, RGBA_8888, SRGB, 1);
  if (!line) line = check_header(FILE_OF(jpeg), "image/jpeg", 16, 32, RGBA_8888, SRGB, 1);  // turned
  if (!line) line = check_header(FILE_OF(webp), "image/webp", 5, 4, RGBA_8888, SRGB, 0);
  return line;
}

// What each function does with null and wrong arguments, before it looks at anything else.
int wrong_arguments(void) {
  decoder* d = (decoder*)1;
  CHECK(AImageDecoder_createFromBuffer(0, 5, &d) == BAD_PARAMETER && AImageDecoder_createFromBuffer(k_png, 0, &d) == BAD_PARAMETER);
  CHECK(AImageDecoder_createFromBuffer(FILE_OF(png), 0) == BAD_PARAMETER && d == (decoder*)1);
  CHECK(AImageDecoder_createFromAAsset(0, &d) == BAD_PARAMETER);
  CHECK(AImageDecoder_createFromFd(0, &d) == BAD_PARAMETER && AImageDecoder_createFromFd(-1, &d) == BAD_PARAMETER);
  CHECK(AImageDecoder_createFromFd(12345, &d) == BAD_PARAMETER);
  static const char text[] = "This is no image, whatever its length may be.";
  CHECK(AImageDecoder_createFromBuffer(text, sizeof text, &d) == UNSUPPORTED_FORMAT && !d);
  CHECK(AImageDecoder_createFromBuffer(text, 31, &d) == INCOMPLETE && !d);
  AImageDecoder_delete(0);
  int32_t w, h;
  const ARect r = {0, 0, 1, 1};
  CHECK(!AImageDecoder_getHeaderInfo(0) && !AImageDecoderHeaderInfo_getWidth(0) && !AImageDecoderHeaderInfo_getHeight(0));
  CHECK(!AImageDecoderHeaderInfo_getMimeType(0) && !AImageDecoderHeaderInfo_getAndroidBitmapFormat(0));
  CHECK(AImageDecoderHeaderInfo_getAlphaFlags(0) == BAD_PARAMETER && AImageDecoderHeaderInfo_getDataSpace(0) == BAD_PARAMETER);
  CHECK(AImageDecoder_setAndroidBitmapFormat(0, 1) == BAD_PARAMETER && AImageDecoder_setDataSpace(0, SRGB) == BAD_PARAMETER);
  CHECK(AImageDecoder_setUnpremultipliedRequired(0, 1) == BAD_PARAMETER && AImageDecoder_setTargetSize(0, 1, 1) == BAD_PARAMETER);
  CHECK(AImageDecoder_setCrop(0, r) == BAD_PARAMETER && AImageDecoder_getMinimumStride(0) == 0);
  CHECK(AImageDecoder_decodeImage(0, pixels, 20, 80) == BAD_PARAMETER && !AImageDecoder_isAnimated(0));
  CHECK(AImageDecoder_getRepeatCount(0) == BAD_PARAMETER && AImageDecoder_advanceFrame(0) == BAD_PARAMETER);
  CHECK(AImageDecoder_rewind(0) == BAD_PARAMETER);
  AImageDecoder_setInternallyHandleDisposePrevious(0, 1);
  const ARect none = AImageDecoderFrameInfo_getFrameRect(0);
  CHECK(!none.left && !none.top && !none.right && !none.bottom && !AImageDecoderFrameInfo_hasAlphaWithinBounds(0));
  CHECK(AImageDecoderFrameInfo_getDuration(0) == BAD_PARAMETER && AImageDecoderFrameInfo_getDisposeOp(0) == BAD_PARAMETER);
  CHECK(AImageDecoderFrameInfo_getBlendOp(0) == BAD_PARAMETER);
  AImageDecoderFrameInfo_delete(0);

  CHECK(AImageDecoder_createFromBuffer(FILE_OF(png), &d) == SUCCESS);
  CHECK(AImageDecoder_getFrameInfo(d, 0) == BAD_PARAMETER);
  CHECK(AImageDecoder_computeSampledSize(d, 0, &w, &h) == BAD_PARAMETER && AImageDecoder_computeSampledSize(d, 2, 0, &h) == BAD_PARAMETER);
  CHECK(AImageDecoder_computeSampledSize(d, 2, &w, 0) == BAD_PARAMETER && AImageDecoder_computeSampledSize(0, 2, &w, &h) == BAD_PARAMETER);
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, -1) == BAD_PARAMETER && AImageDecoder_setAndroidBitmapFormat(d, 11) == BAD_PARAMETER);
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, 0) == INVALID_CONVERSION && AImageDecoder_setAndroidBitmapFormat(d, 2) == INVALID_CONVERSION);
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, RGBA_4444) == INVALID_CONVERSION);
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, RGB_565) == INVALID_CONVERSION);  // it has an alpha
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, A_8) == INVALID_CONVERSION);      // and colours
  CHECK(AImageDecoder_setDataSpace(d, 0) == BAD_PARAMETER && AImageDecoder_setDataSpace(d, 5) == BAD_PARAMETER);
  CHECK(AImageDecoder_setTargetSize(d, 0, 4) == INVALID_SCALE && AImageDecoder_setTargetSize(d, 4, -1) == INVALID_SCALE);
  CHECK(AImageDecoder_setTargetSize(d, 1 << 20, 1 << 20) == INVALID_SCALE && AImageDecoder_setTargetSize(d, 0x7fffffff, 1) == INVALID_SCALE);
  static const ARect wrong[] = {{0, 0, 6, 4}, {0, 0, 5, 5}, {-1, 0, 5, 4}, {3, 1, 3, 2}, {0, 3, 2, 1}, {0, 0, 0, 1}};
  for (int i = 0; i < 6; ++i) CHECK(AImageDecoder_setCrop(d, wrong[i]) == BAD_PARAMETER);
  clear();
  CHECK(AImageDecoder_decodeImage(d, 0, 20, 80) == BAD_PARAMETER && AImageDecoder_decodeImage(d, pixels, 0, 80) == BAD_PARAMETER);
  CHECK(AImageDecoder_decodeImage(d, pixels, 19, 80) == BAD_PARAMETER);        // rows too short
  CHECK(AImageDecoder_decodeImage(d, pixels, 22, 200) == BAD_PARAMETER);       // not a whole number of pixels
  CHECK(AImageDecoder_decodeImage(d, pixels, 20, 79) == BAD_PARAMETER);        // too small
  CHECK(AImageDecoder_decodeImage(d, pixels, ~(size_t)3, 80) == BAD_PARAMETER);  // overflows
  CHECK(kept(0, 1, 1));
  CHECK(AImageDecoder_advanceFrame(d) == BAD_PARAMETER && AImageDecoder_rewind(d) == BAD_PARAMETER && !AImageDecoder_isAnimated(d));
  CHECK(AImageDecoder_getRepeatCount(d) == 0);
  frame_info* f = AImageDecoderFrameInfo_create();
  CHECK(f && AImageDecoder_getFrameInfo(d, f) == SUCCESS);
  const ARect whole = AImageDecoderFrameInfo_getFrameRect(f);
  CHECK(!whole.left && !whole.top && whole.right == 5 && whole.bottom == 4 && AImageDecoderFrameInfo_hasAlphaWithinBounds(f));
  CHECK(!AImageDecoderFrameInfo_getDuration(f) && AImageDecoderFrameInfo_getDisposeOp(f) == 1 && AImageDecoderFrameInfo_getBlendOp(f) == 1);
  AImageDecoderFrameInfo_delete(f);
  AImageDecoder_delete(d);

  void* p;
  bitmap_info info;
  CHECK(AndroidBitmap_getInfo(0, 0, &info) == -1 && AndroidBitmap_lockPixels(0, 0, &p) == -1 && AndroidBitmap_unlockPixels(0, 0) == -1);
  CHECK(AndroidBitmap_getDataSpace(0, 0) == 0 && AndroidBitmap_getHardwareBuffer(0, 0, &p) == -1);
  return 0;
}

// PNG and WebP: premultiplied to the last bit, then straight, in rows longer than the image.
// SkPngCodec rounds the premultiplied colours, libwebp cuts them (PREMULTIPLY of its dsp/alpha_processing.c).
static int check_colors(const uint8_t* file, size_t size) {
  const int webp = file[0] == 'R';
  decoder* d;
  CHECK(AImageDecoder_createFromBuffer(file, size, &d) == SUCCESS);
  for (int straight = 0; straight < 2; ++straight) {
    CHECK(AImageDecoder_setUnpremultipliedRequired(d, straight) == SUCCESS);
    clear();
    CHECK(AImageDecoder_decodeImage(d, pixels, 28, 28 * 3 + 20) == SUCCESS);  // the last row may be short
    CHECK(kept(4, 20, 28));
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 5; ++x) {
        const uint8_t* p = pixels + 28 * y + 4 * x;
        const int a = color(x, y, 3);
        for (int c = 0; c < 3; ++c) CHECK(p[c] == (straight ? color(x, y, c) : webp ? color(x, y, c) * a / 255 : muldiv(color(x, y, c), a)));
        CHECK(p[3] == a);
      }
    }
  }
  AImageDecoder_delete(d);
  return 0;
}
int colors(void) {
  const int line = check_colors(FILE_OF(png));
  return line ? line : check_colors(FILE_OF(webp));
}

int formats(void) {
  decoder* d;
  CHECK(AImageDecoder_createFromBuffer(FILE_OF(opaque), &d) == SUCCESS);
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, RGB_565) == SUCCESS && AImageDecoder_getMinimumStride(d) == 8);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 10, 40) == SUCCESS && kept(4, 8, 10));
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      uint16_t v;
      memcpy(&v, pixels + 10 * y + 2 * x, 2);
      CHECK(v == (color(x, y, 0) >> 3 << 11 | color(x, y, 1) >> 2 << 5 | color(x, y, 2) >> 3));
    }
  }
  // Ten bits a channel: accepted, but only a HEIF can give them.
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, RGBA_1010102) == SUCCESS && AImageDecoder_getMinimumStride(d) == 16);
  CHECK(AImageDecoder_decodeImage(d, pixels, 16, 64) == INVALID_CONVERSION);
  AImageDecoder_delete(d);

  CHECK(AImageDecoder_createFromBuffer(FILE_OF(gray), &d) == SUCCESS);
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, A_8) == SUCCESS && AImageDecoder_getMinimumStride(d) == 4);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 5, 10) == SUCCESS && kept(2, 4, 5));
  for (int i = 0; i < 8; ++i) CHECK(pixels[i / 4 * 5 + i % 4] == i * 30);
  AImageDecoder_delete(d);

  CHECK(AImageDecoder_createFromBuffer(FILE_OF(deep), &d) == SUCCESS);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 16, 32) == SUCCESS && kept(2, 16, 16));
  static const uint16_t row[8] = {0x3C00, 0, 0, 0x3C00, 0, 0x3C00, 0, 0x3C00};  // red, green: 1.0 in half floats
  CHECK(!memcmp(pixels, row, 16) && !memcmp(pixels + 16, row, 16));
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, RGBA_8888) == SUCCESS);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 8, 16) == SUCCESS && kept(2, 8, 8));
  static const uint8_t bytes[8] = {255, 0, 0, 255, 0, 255, 0, 255};
  CHECK(!memcmp(pixels, bytes, 8));
  AImageDecoder_delete(d);
  return 0;
}

int data_spaces(void) {
  decoder* d;
  CHECK(AImageDecoder_createFromBuffer(FILE_OF(p3), &d) == SUCCESS);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 8, 8) == SUCCESS);  // as the file has them
  CHECK(pixels[0] == 255 && !pixels[1] && !pixels[2] && pixels[4] == 128 && pixels[5] == 128 && pixels[6] == 128);
  CHECK(AImageDecoder_setDataSpace(d, SRGB) == SUCCESS);
  CHECK(AImageDecoder_decodeImage(d, pixels, 8, 8) == SUCCESS);  // out of sRGB's gamut: clipped
  CHECK(pixels[0] == 255 && !pixels[1] && !pixels[2] && near(pixels[4], 128, 1) && near(pixels[6], 128, 1));
  CHECK(AImageDecoderHeaderInfo_getDataSpace(AImageDecoder_getHeaderInfo(d)) == DISPLAY_P3);  // the file's, still
  AImageDecoder_delete(d);
  // SkWuffsCodec converts no colour of a GIF: sRGB's red, whatever is asked.
  CHECK(AImageDecoder_createFromBuffer(FILE_OF(gif), &d) == SUCCESS);
  CHECK(AImageDecoder_setDataSpace(d, DISPLAY_P3) == SUCCESS && AImageDecoder_decodeImage(d, pixels, 16, 64) == SUCCESS);
  CHECK(pixels[0] == 255 && !pixels[1] && !pixels[2] && pixels[3] == 255);
  AImageDecoder_delete(d);
  // sRGB's red is (0.9175, 0.2003, 0.1386) in Display P3 (CSS Color 4).
  CHECK(AImageDecoder_createFromBuffer(FILE_OF(deep), &d) == SUCCESS);
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, RGBA_8888) == SUCCESS && AImageDecoder_setDataSpace(d, DISPLAY_P3) == SUCCESS);
  CHECK(AImageDecoder_decodeImage(d, pixels, 8, 16) == SUCCESS);
  CHECK(near(pixels[0], 234, 1) && near(pixels[1], 51, 1) && near(pixels[2], 35, 1) && pixels[3] == 255);
  AImageDecoder_delete(d);
  return 0;
}

int sizes(void) {
  decoder* d;
  int32_t w = 0, h = 0;
  CHECK(AImageDecoder_createFromBuffer(FILE_OF(png), &d) == SUCCESS);
  CHECK(AImageDecoder_computeSampledSize(d, 1, &w, &h) == SUCCESS && w == 5 && h == 4);
  CHECK(AImageDecoder_computeSampledSize(d, 2, &w, &h) == SUCCESS && w == 2 && h == 2);
  CHECK(AImageDecoder_computeSampledSize(d, 100, &w, &h) == SUCCESS && w == 1 && h == 1);
  // A crop alone: the pixels of the image, moved.
  const ARect part = {1, 2, 4, 4};
  CHECK(AImageDecoder_setCrop(d, part) == SUCCESS && AImageDecoder_getMinimumStride(d) == 12);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 12, 24) == SUCCESS && kept(2, 12, 12));
  for (int y = 0; y < 2; ++y) {
    for (int x = 0; x < 3; ++x) {
      const int a = color(x + 1, y + 2, 3);
      CHECK(pixels[12 * y + 4 * x + 3] == a);
      for (int c = 0; c < 3; ++c) CHECK(pixels[12 * y + 4 * x + c] == muldiv(color(x + 1, y + 2, c), a));
    }
  }
  // The crop must stay inside the target; an empty rectangle takes it away.
  CHECK(AImageDecoder_setTargetSize(d, 3, 4) == INVALID_SCALE && AImageDecoder_setTargetSize(d, 5, 3) == INVALID_SCALE);
  const ARect none = {0, 0, 0, 0};
  CHECK(AImageDecoder_setCrop(d, none) == SUCCESS && AImageDecoder_getMinimumStride(d) == 20);
  // The sampled size takes the middle pixel of each group.
  CHECK(AImageDecoder_setTargetSize(d, 2, 2) == SUCCESS);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 8, 16) == SUCCESS && kept(2, 8, 8));
  CHECK(pixels[3] == color(1, 1, 3) && pixels[1] == muldiv(60, pixels[3]) && pixels[8 + 4 + 3] == color(3, 3, 3));
  // Another size is drawn: no straight colours then, whichever is asked first.
  CHECK(AImageDecoder_setTargetSize(d, 10, 8) == SUCCESS && AImageDecoder_setUnpremultipliedRequired(d, 1) == INVALID_CONVERSION);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 40, 320) == SUCCESS && kept(8, 40, 40));
  CHECK(pixels[3] == 255 && pixels[36 + 3] == color(4, 0, 3) && near(pixels[320 - 40 + 1], 180, 1));
  CHECK(AImageDecoder_setTargetSize(d, 5, 4) == SUCCESS && AImageDecoder_setUnpremultipliedRequired(d, 1) == SUCCESS);
  CHECK(AImageDecoder_setTargetSize(d, 10, 8) == INVALID_SCALE);
  AImageDecoder_delete(d);

  // A JPEG turned by its EXIF orientation: red over blue, 16 x 32.
  CHECK(AImageDecoder_createFromBuffer(FILE_OF(jpeg), &d) == SUCCESS);
  CHECK(AImageDecoder_computeSampledSize(d, 2, &w, &h) == SUCCESS && w == 8 && h == 16);
  for (int half = 0; half < 2; ++half) {
    if (half) CHECK(AImageDecoder_setTargetSize(d, w, h) == SUCCESS);
    const int width = half ? 8 : 16, height = 2 * width;
    CHECK(AImageDecoder_getMinimumStride(d) == (size_t)width * 4);
    clear();
    CHECK(AImageDecoder_decodeImage(d, pixels, width * 4, width * 4 * height) == SUCCESS && kept(height, width * 4, width * 4));
    for (int y = 0; y < height; ++y) {
      if (y >= width - 2 && y < width + 2) continue;
      for (int x = 0; x < width; ++x) {
        const uint8_t* p = pixels + 4 * (width * y + x);
        CHECK(near(p[0], y < width ? 255 : 0, 6) && near(p[1], 0, 6) && near(p[2], y < width ? 0 : 255, 6) && p[3] == 255);
      }
    }
  }
  const ARect blue = {2, 10, 5, 16};
  CHECK(AImageDecoder_setCrop(d, blue) == SUCCESS);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 12, 72) == SUCCESS && kept(6, 12, 12) && pixels[2] > 240 && pixels[0] < 10 && pixels[60] < 10);
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, RGB_565) == SUCCESS && AImageDecoder_getMinimumStride(d) == 6);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 6, 36) == SUCCESS && kept(6, 6, 6) && (pixels[0] & 0x1F) > 28);
  AImageDecoder_delete(d);
  return 0;
}

// The canvases of the GIF, as Pillow composes them too.
static const char* const kCanvases[5] = {"RRRRRRRRRRRRRRRR", "BRRRRBRRRRRRRRRR", "BRRRRBRRRRGGRRGG", "BRRWRBRWRRRWRRRW",
                                         "BRRRRBRRRRRRGRRR"};
static int shows(const char* canvas, int scale) {
  for (int y = 0; y < 4 * scale; ++y) {
    for (int x = 0; x < 4 * scale; ++x) {
      if (scale > 1 && (x % scale != scale / 2 || y % scale != scale / 2)) continue;  // between two pixels: mixed
      const char c = canvas[y / scale * 4 + x / scale];
      const uint8_t* p = pixels + 4 * (4 * scale * y + x);
      if ((p[0] > 200) != (c == 'R' || c == 'W') || (p[1] > 200) != (c == 'G' || c == 'W') || (p[2] > 200) != (c == 'B' || c == 'W')) return 0;
      if (p[3] != 255) return 0;
    }
  }
  return 1;
}
int animation(void) {
  static const struct { int ms, l, t, r, b, dispose; _Bool alpha; } frames[5] = {
      {100, 0, 0, 4, 4, 1, 0}, {50, 0, 0, 2, 2, 1, 1}, {70, 2, 2, 4, 4, 3, 0}, {3000, 3, 0, 4, 4, 3, 0}, {10, 0, 3, 1, 4, 2, 0}};
  decoder* d;
  CHECK(AImageDecoder_createFromBuffer(FILE_OF(gif), &d) == SUCCESS);
  CHECK(AImageDecoder_isAnimated(d) && AImageDecoder_getRepeatCount(d) == 3);
  frame_info* f = AImageDecoderFrameInfo_create();
  for (int turn = 0; turn < 2; ++turn) {
    clear();
    for (int i = 0; i < 5; ++i) {
      if (i) CHECK(AImageDecoder_advanceFrame(d) == SUCCESS);
      CHECK(AImageDecoder_getFrameInfo(d, f) == SUCCESS);
      const ARect r = AImageDecoderFrameInfo_getFrameRect(f);
      CHECK(r.left == frames[i].l && r.top == frames[i].t && r.right == frames[i].r && r.bottom == frames[i].b);
      CHECK(AImageDecoderFrameInfo_getDuration(f) == frames[i].ms * 1000000ll && AImageDecoderFrameInfo_getBlendOp(f) == 2);
      CHECK(AImageDecoderFrameInfo_getDisposeOp(f) == frames[i].dispose && AImageDecoderFrameInfo_hasAlphaWithinBounds(f) == frames[i].alpha);
      CHECK(AImageDecoder_decodeImage(d, pixels, 16, 64) == SUCCESS);
      CHECK(shows(kCanvases[i], 1) && kept(4, 16, 16));
    }
    // Only the first image may be described otherwise.
    const ARect r = {0, 0, 1, 1};
    CHECK(AImageDecoder_setAndroidBitmapFormat(d, RGBA_8888) == INVALID_STATE && AImageDecoder_setDataSpace(d, SRGB) == INVALID_STATE);
    CHECK(AImageDecoder_setUnpremultipliedRequired(d, 0) == INVALID_STATE && AImageDecoder_setTargetSize(d, 4, 4) == INVALID_STATE);
    CHECK(AImageDecoder_setCrop(d, r) == INVALID_STATE && AImageDecoder_setDataSpace(d, 0) == BAD_PARAMETER);
    for (int i = 0; i < 2; ++i) {
      CHECK(AImageDecoder_advanceFrame(d) == FINISHED && AImageDecoder_decodeImage(d, pixels, 16, 64) == FINISHED);
      CHECK(AImageDecoder_getFrameInfo(d, f) == FINISHED);
    }
    CHECK(AImageDecoder_decodeImage(d, pixels, 15, 64) == BAD_PARAMETER);
    CHECK(AImageDecoder_rewind(d) == SUCCESS);
  }
  AImageDecoderFrameInfo_delete(f);
  // Twice as large: each image is drawn over the previous one, reduced back.
  CHECK(AImageDecoder_setTargetSize(d, 20, 20) == SUCCESS);
  for (int i = 0; i < 5; ++i) {
    if (i) CHECK(AImageDecoder_advanceFrame(d) == SUCCESS);
    CHECK(AImageDecoder_decodeImage(d, pixels, 80, 1600) == SUCCESS && kept(20, 80, 80) && shows(kCanvases[i], 5));
  }
  CHECK(AImageDecoder_rewind(d) == SUCCESS && AImageDecoder_setTargetSize(d, 4, 4) == SUCCESS);
  // The caller keeps the image to restore itself: it gives it back before the next one.
  AImageDecoder_setInternallyHandleDisposePrevious(d, 0);
  uint8_t saved[64];
  for (int i = 0; i < 5; ++i) {
    if (i) CHECK(AImageDecoder_advanceFrame(d) == SUCCESS);
    if (i >= 3) memcpy(pixels, saved, 64);
    CHECK(AImageDecoder_decodeImage(d, pixels, 16, 64) == SUCCESS && shows(kCanvases[i], 1));
    if (i == 1) memcpy(saved, pixels, 64);
  }
  CHECK(AImageDecoder_rewind(d) == SUCCESS);
  // RGB_565 is only for a still image.
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, RGB_565) == SUCCESS && AImageDecoder_advanceFrame(d) == INVALID_STATE);
  CHECK(AImageDecoder_setAndroidBitmapFormat(d, RGBA_F16) == SUCCESS && AImageDecoder_advanceFrame(d) == SUCCESS);
  AImageDecoder_delete(d);
  return 0;
}

// Each file cut after each of its bytes: never a crash, never a byte outside of the buffer, one of the
// results a cut file has; and what is there when only the end is missing.
static int check_cuts(const uint8_t* file, size_t size, int row, int rows) {
  static uint8_t cut[1024];  // the bytes after the cut would show a reading past the end
  int last = INCOMPLETE, worked = 0;
  for (size_t n = 1; n < size; ++n) {
    memset(cut, 0xEE, sizeof cut);
    memcpy(cut, file, n);
    decoder* d;
    const int made = AImageDecoder_createFromBuffer(cut, n, &d);
    CHECK((made == SUCCESS) == (d != 0));
    CHECK(made == SUCCESS || made == INCOMPLETE);
    CHECK(made == SUCCESS || last == INCOMPLETE);  // once there is enough for the header, there always is
    last = made;
    if (made) continue;
    clear();
    int result = AImageDecoder_decodeImage(d, pixels, row, (size_t)row * rows);
    CHECK(result == SUCCESS || result == INCOMPLETE || result == FINISHED);
    CHECK(kept(rows, row, row));
    worked = result == SUCCESS;
    while (AImageDecoder_advanceFrame(d) == SUCCESS) {
      result = AImageDecoder_decodeImage(d, pixels, row, (size_t)row * rows);
      CHECK(result == SUCCESS || result == INCOMPLETE);
    }
    CHECK(kept(rows, row, row));
    AImageDecoder_delete(d);
  }
  CHECK(last == SUCCESS);
  return worked ? 0 : -1;
}
int cut_files(void) {
  int line = 0;
#define CUT(name, row, rows, whole) \
  line = check_cuts(FILE_OF(name), row, rows); \
  if (line != (whole ? 0 : -1)) return line > 0 ? line : __LINE__
  CUT(png, 20, 4, 1);  // without its IEND chunk's end, every row is there
  CUT(opaque, 16, 4, 1);
  CUT(gray, 16, 2, 1);
  CUT(deep, 16, 2, 1);
  CUT(gif, 16, 4, 1);
  CUT(jpeg, 64, 32, 0);
#undef CUT
  // The rows before the cut are right, those after it are transparent.
  decoder* d;
  static const uint8_t stored[] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 1, 0, 0, 0, 4, 8, 6, 0, 0, 0, 0, 0, 0, 0,
                                   0, 0, 0, 31, 'I', 'D', 'A', 'T', 0x78, 1, 1, 20, 0, 0xEB, 0xFF, 0, 1, 2, 3, 255, 0, 5, 6, 7, 255, 0, 9};
  clear();
  CHECK(AImageDecoder_createFromBuffer(stored, sizeof stored, &d) == SUCCESS);
  CHECK(AImageDecoder_decodeImage(d, pixels, 4, 16) == INCOMPLETE && kept(4, 4, 4));
  static const uint8_t expected[16] = {1, 2, 3, 255, 5, 6, 7, 255};
  CHECK(!memcmp(pixels, expected, 16));
  AImageDecoder_delete(d);
  return 0;
}

// Files that lie, and each byte of the others changed in turn.
int hostile_files(void) {
  decoder* d;
  CHECK(AImageDecoder_createFromBuffer(FILE_OF(huge), &d) == SUCCESS);
  CHECK(AImageDecoder_setTargetSize(d, 100000, 90000) == INVALID_SCALE);
  CHECK(AImageDecoder_setTargetSize(d, 4, 4) == SUCCESS);
  clear();
  CHECK(AImageDecoder_decodeImage(d, pixels, 16, 64) < 0 && kept(4, 16, 16));
  AImageDecoder_delete(d);
  static uint8_t changed[1024];
  static const struct { const uint8_t* file; size_t size; } files[] = {{FILE_OF(png)}, {FILE_OF(gif)}, {FILE_OF(p3)}, {FILE_OF(webp)}};
  static const uint8_t masks[] = {0x01, 0x80, 0xFF};
  for (int k = 0; k < 4; ++k) {
    for (size_t at = 0; at < files[k].size; ++at) {
      for (int m = 0; m < 3; ++m) {
        memcpy(changed, files[k].file, files[k].size);
        changed[at] ^= masks[m];
        if (AImageDecoder_createFromBuffer(changed, files[k].size, &d)) continue;
        clear();
        if (AImageDecoder_setTargetSize(d, 6, 5) == SUCCESS) {
          for (int i = 0; i < 6; ++i) {
            AImageDecoder_decodeImage(d, pixels, 24, 120);
            CHECK(kept(5, 24, 24));
            if (AImageDecoder_advanceFrame(d)) break;
          }
        }
        AImageDecoder_delete(d);
      }
    }
  }
  return 0;
}

int descriptors(const char* path) {
  static const uint8_t before[7] = "before";
  int fd = open(path, 02 | 0100 | 01000, 0600);  // O_RDWR | O_CREAT | O_TRUNC
  CHECK(fd > 0 && write(fd, before, 7) == 7 && write(fd, k_opaque, sizeof k_opaque) == (long)sizeof k_opaque);
  CHECK(lseek(fd, 7, 0) == 7);
  decoder* d;
  CHECK(AImageDecoder_createFromFd(fd, &d) == SUCCESS);
  CHECK(AImageDecoder_decodeImage(d, pixels, 16, 64) == SUCCESS && pixels[16 + 4] == 50 && pixels[16 + 5] == 60);
  AImageDecoder_delete(d);
  char c;
  CHECK(read(fd, &c, 1) == 1 && (uint8_t)c == 0x89);  // the application's descriptor is as it was
  CHECK(lseek(fd, 0, 2) > 0 && AImageDecoder_createFromFd(fd, &d) != SUCCESS);  // at the end: nothing to read
  close(fd);
  int ends[2];
  CHECK(!pipe(ends) && AImageDecoder_createFromFd(ends[0], &d) == BAD_PARAMETER);  // cannot seek
  close(ends[0]), close(ends[1]);
  return 0;
}

// AndroidBitmap_compress.
typedef struct { uint8_t bytes[8192]; size_t size; int calls, stop_at; } output;
static _Bool keep(void* context, const void* data, size_t size) {
  output* o = context;
  if (++o->calls == o->stop_at || size > sizeof o->bytes - o->size) return 0;
  memcpy(o->bytes + o->size, data, size);
  o->size += size;
  return 1;
}
static output out;
static int encode(const bitmap_info* info, int32_t space, const void* from, int format, int quality) {
  out.size = 0, out.calls = 0, out.stop_at = 0;
  return AndroidBitmap_compress(info, space, from, format, quality, &out, keep);
}

int compression(void) {
  uint8_t image[4 * 24];
  memset(image, 0xEE, sizeof image);
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 5; ++x) for (int c = 0; c < 4; ++c) image[24 * y + 4 * x + c] = color(x, y, c);
  }
  const bitmap_info straight = {5, 4, 24, RGBA_8888, 2};
  // Without loss, and back; the padding of the rows is not read as pixels.
  static const int lossless[] = {PNG, WEBP_LOSSLESS};
  for (int k = 0; k < 2; ++k) {
    CHECK(encode(&straight, SRGB, image, lossless[k], 80) == 0 && out.size > 40);
    decoder* d;
    CHECK(AImageDecoder_createFromBuffer(out.bytes, out.size, &d) == SUCCESS);
    CHECK(!strcmp(AImageDecoderHeaderInfo_getMimeType(AImageDecoder_getHeaderInfo(d)), k ? "image/webp" : "image/png"));
    CHECK(AImageDecoderHeaderInfo_getDataSpace(AImageDecoder_getHeaderInfo(d)) == SRGB);
    CHECK(AImageDecoder_setUnpremultipliedRequired(d, 1) == SUCCESS && AImageDecoder_decodeImage(d, pixels, 24, 96) == SUCCESS);
    for (int y = 0; y < 4; ++y) CHECK(!memcmp(pixels + 24 * y, image + 24 * y, 20));
    AImageDecoder_delete(d);
    // The colours of Display P3 come with their profile.
    CHECK(encode(&straight, DISPLAY_P3, image, lossless[k], 80) == 0);
    CHECK(AImageDecoder_createFromBuffer(out.bytes, out.size, &d) == SUCCESS);
    CHECK(AImageDecoderHeaderInfo_getDataSpace(AImageDecoder_getHeaderInfo(d)) == DISPLAY_P3);
    AImageDecoder_delete(d);
  }
  // Two flat halves, opaque and RGB_565, by the formats with loss.
  static uint16_t halves[16 * 32];
  for (int i = 0; i < 16 * 32; ++i) halves[i] = i % 32 < 16 ? 0xF800 : 0x001F;
  const bitmap_info small = {32, 16, 64, RGB_565, 1};
  static const int lossy[] = {JPEG, WEBP_LOSSY};
  for (int k = 0; k < 2; ++k) {
    CHECK(encode(&small, k ? SRGB : DISPLAY_P3, halves, lossy[k], 90) == 0);
    decoder* d;
    CHECK(AImageDecoder_createFromBuffer(out.bytes, out.size, &d) == SUCCESS);
    const header* i = AImageDecoder_getHeaderInfo(d);
    CHECK(!strcmp(AImageDecoderHeaderInfo_getMimeType(i), k ? "image/webp" : "image/jpeg") && AImageDecoderHeaderInfo_getAlphaFlags(i) == 1);
    CHECK(AImageDecoderHeaderInfo_getDataSpace(i) == (k ? SRGB : DISPLAY_P3));
    CHECK(AImageDecoder_decodeImage(d, pixels, 128, 2048) == SUCCESS);
    const uint8_t *left = pixels + 128 * 8 + 4 * 4, *right = left + 4 * 20;
    CHECK(left[0] > 240 && left[1] < 12 && left[2] < 12 && right[0] < 12 && right[1] < 12 && right[2] > 240);
    AImageDecoder_delete(d);
  }
  // A JPEG has no alpha: premultiplied colours are kept as they are, black where transparent.
  uint32_t clear_pixels[64];
  memset(clear_pixels, 0, sizeof clear_pixels);
  const bitmap_info transparent = {8, 8, 32, RGBA_8888, 0};
  CHECK(encode(&transparent, SRGB, clear_pixels, JPEG, 100) == 0);
  // Half floats: 16 bits a channel in a PNG.
  uint16_t halffloats[4] = {0x3C00, 0, 0x3800, 0x3C00};
  const bitmap_info f16 = {1, 1, 8, RGBA_F16, 1};
  CHECK(encode(&f16, SCRGB, halffloats, PNG, 0) == 0 && out.bytes[24] == 16 && out.bytes[25] == 2);
  return 0;
}

int refused_compression(void) {
  uint32_t image[4] = {~0u, ~0u, ~0u, ~0u};
  const bitmap_info good = {2, 2, 8, RGBA_8888, 0};
  CHECK(AndroidBitmap_compress(0, SRGB, image, PNG, 80, &out, keep) == -1);
  CHECK(encode(&good, SRGB, 0, PNG, 80) == -1 && AndroidBitmap_compress(&good, SRGB, image, PNG, 80, &out, 0) == -1);
  CHECK(encode(&good, SRGB, image, PNG, -1) == -1 && encode(&good, SRGB, image, PNG, 101) == -1);
  CHECK(encode(&good, SRGB, image, 2, 80) == -1 && encode(&good, SRGB, image, 5, 80) == -1);  // CompressFormat.WEBP: Java's
  CHECK(encode(&good, 0, image, PNG, 80) == -1 && encode(&good, 5, image, PNG, 80) == -1);
  static const bitmap_info wrong[] = {{2, 2, 8, 0, 0}, {2, 2, 8, RGBA_4444, 0}, {2, 2, 8, 11, 0}, {2, 2, 8, RGBA_8888, 3}, {2, 2, 7, RGBA_8888, 0},
                                      {2, 2, 4, RGBA_8888, 0}, {2, 2, 9, RGBA_8888, 0}, {2, 1u << 31, 8, RGBA_8888, 0}, {1u << 31, 2, 8, RGBA_8888, 0},
                                      {2, 1u << 20, 1u << 20, RGBA_8888, 0}, {0xFFFFFFFF, 1, 0xFFFFFFFC, RGBA_8888, 0}};
  for (int i = 0; i < 11; ++i) CHECK(encode(&wrong[i], SRGB, image, PNG, 80) == -1);
  CHECK(!out.calls);
  // No format holds an ALPHA_8 image; its data space is not looked at.
  const bitmap_info alpha = {2, 2, 2, A_8, 0};
  CHECK(encode(&alpha, 0, image, PNG, 80) == -2 && !out.calls);
  // The application's function stops the encoding.
  out.calls = 0, out.stop_at = 1;
  CHECK(AndroidBitmap_compress(&good, SRGB, image, PNG, 80, &out, keep) == -2 && out.calls == 1);
  return 0;
}
