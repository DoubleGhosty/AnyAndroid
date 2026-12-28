// libnativesystem.so of the native-system sample: the system's fonts (android/system_fonts.h, font_matcher.h),
// built by clang and lld without the NDK. The fonts of the iterator are
// compared with those of SystemFonts.getAvailableFonts(), which Java hands over, and each file is opened. What is found
// is logged.
#include <stddef.h>
#include <stdint.h>

typedef const void* const* JNIEnv;  // a pointer to the function table
typedef void* jobject;
typedef struct AFont AFont;

extern int __android_log_print(int, const char*, const char*, ...);
extern int snprintf(char*, size_t, const char*, ...), strcmp(const char*, const char*);
extern size_t strlen(const char*);
extern char* strrchr(const char*, int);
extern int open(const char*, int, ...), close(int);
extern long read(int, void*, size_t);

extern void *ASystemFontIterator_open(void), ASystemFontIterator_close(void*);
extern AFont* ASystemFontIterator_next(void*);
extern void AFont_close(AFont*);
extern const char *AFont_getFontFilePath(const AFont*), *AFont_getLocale(const AFont*);
extern uint16_t AFont_getWeight(const AFont*);
extern _Bool AFont_isItalic(const AFont*);
extern size_t AFont_getCollectionIndex(const AFont*), AFont_getAxisCount(const AFont*);
extern uint32_t AFont_getAxisTag(const AFont*, uint32_t);
extern float AFont_getAxisValue(const AFont*, uint32_t);
extern void *AFontMatcher_create(void), AFontMatcher_destroy(void*), AFontMatcher_setStyle(void*, uint16_t, _Bool);
extern void AFontMatcher_setLocales(void*, const char*);
extern AFont* AFontMatcher_match(const void*, const char*, const uint16_t*, uint32_t, uint32_t*);

#define LOG(...) __android_log_print(4, "native-system", __VA_ARGS__)

// The functions of jni.h used here, by their place in the table.
#define FN(type, at) ((type)(*env)[at])
typedef jobject (*FindClass)(JNIEnv*, const char*);
typedef void* (*GetMethodID)(JNIEnv*, jobject, const char*, const char*);
typedef jobject (*CallObject)(JNIEnv*, jobject, void*, ...);
typedef int32_t (*CallInt)(JNIEnv*, jobject, void*, ...);
typedef float (*CallFloat)(JNIEnv*, jobject, void*, ...);
typedef void* (*OneObject)(JNIEnv*, jobject);
typedef int32_t (*ObjectSize)(JNIEnv*, jobject);
typedef jobject (*ArrayItem)(JNIEnv*, jobject, int32_t);
typedef const char* (*GetChars)(JNIEnv*, jobject, uint8_t*);
typedef void (*ReleaseChars)(JNIEnv*, jobject, const char*);
typedef int (*PushFrame)(JNIEnv*, int32_t);
static void* method(JNIEnv* env, jobject on, const char* name, const char* signature) {
  return FN(GetMethodID, 33)(env, FN(OneObject, 31 /* GetObjectClass */)(env, on), name, signature);
}
#define OBJECT(on, name, sig) FN(CallObject, 34)(env, on, method(env, on, name, sig))
#define INT(on, name) FN(CallInt, 49)(env, on, method(env, on, name, "()I"))
#define FLOAT(on, name) FN(CallFloat, 55)(env, on, method(env, on, name, "()F"))
#define STRING "()Ljava/lang/String;"

enum { MOST = 1000, LONG = 256 };
static char java_fonts[MOST][LONG];
static uint8_t seen[MOST];

// One line for a font, the same from Java and from libandroid. An axis' value is written in thousandths.
static void add_axis(char* line, uint32_t tag, float value) {
  const size_t n = strlen(line);
  snprintf(line + n, LONG - n, " %c%c%c%c=%d", tag >> 24, tag >> 16 & 255, tag >> 8 & 255, tag & 255, (int)(value * 1000));
}
static void java_font(JNIEnv* env, jobject font, char* line) {
  jobject path = OBJECT(OBJECT(font, "getFile", "()Ljava/io/File;"), "getPath", STRING);
  jobject style = OBJECT(font, "getStyle", "()Landroid/graphics/fonts/FontStyle;");
  jobject tags = OBJECT(OBJECT(font, "getLocaleList", "()Landroid/os/LocaleList;"), "toLanguageTags", STRING);
  const char *p = FN(GetChars, 169)(env, path, 0), *t = FN(GetChars, 169)(env, tags, 0);
  snprintf(line, LONG, "%s %d %d %d [%s]", p, INT(font, "getTtcIndex"), INT(style, "getWeight"), INT(style, "getSlant"), t);
  FN(ReleaseChars, 170)(env, path, p), FN(ReleaseChars, 170)(env, tags, t);
  jobject axes = OBJECT(font, "getAxes", "()[Landroid/graphics/fonts/FontVariationAxis;");
  for (int32_t i = 0, n = axes ? FN(ObjectSize, 171)(env, axes) : 0; i < n; ++i) {
    jobject axis = FN(ArrayItem, 173)(env, axes, i), tag = OBJECT(axis, "getTag", STRING);
    const uint8_t* c = (const uint8_t*)FN(GetChars, 169)(env, tag, 0);
    add_axis(line, (uint32_t)c[0] << 24 | (uint32_t)c[1] << 16 | (uint32_t)c[2] << 8 | c[3], FLOAT(axis, "getStyleValue"));
    FN(ReleaseChars, 170)(env, tag, (const char*)c);
  }
}
static void native_font(const AFont* f, char* line) {
  const char* locale = AFont_getLocale(f);
  snprintf(line, LONG, "%s %d %d %d [%s]", AFont_getFontFilePath(f), (int)AFont_getCollectionIndex(f), AFont_getWeight(f),
           AFont_isItalic(f), locale ? locale : "");
  for (uint32_t i = 0; i < AFont_getAxisCount(f); ++i) add_axis(line, AFont_getAxisTag(f, i), AFont_getAxisValue(f, i));
}
// Whether the file is a font: TrueType, OpenType, or a collection.
static _Bool is_font_file(const char* path) {
  uint8_t magic[4] = {0};
  const int fd = open(path, 0);
  const _Bool got = fd >= 0 && read(fd, magic, 4) == 4;
  if (fd >= 0) close(fd);
  const uint32_t m = (uint32_t)magic[0] << 24 | (uint32_t)magic[1] << 16 | (uint32_t)magic[2] << 8 | magic[3];
  return got && (m == 0x00010000 || m == 0x4F54544F || m == 0x74746366 || m == 0x74727565);
}

static _Bool fonts(JNIEnv* env, jobject set) {
  jobject all = OBJECT(set, "toArray", "()[Ljava/lang/Object;");
  const int32_t java = FN(ObjectSize, 171)(env, all);
  for (int32_t i = 0; i < java && i < MOST; ++i) {
    FN(PushFrame, 19)(env, 64);
    java_font(env, FN(ArrayItem, 173)(env, all, i), java_fonts[i]);
    FN(OneObject, 20 /* PopLocalFrame */)(env, 0);
  }
  int native = 0, same = 0, files = 0, unknown = 0;
  void* it = ASystemFontIterator_open();
  for (AFont* f; (f = ASystemFontIterator_next(it)); AFont_close(f), ++native) {
    char line[LONG];
    native_font(f, line);
    int found = 0;  // Java may have a font twice, which libandroid gives once
    for (int32_t i = 0; i < java && i < MOST; ++i) {
      if (!seen[i] && !strcmp(java_fonts[i], line)) seen[i] = 1, ++found;
    }
    same += found;
    if (!found) LOG("police inconnue de Java : %s", line), ++unknown;
    if (is_font_file(AFont_getFontFilePath(f))) ++files;
  }
  ASystemFontIterator_close(it);
  const _Bool good = native > 100 && !unknown && same == java && files == native;
  LOG("polices : les mêmes que Java %d, toutes ouvertes %d, plus de 100 %d", !unknown && same == java, files == native, native > 100);
  if (!good) LOG("polices : %d natives, %d de Java, %d communes, %d ouvertes", native, java, same, files);
  return good;
}

static void match(const char* family, int weight, _Bool italic, const char* locales, const uint16_t* text, uint32_t length) {
  void* m = AFontMatcher_create();
  AFontMatcher_setStyle(m, (uint16_t)weight, italic);
  if (locales) AFontMatcher_setLocales(m, locales);
  uint32_t run = 0;
  AFont* f = AFontMatcher_match(m, family, text, length, &run);
  char axes[LONG] = "";
  for (uint32_t i = 0; i < AFont_getAxisCount(f); ++i) add_axis(axes, AFont_getAxisTag(f, i), AFont_getAxisValue(f, i));
  LOG("%s %d %d, U+%04X : %s no %d, %d %d%s, %u sur %u", family, weight, italic, text[0], strrchr(AFont_getFontFilePath(f), '/') + 1,
      (int)AFont_getCollectionIndex(f), AFont_getWeight(f), AFont_isItalic(f), axes, run, length);
  AFont_close(f);
  AFontMatcher_destroy(m);
}

uint8_t Java_com_anyandroid_samples_nativesystem_MainActivity_check(JNIEnv* env, jobject type, jobject set, jobject memory, jobject obbs) {
  const _Bool good = fonts(env, set);
  static const uint16_t latin[] = {'A', 'b', 0x3042}, kana[] = {0x3042, 0x4E9C}, emoji[] = {0xD83D, 0xDE00}, arabic[] = {0x0628};
  match("sans-serif", 400, 0, 0, latin, 3);
  match("sans-serif", 700, 1, 0, latin, 2);
  match("serif", 700, 1, 0, latin, 2);
  match("monospace", 400, 0, 0, latin, 2);
  match("inconnue", 400, 0, 0, latin, 2);
  match("sans-serif", 400, 0, "ja-JP", kana, 2);
  match("sans-serif", 400, 0, "ko-KR,ja-JP", kana + 1, 1);
  match("sans-serif", 400, 0, 0, emoji, 2);
  match("sans-serif", 400, 0, 0, arabic, 1);
  return good;
}
