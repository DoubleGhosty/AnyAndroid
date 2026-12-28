// The fonts of libandroid (test_native_families.cpp), called as a library of the NDK calls them,
// on x86_64 and on arm64, in a process without a framework: what each gives when no service is there. Expected results
// are those of the sources of android-17.0.0_r1 (native/android/system_fonts.cpp). Each
// function returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
extern int strcmp(const char*, const char*);

typedef struct AFont AFont;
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
extern void AFontMatcher_setLocales(void*, const char*), AFontMatcher_setFamilyVariant(void*, uint32_t);

static int is_font(const AFont* f, const char* path, const char* locale, int weight, int italic, size_t index, size_t axes) {
  const char* l = AFont_getLocale(f);
  return f && !strcmp(AFont_getFontFilePath(f), path) && (locale ? l && !strcmp(l, locale) : !l) && AFont_getWeight(f) == weight &&
         AFont_isItalic(f) == italic && AFont_getCollectionIndex(f) == index && AFont_getAxisCount(f) == axes;
}

// The fonts.xml of test_native_families.cpp.
int fonts_of_the_files(void) {
  void* it = ASystemFontIterator_open();
  CHECK(it);
  AFont* f = ASystemFontIterator_next(it);
  CHECK(is_font(f, "/system/fonts/Var.ttf", 0, 100, 0, 0, 2));
  CHECK(AFont_getAxisTag(f, 0) == 0x77647468 && AFont_getAxisValue(f, 0) == 87.5f);  // wdth
  CHECK(AFont_getAxisTag(f, 1) == 0x77676874 && AFont_getAxisValue(f, 1) == 100.0f);  // wght
  AFont_close(f);
  f = ASystemFontIterator_next(it);
  CHECK(is_font(f, "/system/fonts/Bold.ttf", 0, 700, 1, 0, 0));
  AFont_close(f);
  f = ASystemFontIterator_next(it);  // Missing.ttf is not there, and a family has no font
  CHECK(is_font(f, "/system/fonts/Cjk.ttc", "ja", 400, 0, 2, 0));
  AFont* kept = f;
  f = ASystemFontIterator_next(it);
  CHECK(is_font(f, "/product/fonts/Oem.ttf", 0, 400, 0, 0, 0));
  AFont_close(f);
  CHECK(!ASystemFontIterator_next(it) && !ASystemFontIterator_next(it));
  ASystemFontIterator_close(it);
  CHECK(is_font(kept, "/system/fonts/Cjk.ttc", "ja", 400, 0, 2, 0));  // its own, whatever the iterator becomes
  AFont_close(kept);
  AFont_close(0);
  ASystemFontIterator_close(0);
  void* m = AFontMatcher_create();
  CHECK(m);
  AFontMatcher_setStyle(m, 700, 1), AFontMatcher_setLocales(m, "ja,en"), AFontMatcher_setFamilyVariant(m, 2);
  AFontMatcher_destroy(m);
  AFontMatcher_destroy(0);
  return 0;
}
int no_fonts(void) {  // without files either, or with one that is cut
  void* it = ASystemFontIterator_open();
  CHECK(it && !ASystemFontIterator_next(it));
  ASystemFontIterator_close(it);
  return 0;
}
